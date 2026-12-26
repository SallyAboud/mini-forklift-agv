import httpx,re,sys,io,json
from PIL import Image, ImageDraw
from pathlib import Path
from playwright.sync_api import sync_playwright
url='http://127.0.0.1:37812'
cl=httpx.Client(base_url=url,trust_env=False)
token=(Path(sys.argv[1])/'camera.key').read_text()
H={'X-Device-Token':token}
def query(held=False,mm=150,echo=3):return f'?fw=50&held={int(held)}&mm={mm}&build=80&stm=AGV4_80&rssi=-78&echo={0 if mm>0 else echo}'
assert cl.get('/api/device/next-task'+query()).status_code==401
for path in ['/api/settings','/api/agv/start','/api/warehouse/map','/api/vision/sim-image/1']:
 assert cl.get(path).status_code==404
assert cl.post('/api/device/ready'+query(),headers=H).status_code==200
def claim(held=False,mm=150):
 r=cl.get('/api/device/next-task'+query(held,mm),headers=H)
 assert r.status_code==200,r.text
 return r.json()
def status(j,s,m='Test',holding=False,code=200):
 r=cl.post('/api/device/task/'+j['task_id']+'/status',json=dict(status=s,message=m,holding=holding,capture_id=j['capture_id']),headers=H)
 assert r.status_code==code,r.text
def frame(j):
 im=Image.new('RGB',(640,480),'#454a4a');d=ImageDraw.Draw(im)
 d.rectangle([298,218,341,261] if j['action']=='deliver' else [210,145,429,334],fill='#ee1515')
 b=io.BytesIO();im.save(b,format='JPEG',quality=95)
 r=cl.post('/api/device/'+j['task_id']+'/frame',files={'file':('img.jpg',b.getvalue(),'image/jpeg')},headers={**H,'X-Capture-ID':j['capture_id'],'X-Note':'1500~Box is 9.0 deg left. Turning toward it|200~Driving 20 cm|'})
 assert r.status_code==200 and r.json()['number_of_matching_boxes']==1,r.text
 (Path(sys.argv[1])/(j['action']+'.json')).write_text(json.dumps(j)+'\n'+json.dumps(r.json()))
assert claim()=={}
with sync_playwright() as pl:
 browser=pl.chromium.launch(executable_path=__import__('os').environ.get('CHROMIUM_PATH'),headless=True)
 p=browser.new_page(viewport={'width':1410,'height':900},accept_downloads=True)
 p.set_default_timeout(12000)
 errors=[]
 p.on('pageerror',lambda e:errors.append(str(e)))
 p.on('dialog',lambda d:d.accept())
 p.goto(url+'/#setup')
 p.get_by_text('Laptop IPv4').wait_for()
 cl.get('/api/device/next-task'+query(),headers={'X-Device-Token':'old'})
 assert cl.get('/api/link').json()['contact']['status']==401
 p.get_by_label('Laptop IPv4').fill('192.168.1.12')
 p.get_by_label('Hotspot name').fill('TestWiFi')
 p.get_by_label('Hotspot password').fill('hotspot-test')
 with p.expect_download() as dl:p.get_by_text('Download ESP32 sketch').click()
 f=Path(dl.value.path()).read_text();assert re.fullmatch(r'AGV_Camera_\d{4}_\d{6}\.ino',dl.value.suggested_filename),dl.value.suggested_filename
 assert token in f and 'TestWiFi' in f and '__URL__' not in f and 'hotspot-test' in f and 'v7 Classic Live' in f and 'idleMillimeters()' in f and 'MAX_PICKUP_MM = 1000' in f and 'GRIP_AT_MM = 60' in f and 'PONG AGV4_80' in f
 assert 'Simulator' not in p.locator('body').inner_text()
 print('Sketch generation and hardware-only UI OK')
 p.goto(url+'/#dashboard')
 def display(mm,word):
  assert claim(mm=mm)=={}
  p.get_by_text(word,exact=True).first.wait_for()
 assert cl.get('/api/device/next-task'+query()+'&cam=0',headers=H).status_code==200
 p.get_by_text('ONLINE',exact=False);assert cl.get('/api/device/status').json()['camera_ready'] is False
 assert cl.post('/api/tasks',json=dict(action='check',destination='x',color='Red')).status_code==409
 display(150,'15.0 cm')
 display(0,'No echo')
 p.get_by_text('weak (-78 dBm)',exact=False).wait_for()
 p.get_by_text('The sensor works, but no sound came back.',exact=False).wait_for()
 cl.get('/api/device/next-task'+query(mm=0,echo=2),headers=H);p.get_by_text('the sensor does not answer',exact=False).wait_for()
 for old,word in [(('build=80','build=0'),'old sketch'),(('AGV4_80','AGV4_60'),'Flash STM32')]:
  cl.get('/api/device/next-task'+query().replace(*old),headers=H);p.get_by_text(word,exact=False).first.wait_for()
  assert cl.post('/api/tasks',json=dict(action='pick',destination='hold',color='Red')).status_code==409
 display(-1,'STM32 link error')
 display(60,'6.0 cm')
 p.get_by_text('At or inside the 6 cm stop distance · Keep hands clear.',exact=True).wait_for()
 display(61,'6.1 cm')
 p.get_by_text('In pickup range · 2–100 cm · Stop at 6 cm',exact=True).wait_for()
 display(762,'76.2 cm')
 p.get_by_text('In pickup range · 2–100 cm · Stop at 6 cm',exact=True).wait_for()
 display(1000,'100.0 cm')
 p.get_by_text('In pickup range · 2–100 cm · Stop at 6 cm',exact=True).wait_for()
 display(1001,'100.1 cm')
 p.get_by_text('Farther than 100 cm. The robot uses the camera to come closer first.',exact=True).wait_for()
 display(12,'1.2 cm')
 p.get_by_text('Stale',exact=True).wait_for()
 assert not p.get_by_text('1.2 cm',exact=True).count()
 p.goto(url+'/#camera')
 for mm in [265,243,240,217,209,190,170,165,162,159,156,151]:
  assert claim(mm=mm)=={}
 display(150,'15.0 cm')
 assert len(cl.get('/api/device/status').json()['recent_mm'])==12
 p.screenshot(path=str(Path(sys.argv[1])/'distance.png'))
 print('Dashboard and camera live readings, link loss, no echo, range and stale checks passed')
 def create(action):
  p.goto(url+'/#new');p.get_by_label('Action').select_option(action)
  if action=='deliver':p.get_by_label('Box position').select_option('Front')
  p.get_by_role('button',name='Create task',exact=True).last.click()
  p.get_by_text('Selected task').wait_for()
  j=claim();assert j['action']==action and j['relative_location']=='Front'
  assert not claim()
  status(j,'in_progress');frame(j)
  if action!='check':
   # Centering reports progress, then sends another photo in the same task.
   for _ in range(6):status(j,'in_progress','Box is 14.2 deg right. Turning, then measuring again');frame(j)
  return j
 j=create('deliver')
 p.get_by_text('Paused',exact=True).wait_for()
 assert cl.get('/api/device/status').json()['mm'] is None
 status(j,'failed','Range check failed. STM32 MM 12 (need 20 to 1000 mm)')
 assert claim()=={}
 p.get_by_text('Range check failed.',exact=False).last.wait_for()
 display(146,'14.6 cm')
 assert p.get_by_label('Step log').get_by_role('img').count()==7
 p.screenshot(path=str(Path(sys.argv[1])/'retry.png'),full_page=True)
 import shutil;shutil.copy(str(Path(sys.argv[1])/'retry.png'),'/tmp/retry.png')
 p.get_by_role('button',name='Retry task').click()
 p.get_by_text('TSK-0002',exact=True).first.wait_for()
 k=claim();assert k['task_id']!=j['task_id'] and k['capture_id']!=j['capture_id']
 assert cl.post('/api/tasks/'+j['task_id']+'/retry').status_code==409
 status(j,'completed',code=409)
 status(k,'in_progress');frame(k);status(k,'completed')
 print('Range failure, retry, fresh capture, duplicate and stale guards OK')
 # A task steered by the robot alone: no photo before the end, then a late one or none.
 for late in (True,False):
  assert cl.post('/api/tasks',json=dict(action='deliver',destination='x',color='Red')).status_code==201
  k=cl.get('/api/device/next-task'+query()+'&own=1',headers=H).json();b=io.BytesIO();Image.new('RGB',(320,240),'#454a4a').save(b,format='JPEG');PIC=b.getvalue()
  if late:assert cl.post(f"/api/device/{k['task_id']}/frame",files={'file':('a.jpg',PIC,'image/jpeg')},headers={**H,'X-Capture-ID':k['capture_id'],'X-Note':'9000~Preparing motion|'+'900~Box centered at 1.0 deg, 50.0 cm away. Driving 12 cm [own camera check 0.2 s, Wi-Fi -60 dBm]|'*80,'X-Photo-Age':'8000'}).status_code==200
  body=dict(status='completed',capture_id=k['capture_id'],holding=False,message='x',notes='5~a|')
  if not late:assert cl.post(f"/api/device/task/{k['task_id']}/status",json=body,headers=H).status_code==409
  assert cl.post(f"/api/device/task/{k['task_id']}/status",json={**body,'own_look':True},headers=H).status_code==200
 assert cl.post('/api/tasks',json=dict(action='deliver',destination='x',color='Red')).status_code==201
 k=cl.get('/api/device/next-task'+query()+'&own=1',headers=H).json()
 assert cl.get('/api/device/next-task'+query()+'&own=1',headers=H).json()=={} and 'lost on the way' in cl.get('/api/tasks/'+k['task_id']).json()['failure_reason']
 k=create('deliver')
 p.get_by_text('step lines arrive',exact=False).wait_for()
 assert cl.post('/api/device/ready'+query()+'&reset=9',headers=H).status_code==200
 p.get_by_text('5 V dropped too low',exact=False).first.wait_for()
 assert cl.get('/api/tasks/'+k['task_id']).json()['status']=='failed'
 k=create('deliver');status(k,'completed')
 print('Second delivery without reboot OK')
 k=create('pick');status(k,'picked',holding=True)
 assert claim(True)=={}
 assert cl.post('/api/tasks',json=dict(action='pick',destination='hold',color='Red')).status_code==409
 p.get_by_role('button',name='Release gripper').click()
 p.get_by_text('TSK-0009',exact=True).first.wait_for()
 r=claim(True);assert r['action']=='release'
 status(r,'in_progress',holding=True);status(r,'released')
 k=create('pick');status(k,'picked',holding=True)
 print('Hold interlock, release and second pickup OK')
 p.goto(url+'/#dashboard');p.get_by_text('Recent tasks').wait_for()
 assert not errors,errors
 browser.close()
