"""Warm the four public destinations, one EOX request at a time."""
import math
import subprocess
from pathlib import Path

for lat, lon in [(30.0444,31.2357),(35.68,139.69),(40.713,-74.006),(51.507,-.128)]:
    for span,size in [(.18,2048),(2.4,1024)]:
        target=Path(f'media/map-{lat:.4f}-{lon:.4f}-{size}.jpg')
        if target.exists():
            continue
        width=span/math.cos(math.radians(lat))
        bounds=','.join(f'{v:.6f}' for v in (lon-width/2,lat-span/2,lon+width/2,lat+span/2))
        url=('https://tiles.maps.eox.at/map?service=WMS&request=GetMap&version=1.1.1'
             '&layers=s2cloudless&styles=&srs=EPSG:4326'
             f'&bbox={bounds}&width={size}&height={size}&format=image/jpeg')
        tmp=target.with_suffix('.part')
        r=subprocess.run(['curl','-fsSL','--max-time','50',url,'-o',str(tmp)])
        if r.returncode==0 and tmp.read_bytes().startswith(b'\xff\xd8'):
            tmp.replace(target)
            print(target,flush=True)
        else:
            tmp.unlink(missing_ok=True)
