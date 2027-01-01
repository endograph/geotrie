"""Paired top-ten adapter timings. Run via four.sh in disposable containers."""
import json
import subprocess as sp
import time
from pathlib import Path
from bench import workload
from judge import lines

client = '/var/run/postgresql/client'
pg = ['env', 'LD_LIBRARY_PATH='+client, client+'/psql', '-XqAt', '-v', 'ON_ERROR_STOP=1', '-U', 'postgres']
rows, _, cases, rng = workload(100000, 752031)
Path('points').write_text(lines(rows))
groups = {'nearest':'', 'common':"WHERE token='coffee'", 'rare':"WHERE token='shopab'"}
cases = [c for c in cases if c[0] in groups]
rng.shuffle(cases)
sql = """CREATE EXTENSION postgis;
CREATE TEMP TABLE raw(id int, lat float8, lon float8, token text);
COPY raw FROM STDIN;
""" + lines(rows) + r"""\.
CREATE TABLE places AS SELECT id, token, ST_SetSRID(ST_MakePoint(lon,lat),4326)::geography AS pos FROM raw;
CREATE INDEX geo ON places USING gist(pos);
CREATE INDEX words ON places(token);
VACUUM ANALYZE places;
SELECT pg_total_relation_size('places');
"""
pg_size = int(sp.check_output(pg, input=sql.encode()))
prepare = 'SET jit=off;\n'
for g,clause in groups.items():
    prepare += f"""PREPARE {g}(float8,float8) AS SELECT array_to_string(ARRAY(
    SELECT id FROM (SELECT id,pos <-> ST_SetSRID(ST_MakePoint($2,$1),4326)::geography AS d
    FROM places {clause} ORDER BY d FETCH FIRST 10 ROWS WITH TIES) hits
    ORDER BY d,id LIMIT 10), ' ');\n"""
sp.run(['hardware/engine','build','points','index'],check=True)
results = {}
for name,cmd in [('GeoTrie2',['hardware/engine','query','index']), ('nanoflann',['./nearest','kd']),
                 ('Google S2',['./nearest','s2']), ('PostGIS',pg)]:
    size = (pg_size if cmd==pg else Path('index').stat().st_size if name=='GeoTrie2'
            else int(sp.check_output(cmd+['size'])))
    samples = {g:[] for g in groups}
    with sp.Popen(cmd,stdin=sp.PIPE,stdout=sp.PIPE) as proc:
        if cmd==pg:
            proc.stdin.write(prepare.encode())
        for rep in range(-3,10):
            for g,line,truth in cases:
                if cmd==pg:
                    a,b,*_ = line.decode().split()
                    line = f'EXECUTE {g}({a},{b});\n'.encode()
                start = time.perf_counter_ns()
                proc.stdin.write(line)
                proc.stdin.flush()
                ids = list(map(int,proc.stdout.readline().split()))
                elapsed = time.perf_counter_ns()-start
                if ids!=truth:
                    raise ValueError((name,g,line,ids,truth))
                if rep>=0:
                    samples[g].append(elapsed)
        proc.stdin.close()
        if proc.wait(timeout=10):
            raise RuntimeError(name)
    results[name] = dict(bytes=size,us={g:[sorted(v)[int((len(v)-1)*p)]/1000
                                          for p in (.5,.95,.99)] for g,v in samples.items()})
print(json.dumps(dict(seed=752031,n=len(rows),origins=len(cases)//3,passes=10,engines=results),indent=2))
