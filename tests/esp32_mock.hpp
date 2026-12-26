#include <string>
#include <cassert>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <vector>
#include <ArduinoJson.h>
using namespace std;
struct String: public std::string {
 using std::string::string;
 String(float f,int):std::string(std::to_string(f)){} String(int i):std::string(std::to_string(i)){}
 String substring(int i)const{return String(std::string::substr(i));}
 bool startsWith(const char *s)const{return find(s)==0;}
 void toUpperCase(){for(char& c:*this)c=toupper(c);}
 void trim(){while(size()&&isspace(back()))pop_back();while(size()&&isspace(front()))erase(0,1);}
 String()=default;String(const std::string&v):std::string(v){}
 String(char c):std::string(1,c){} String(unsigned n):std::string(std::to_string(n)){}
};
// INSERT_SKETCH_CONFIG
struct {void println(String){} void printf(const char*,...){} } Serial;
static int WL_CONNECTED=1;
struct {int status(){return 1;}int RSSI(){return -60;} } WiFi;
void delay(int){}
bool linkOK=true;bool ping(){return linkOK;}
extern String failure; bool fail(const String&r){if(failure.empty())failure=r;return false;}
constexpr unsigned JOURNAL=140;
Step journal[JOURNAL];
String stmName="AGV4_80";
using std::min;using std::max;
unsigned used=0;
vector<String> cmds;
// Simulated world. Turns change the bearing, steps shorten the distance.
bool sim=false;float simBearing=0,simGain=1,simDead=0,simMm=300,simWidth=100;
int simReach=4000,simBehind=0,simEcho=0;   // sensor range, what it sees otherwise, wiring fault
int simMinPower=0;                         // turns below this power do nothing
float simDrift=0;                          // degrees added by every forward step
int photos=0;bool boxHeld=false;bool cameraOK=true;
void simMove(char dir,float ms,int power=55){
 if(dir=='L'||dir=='R'){if(power<simMinPower)return;float t=fmaxf(0,ms-simDead)*power/65;simBearing+=(dir=='R'?-1:1)*t/MS_PER_DEG*simGain;}
 else {float mm=ms/MS_PER_CM*10*(dir=='F'?1:-1);simBearing*=simMm/(simMm-mm);simMm-=mm;assert(simMm>30);if(dir=='F')simBearing+=simDrift;}
}
bool command(const String &cmd, unsigned){cmds.push_back(cmd);
 if(boxHeld)return true;  // the box now travels with the robot
 if(sim&&strchr("LRFB",cmd[0])&&cmd[1]==' '){int ms=0,power=55;sscanf(cmd.c_str()+2,"%d %d",&ms,&power);simMove(cmd[0],ms,power);}
 return true;}
String rangeData="MM 150 0",pickData="PICKED 150 45 0 0 400";
bool requestLine(const String &cmd,String &reply,unsigned){cmds.push_back(cmd);
 if(cmd.startsWith("V4 S ")){int ms=atoi(cmd.c_str()+5);if(simMm<=simReach)ms=(int)fminf(ms,fmaxf(0,(simMm-250)*MS_PER_CM/10));simMove('F',ms);reply="MOVED "+std::to_string(ms);return true;}
 if(sim&&cmd=="DIST?"){int mm=simEcho?0:simMm<=simReach&&fabsf(simBearing)<12?(int)simMm:simBehind;
  reply="MM "+std::to_string(mm)+" "+std::to_string(simEcho?simEcho:mm?0:3);return true;}
 if(sim&&pickData=="SIM"&&cmd=="V4 PICK"){
  if(simMm<=simReach){int a=(int)simMm;simMm=58;boxHeld=true;reply="PICKED "+std::to_string(a)+" 58 0 0 700";return true;}
  float go=fminf(60,fmaxf(0,simMm-60));simMove('F',go*MS_PER_CM/10);reply="ERR 1 0 20 3 0 "+std::to_string((int)(go*MS_PER_CM/10));
  return fail("V4 PICK / "+reply);}
 reply=cmd=="DIST?"?rangeData:pickData;return !reply.startsWith("ERR") || fail("V4 PICK / "+reply);}
const char *fixture;
bool frame(const Job&,String &body){body=fixture;++photos;
 if(sim){auto put=[&](const char *k,std::string v){auto a=body.find(k)+strlen(k);body.replace(a,body.find_first_of(",}",a)-a,v);};
  put("\"bearing_deg\": ",std::to_string(simBearing));put("\"width\": ",std::to_string((int)fminf(640,640*simWidth/(1.155f*simMm))));
  if(fabsf(simBearing)>30)put("matching_boxes\": ","0");}
 return true;}

int indicator, taskError, lastFlash, lastPoll;
const int NO_WIFI=1,SERVER_ERROR=2,READY_IDLE=3,CAMERA_ERROR=4,LINK_ERROR=5,TASK_FAILED=6;
bool armed=true,halted=false,holding=false,operatorStop=false,registered=false;struct {int available(){return 0;}} Serial2;
bool eyesOK=false;bool ownLook(const Job&,Observation&){return false;}void checkEyes(const Job&,const Observation&){}
bool eyesTrusted=false;float eyesShare=0;extern bool sawItself;uint8_t*savedJpeg=nullptr;void dropSaved(){}int sendPhoto(const Job&,String&,bool=false){return 200;}int noteCount=0;
int esp_reset_reason(){return 1;}
String failure,lastId;
void indicate(int k){indicator=k;}
void disarm(int k){armed=false;indicator=k;}
void stopRobot(){halted=true;}
bool cancelled(){return halted;}
void blinkGroup(unsigned n,unsigned gap){assert(n==3&&gap==80);printf("warning: %u; ",n);}
unsigned millis(){return 10000;}
String task, lastStatus;
bool serverOK=true;
bool httpJson(String,String,String &r){r=task;return serverOK;}
struct {int putBool(String,bool){return 1;}bool putString(String,String){return true;}}history;
void captureError(const Job&,const String&){}
vector<String> noted;void note(const Job&,const String&t){noted.push_back(t);}
bool statusOf(const Job&,const String &status,const String&){lastStatus=status;return true;}
