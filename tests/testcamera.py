from pathlib import Path
import json
s=Path('backend/AGV_Camera.ino').read_text()
mock=Path('tests/esp32_mock.hpp').read_text()
mock=mock.replace('// INSERT_SKETCH_CONFIG',s[s.index('// Keep the password'):s.index('Preferences history;')])
routes=s[s.index('bool moveTimed('):s.index('bool initCamera()')]+s[s.index('bool parseFrame('):s.index('void setup(')]
routes=routes.replace('deserializeJson(d,body,','deserializeJson(d,body.c_str(),').replace('deserializeJson(d,body)','deserializeJson(d,body.c_str())').replace('.as<String>()','.as<std::string>()')
r=mock+routes+'\nint main(){\n'
r+='''rangeData="MM 0 0";assert(idleMillimeters()==0);
rangeData="MM 150 0";assert(idleMillimeters()==150);
rangeData="READY AGV4";assert(idleMillimeters()==-1);
rangeData="MM 762 0";assert(idleMillimeters()==762);
rangeData="MM 90junk";assert(idleMillimeters()==-1);
rangeData="MM 150 0";stmName="AGV4_80";task="{}";cmds.clear();pollTask();assert(cmds.size()==1&&cmds[0]=="DIST?");
'''
n=0
def run(act='deliver',status='completed',degrees=0,mm=150,pick='PICKED 150 45 0 0 700',matches=1,loc='Front',color='RED',held=False):
 global r,n
 n+=1
 a,b=map(json.loads,Path('tests/deliver.jsonl').read_text().splitlines())
 a.update(protocol=50,action=act,task_id='TSK-'+str(n),capture_id='k'+str(n),relative_location=loc,requested_color=color,movement_enabled=act!='check')
 b.update(task_id=a['task_id'],capture_id=a['capture_id'],number_of_matching_boxes=matches)
 b['target'].update(colour=color,bearing_deg=degrees)
 r+=f'''task=R"({json.dumps(a)})";fixture=R"({json.dumps(b)})";rangeData="MM {mm} 0";pickData="{pick}";
 cmds.clear();lastStatus="";pollTask();
 printf("{n}: ");for(auto c:cmds)printf("[%s]",c.c_str());printf(" %s %s\\n",lastStatus.c_str(),failure.c_str());
 assert(lastStatus=="{status}"&&armed&&!halted&&holding=={int(held)});\n'''
 if act=='deliver' and status=='completed' and loc=='Front' and abs(degrees)<=2.5:
  r+='assert(cmds.size()>=4&&cmds[0]=="DIST?"&&cmds[1]=="OPEN"&&cmds[2]=="DIST?"&&cmds[3]=="V4 PICK");\n'
 if loc=='Front' and abs(degrees)<=2.5:
  r+='for(auto c:cmds){if(c=="V4 PICK")break;assert(!c.startsWith("L ")&&!c.startsWith("R ")&&!c.startsWith("F "));}\n'
 if status=='failed' and not pick.startswith('ERR') and not held:r+='for(auto c:cmds)assert(c!="V4 PICK");\n'
 if act=='release' and status=='released':r+='assert(cmds.size()==2 && cmds[0]=="DIST?" && cmds[1]=="OPEN");\n'
 if act=='deliver' and status=='completed':r+='assert(!used && cmds.back()=="L 1080");\n'
run('check','checked')
run(mm=150)
run(mm=270,pick="PICKED 270 45 0 0 700")
run("pick","picked",held=True)
run("release","released")
run(mm=150,pick="PICKED 150 60 0 0 700")
r+='assert(cmds[4]=="B 360");\n'
run(mm=60,pick="PICKED 60 60 0 0 700")
r+='assert(cmds[4]=="R 1080");\n'
run("pick","picked",mm=60,pick="PICKED 60 60 0 0 700",held=True)
r+='assert(cmds.back()=="V4 PICK");\n'
run("release","released")
run(status="failed",mm=150,pick="PICKED 150 61 0 0 700",held=True)
r+='assert(cmds.back()=="V4 PICK");\n'
run("release","released")
run(mm=20,pick="PICKED 20 20 0 0 700")
run(degrees=-2.5)
run(degrees=2.5)
run(status='failed',degrees=-6.1)
run(status='failed',degrees=6.1)
run(status='failed',pick='ERR 1 150 6 3 150 300')
run(status='failed',pick='ERR 3 150 6 3 150 300')
run(status='failed',degrees=-15)
run(status='failed',degrees=16)
run(status='failed',matches=0)
run(status='failed',matches=2)
run(status='failed',pick='ERR 2 150 6 3 150 300')
run(degrees=-3.8)
run()
run('pick','picked',held=True)
run('deliver','failed',held=True)
run('release','released')
run('pick','picked',held=True)
run('release','released')
run('deliver','failed',pick='ERR 5',held=True)
run('release','released')
for c in ['PURPLE','RED','BLUE','YELLOW','GREEN']:
 for d in ['Front','Left','Right','Back']:run(color=c,loc=d)
# Photo, turn, photo, step: a simulated box that reacts to every command.
def go(start,mm=300,gain=1,dead=0,reach=4000,behind=0,echo=0,width=100,drift=0,ok=True,why='',act='pick',grip='SIM',power=0):
 global r
 r+=f'sim=true;simBearing={start};simMm={mm};simGain={gain};simDead={dead};simReach={reach};simBehind={behind};simEcho={echo};simWidth={width};simDrift={drift};photos=0;boxHeld=false;aimPower=AIM_POWER;turnScale=1;simMinPower={power};'
 run(act,('picked' if act=='pick' else 'completed') if ok else 'failed',degrees=99,pick=grip,held=ok and act=='pick')
 r+='{int moves=0;bool picked=false;for(auto c:cmds){if(c=="V4 PICK"){picked=true;break;}if((c[0]=='+"'L'||c[0]=='R')"+'||c.startsWith("V4 S"))moves++;}\n'
 r+=f'printf("   start {start} deg {mm} mm gain {gain} dead {dead} reach {reach} behind {behind}: %d moves, %d photos, ends %.1f deg %.0f mm\\n",moves,photos,simBearing,simMm);assert(picked=={int(ok or grip!="SIM")});'
 if ok:r+='assert(!moves||photos>=2);'
 if ok and act=='pick' and grip=='SIM':r+='assert(fabsf(simBearing)<=30&&simMm<=60);'
 if ok and act=='deliver':r+='assert(!used);'
 r+='for(auto c:cmds){if(c=="V4 PICK")break;if(c.startsWith("V4 S "))assert(atoi(c.c_str()+5)<=480);}'
 if why:r+=f'assert(failure.find("{why}")!=string::npos);'
 r+='}sim=false;holding=false;\n'
for a in (-28,-15,-5,0,5,15,28):
 for mm in (150,300,700,1000,2000):
  go(a,mm)
  for g in (.4,.7,1.4,1.8):go(a,mm,g)
  go(a,mm,1,60);go(a,mm,.7,100)
go(15,300,2.9)                                # swings right past the box, comes back
go(-25,900,2.5)
for d in (-3,3):go(10,1500,drift=d)           # robot pulls to one side on every step
go(0,3000,reach=800)                          # no echo at first, camera leads
go(20,2500,reach=800,behind=1699)
go(0,1000,width=50,reach=500)
go(-8,60);go(12,90)                           # too close: backs up, then turns
for p in (70,85,95):
 for a in (-12,12,25):go(a,593,power=p);go(a,1200,power=p,dead=40)
go(15,act='deliver');go(-20,1200,.6,act='deliver')
go(15,gain=-1,ok=False,why='Turned away')
go(15,gain=0,ok=False,why='Wheels do not turn')
for a in (0,12,-20):                          # sensor hears the box only from 25 cm or 12 cm
 for reach in (250,120):
  for w in (60,100,160)[:3 if reach>200 else 2]:go(a,900,reach=reach,width=w);go(a,900,reach=reach,width=w,behind=1699);go(a,400,reach=reach,width=w,behind=700)
go(0,echo=2,ok=False,why='sensor not answering')
go(0,echo=1,ok=False,why='stuck high')
go(0,ok=False,why='Last good distance 172 mm',grip='ERR 1 172 8 3 300 500')
r+='{int n=0;for(auto c:cmds)n+=c=="V4 PICK";assert(n==8&&!holding&&failure.find("Tried 8 times")==0);}'
go(0,ok=False,why='stayed at 139 mm',grip='ERR 3 139 0 0 122 900')
go(0,grip='PICKED 300 74 2 0 700')
r+='assert(outcome.find("stopped coming nearer")!=string::npos);'
go(0,grip='PICKED 300 60 1 9 700')
r+='assert(outcome.find("estimated")!=string::npos);'
Path('tests/testcamera.cpp').write_text(r+'}')
