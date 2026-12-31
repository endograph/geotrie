"""From repo root: docker build -t geotrie2-pgbench:16 -f arena/PostGIS.Dockerfile .
python3 arena/postgis.py > arena/results/postgis.json
"""
import json
import sys
import subprocess
import tempfile
import time
from pathlib import Path
from bench import workload, lines, trial

N, SEED = 100000, 752031
from judge import fixture, oracle
rows, addresses, cases, _ = workload(N, SEED)
if '--city' in sys.argv:
    # Undo the date-line shift, preserving token assignments and IDs.
    original = fixture(N,SEED)[0]
    rows = [(i,x,y,t) for (i,x,y,_),(_,_,_,t) in zip(original, rows, strict=True)]
    cases = []
    for _,x,y,_ in rows[:32]:
        for g,t in [('nearest','-'),('common','coffee'),('rare','shopab')]:
            q = (x+.000013,y,10,-1,t)
            cases.append((g,lines([q]).encode(),oracle(rows,q)))
groups = dict(nearest='',common="WHERE token='coffee'",rare="WHERE token='shopab'")
cases = [c for c in cases if c[0] in groups]
sql = """CREATE EXTENSION postgis;
SET jit=off;
CREATE TEMP TABLE raw(id int, lat float8, lon float8, token text);
COPY raw FROM STDIN;
""" + lines(rows) + r"""\.
CREATE TABLE places AS SELECT id, token, ST_SetSRID(ST_MakePoint(lon,lat),4326)::geography AS pos FROM raw;
CREATE INDEX geo ON places USING gist(pos);
CREATE INDEX words ON places(token);
VACUUM ANALYZE places;
SELECT version(), postgis_lib_version();
SELECT pg_table_size('places'),pg_relation_size('geo'),pg_relation_size('words'),pg_total_relation_size('places');
CREATE TEMP TABLE queries(kind text, origin geography, expected int[]);
COPY queries FROM STDIN;
"""
for group, data, truth in cases:
    lat,lon,*_ = data.decode().split()
    sql += f"{group}\tSRID=4326;POINT({lon} {lat})\t{{{','.join(map(str,truth))}}}\n"
if '--diagnose' in sys.argv:
    sql += r"""\.
CREATE EXTENSION cube;
CREATE FUNCTION xyz(g geography) RETURNS cube LANGUAGE sql IMMUTABLE AS $$
SELECT cube(ARRAY[cos(a)*cos(b),cos(a)*sin(b),sin(a)])
FROM (SELECT radians(st_y(g::geometry)) a,radians(st_x(g::geometry)) b) t $$;
CREATE TABLE vectors AS SELECT id,xyz(pos) pos FROM places;
CREATE INDEX vec ON vectors USING gist(pos);
VACUUM ANALYZE vectors;
"""
    for table, origin in [('places','origin'),('vectors','xyz(origin)')]:
        statement = f"""SELECT id FROM (SELECT id,pos <-> q.{origin} AS d FROM {table}
                    ORDER BY d FETCH FIRST 10 ROWS WITH TIES) AS hits ORDER BY d,id LIMIT 10""".replace('q.xyz(origin)','xyz(q.origin)')
        sql += f"""CREATE TEMP TABLE times_{table}(us float8);
DO $$
DECLARE q record; started timestamptz; got int[]; elapsed float8;
BEGIN
 FOR rep IN 0..5 LOOP
  FOR q IN SELECT * FROM queries WHERE kind='nearest' LOOP
    started:=clock_timestamp();
    got:=ARRAY({statement});
    elapsed:=extract(epoch FROM clock_timestamp()-started)*1000000;
    IF got IS DISTINCT FROM q.expected THEN RAISE EXCEPTION 'wrong ordering'; END IF;
    IF rep>0 THEN INSERT INTO times_{table} VALUES(elapsed); END IF;
  END LOOP;
 END LOOP;
END $$;
SELECT array_to_json(percentile_disc(ARRAY[0.5,0.95,0.99]) WITHIN GROUP (ORDER BY us)) FROM times_{table};
EXPLAIN (ANALYZE,BUFFERS,FORMAT JSON)
SELECT id FROM {table} ORDER BY pos <-> (SELECT {origin} FROM queries WHERE kind='nearest' LIMIT 1) LIMIT 10;
"""
else:
    sql += "\\.\nCREATE TEMP TABLE times(kind text, us float8);\n"
for group, clause in ([] if "--diagnose" in sys.argv else groups.items()):
    stmt = f"""SELECT id FROM (
        SELECT id,pos <-> q.origin AS d FROM places {clause}
        ORDER BY d FETCH FIRST 10 ROWS WITH TIES
    ) AS candidates ORDER BY d,id LIMIT 10"""
    sql += f"""EXPLAIN (FORMAT JSON) {stmt.replace('q.origin', '(SELECT origin FROM queries LIMIT 1)')};
DO $$
DECLARE q record; started timestamptz; got int[]; elapsed float8;
BEGIN
 FOR rep IN 0..10 LOOP
  FOR q IN SELECT * FROM queries WHERE kind='{group}' LOOP
    started := clock_timestamp();
    got := ARRAY({stmt});
    elapsed := extract(epoch FROM clock_timestamp()-started)*1000000;
    IF got IS DISTINCT FROM q.expected THEN RAISE EXCEPTION 'wrong order: % vs %',got,q.expected; END IF;
    IF rep>0 THEN INSERT INTO times VALUES ('{group}',elapsed); END IF;
  END LOOP;
 END LOOP;
END $$;
"""
if "--diagnose" not in sys.argv: sql += """SELECT kind, count(*), percentile_disc(ARRAY[0.5,0.95,0.99]) WITHIN GROUP (ORDER BY us) FROM times GROUP BY kind;"""
def docker(*args, **kw):
    return subprocess.check_output(['docker',*args],text=True,**kw).strip()

cid=docker('run','--rm','-d','--network','none','-e','POSTGRES_HOST_AUTH_METHOD=trust','geotrie2-pgbench:16','-c','listen_addresses=')
try:
    for _ in range(120):
        if docker('exec',cid,'cat','/proc/1/comm')=='postgres':
            break
        time.sleep(.2)
    else:
        raise TimeoutError('PostgreSQL initialization')
    out=docker('exec','-i',cid,'psql','-XqAt','-U','postgres','-v','ON_ERROR_STOP=1',input=sql,timeout=180)
finally:
    docker('rm','-f',cid)
version,sizes,rest=out.split('\n',2)
plans={}
if '--diagnose' in sys.argv:
    for g in ['geography','cube']:
        timing,rest=rest.split('\n',1)
        plan,end=json.JSONDecoder().raw_decode(rest)
        plans[g]=dict(us=json.loads(timing),example=plan)
        rest=rest[end:].strip()
    print(json.dumps(plans,indent=2))
    sys.exit()
for g in groups:
    plan,end=json.JSONDecoder().raw_decode(rest)
    plans[g]=plan[0]['Plan']
    rest=rest[end:].strip()
pg=dict(version=version,bytes=dict(zip(['table','gist','token','total'],map(int,sizes.split('|')),strict=True)),plans=plans,us={})
for line in rest.splitlines():
    group,count,values=line.split('|')
    assert int(count)==320
    pg['us'][group]=json.loads('['+values[1:-1]+']')
result=dict(n=N,seed=SEED,postgis=pg,city='--city' in sys.argv)
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/'input'
    src.write_text(lines(rows))
    for name in ['trie-opus','curve-opus','hardware-opus']:
        result[name]=trial(Path('entries')/name,src,Path(d)/name,cases,addresses,10)
print(json.dumps(result,indent=2))
