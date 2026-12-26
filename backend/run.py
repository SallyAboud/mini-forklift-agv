"""Laptop entry point. Open only the device endpoints to the hotspot."""
import os, secrets, socket, subprocess, sys, threading, webbrowser, time, urllib.request
from pathlib import Path
import uvicorn
from fastapi.staticfiles import StaticFiles
from fastapi.responses import PlainTextResponse
from starlette.middleware.trustedhost import TrustedHostMiddleware

ROOT=Path(__file__).resolve().parent
os.chdir(ROOT)
sys.path.insert(0,str(ROOT))
# Keep the pairing key per Windows user, so a new package folder still accepts
# a camera that was paired before.
def key_path():
    local=os.getenv('LOCALAPPDATA') if sys.platform=='win32' else None
    if not local or (ROOT/'camera.key').exists(): return ROOT/'camera.key'
    folder=Path(local)/'AGV Control Center'
    folder.mkdir(parents=True,exist_ok=True)
    return folder/'camera.key'
keyfile=key_path()
if not keyfile.exists():
    keyfile.write_text(secrets.token_hex(24))
    keyfile.chmod(0o600)
token=keyfile.read_text().strip()
if not token: raise RuntimeError("Empty camera.key")
os.environ['AGV_DEVICE_TOKEN']=token
os.environ['AGV_LOCAL']='0' if os.getenv('AGV_AI_VISION_URL') else '1'
from app.main import app, LOCAL
from app import db
# A stopped server cannot safely resume a previous motion request.
db.q("UPDATE tasks SET status='failed',failure_reason='Server restarted. Inspect the robot and retry.' WHERE status IN ('active','pending')")
def ips():
    addrs=[]
    if sys.platform=='darwin':
        import subprocess
        for iface in ('en0','en1','en2'):
            r=subprocess.run(['/usr/sbin/ipconfig','getifaddr',iface],capture_output=True,text=True)
            if not r.returncode: addrs.append(r.stdout.strip())
    try:
        with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as s:
            s.connect(('192.0.2.1',80))
            addrs.append(s.getsockname()[0])
    except OSError: pass
    try: addrs.extend(socket.gethostbyname_ex(socket.gethostname())[2])
    except OSError: pass
    return list(dict.fromkeys(a for a in addrs if a and not a.startswith(('127.','169.254.'))))

RULE='AGV camera port 8000'
STARTED=time.time()
contact=dict(ts=None,ip=None,status=None)   # last request from any camera, accepted or not
_wall=dict(ts=0,ok=None)
def firewall_ok():
    """True or False on Windows, None when unknown."""
    if sys.platform!='win32': return None
    if time.time()-_wall['ts']>8:
        _wall['ts']=time.time()
        try:
            r=subprocess.run(['netsh','advfirewall','firewall','show','rule','name='+RULE],
                             capture_output=True,timeout=6,creationflags=0x08000000)
            _wall['ok']=r.returncode==0
        except (OSError,subprocess.SubprocessError): _wall['ok']=None
    return _wall['ok']

@app.get('/api/link')
def link():
    return dict(started=STARTED,now=time.time(),contact=contact,addresses=ips(),firewall=firewall_ok())

@app.get('/api/setup')
def setup():
    return dict(addresses=ips(),vision='OpenCV colour regions' if LOCAL else 'External AI Vision',
                sketch=(ROOT/'AGV_Camera.ino').read_text().replace('__KEY__',token))

app.mount('/',StaticFiles(directory=str(ROOT/'web'),html=True),name='web')
class Laptop:
    async def __call__(self,scope,receive,send):
        if scope['type'] in ('http','websocket'):
            path=scope['path']
            device=path.startswith('/api/device/') and path!='/api/device/status'
            h=dict(scope['headers'])
            allowed=(b'127.0.0.1:8000',b'localhost:8000')
            if not device and (scope['client'][0] not in ('127.0.0.1','::1') or h.get(b'host') not in allowed or
                  h.get(b'origin',b'http://127.0.0.1:8000') not in [b'http://'+a for a in allowed]):
                if scope['type']=='websocket':return await send({'type':'websocket.close','code':1008})
                return await PlainTextResponse('Open the dashboard on the laptop.',403)(scope,receive,send)
        if not device or scope['type']!='http': return await app(scope,receive,send)
        async def watch(message):
            if message['type']=='http.response.start':
                contact.update(ts=time.time(),ip=scope['client'][0],status=message['status'])
            await send(message)
        await app(scope,receive,watch)
url='http://127.0.0.1:8000/'
def launch():
    for _ in range(60):
        time.sleep(.25)
        try:
            with urllib.request.urlopen(url+'api/setup',timeout=2) as r:
                if token.encode() in r.read(): webbrowser.open(url+'#setup')
            return
        except OSError: pass
if __name__=='__main__':
    print('AGV Control Center',url,'\nHotspot IPv4',ips(),'\nKeep this window open. Press Ctrl+C to stop.')
    if not os.getenv('AGV_NO_BROWSER'): threading.Thread(target=launch,daemon=True).start()
    uvicorn.run(Laptop(),host='0.0.0.0',port=8000,proxy_headers=False,ws='websockets',timeout_keep_alive=75)
