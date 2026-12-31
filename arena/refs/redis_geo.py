"""Dedicated GEO keys for all places and the two measured tokens."""
import redis
import sys
import time
import subprocess as sp
from pathlib import Path

with sp.Popen(['redis-server','--port','0','--unixsocket','/tmp/r.sock',
               '--save','','--appendonly','no'],stdout=sp.DEVNULL) as server:
    try:
        for _ in range(200):
            if Path('/tmp/r.sock').exists():
                break
            time.sleep(.01)
        db=redis.Redis(unix_socket_path='/tmp/r.sock')
        batch=db.pipeline(transaction=False)
        for j,row in enumerate(open('points')):
            i,a,b,t=row.split()
            batch.geoadd('-',[b,a,i])
            if t in ('coffee','shopab'):
                batch.geoadd(t,[b,a,i])
            if j%2000==0:
                batch.execute()
        batch.execute()
        for line in sys.stdin:
            a,b,_,_,t=line.split()
            radius=5000 if t=='shopab' else 200
            while True:
                ids=db.geosearch(t,longitude=float(b),latitude=float(a),radius=radius,unit='m',sort='ASC',count=16)
                if len(ids)>=16 or radius>=21000000:
                    break
                radius=min(21000000,radius*4)
            print(*map(int,ids),flush=True)
    finally:
        server.terminate()
