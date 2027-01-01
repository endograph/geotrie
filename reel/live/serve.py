from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlsplit, parse_qs
from pathlib import Path
import subprocess, threading, os

os.chdir(Path(__file__).parent)
subprocess.run(['clang++','-std=c++20','-O3','-fno-access-control','query.cpp','-o','query'],check=True)
subprocess.run(['ffmpeg','-loglevel','error','-y','-i','media/lights.png','-pix_fmt','gray','-f','rawvideo','media/lights.raw'],check=True)
engine = subprocess.Popen(['./query','media/lights.raw'],stdin=subprocess.PIPE,stdout=subprocess.PIPE)
lock = threading.Lock()

class Handler(SimpleHTTPRequestHandler):
    def do_GET(self):
        url = urlsplit(self.path)
        if url.path != '/near':
            return super().do_GET()
        try:
            params = parse_qs(url.query)
            lat, lon = (float(params[k][0]) for k in ('lat','lon'))
            if not (-90 <= lat <= 90 and -180 <= lon <= 180):
                raise ValueError
        except (ValueError, KeyError):
            return self.send_error(400)
        with lock:
            engine.stdin.write(f'{lat} {lon}\n'.encode())
            engine.stdin.flush()
            data = engine.stdout.readline()
        if not data:
            return self.send_error(500)
        self.send_response(200)
        self.send_header('Content-Type','application/json')
        self.end_headers()
        self.wfile.write(data)

try:
    ThreadingHTTPServer(('127.0.0.1',4187),Handler).serve_forever()
finally:
    engine.terminate()
