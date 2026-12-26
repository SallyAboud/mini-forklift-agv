// Paired AGV ESP32 v7 Classic Live (camera steps, 6 cm stop) with STM32 AGV4_80. AI Thinker ESP32-CAM + ArduinoJson 6.21.5.
// Camera and route planning here. The STM32 monitors distance locally during PICK.
#include <Arduino.h>
#include <esp_camera.h>
#include <esp_system.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <math.h>

// Keep the password local. Use 2.4 GHz (iPhone Maximize Compatibility).
const char *const WIFI_SSID = "__SSID__";
const char *const WIFI_PASSWORD = "__PASS__";
const char *const BASE_URL = "__URL__";
const char *const DEVICE_KEY = "__KEY__";

// This firmware automatically accepts pending tasks. Clear stale jobs before power-up.
constexpr bool AUTO_RUN = true;
constexpr bool RETURN_BEFORE_DROP = true;
constexpr bool RETURN_AFTER_DROP = true;
constexpr float MS_PER_CM = 40.0f;  // at 85 percent, measure on your floor
constexpr float MS_PER_DEG = 12.0f; // at 55 percent
constexpr int RELEASE_BACKOFF_CM = 10;
constexpr int BUILD = 80;             // reported to the dashboard
constexpr int MAX_TURNS = 9;         // in a row, without getting centered
constexpr int MAX_STEPS = 30;        // forward steps toward one box
constexpr int MAX_PHOTOS = 90;
constexpr int PICK_FROM_MM = 270;    // the STM32 drives the rest without photos
constexpr int PICK_TRIES = 8;        // new photo and another try when it does not reach 6 cm
constexpr int STEP_CM = 12;          // longest drive between two looks
constexpr float TURN_STEP = 12.0f;   // longest turn between two looks, degrees
constexpr int SETTLE_MS = 90;       // robot stops shaking before a photo
constexpr float FAR_TOL = 4.0f;      // degrees, far away. The next photo corrects it.
constexpr float BEARING_TOL = 2.5f;  // degrees, before the final approach
constexpr int AIM_POWER = 65;        // percent, for aiming turns. Rises when the robot does not turn.
constexpr float NEAR_TOL = 5.0f;     // degrees, within 20 cm
constexpr float VIEW = 1.155f;       // photo width / distance for a 60 degree lens
constexpr int MIN_TURN_MM = 100;     // closer than this, turning could swing the jaws into the box

// Route dimensions in cm, each leg starts with a right turn.
struct Drop { const char *name; int firstCm; int secondCm; };
const Drop drops[] = {
  {"PURPLE",50,0}, {"RED",67,20}, {"BLUE",84,40},
  {"YELLOW",101,60}, {"GREEN",118,80}
};
struct Job { String id, capture, color, location, action; };
struct Observation { int matches; bool bearingKnown; float bearing, cm, share; };
struct Step { char dir; uint32_t ms; int power; };  // power 0 is the calibrated default


Preferences history;
bool registered=false, holding=false, operatorStop=false;
bool haveStore=false, cameraOK=false, armed=AUTO_RUN, halted=false;
String lastId, failure;
uint32_t lastPoll=0, lastConnect=0, lastFlash=0;
constexpr uint8_t WHITE_LED=4;
constexpr int NO_WIFI=1, SERVER_ERROR=2, READY_IDLE=3, CAMERA_ERROR=4,
              LINK_ERROR=5, TASK_FAILED=6;
int indicator=NO_WIFI;
int taskError=TASK_FAILED;

// Only signal while the wheels are stopped, outside photo capture and UART commands.
void blinkGroup(int count, uint32_t gap) {
  for (int i=0;i<count;++i) {
    digitalWrite(WHITE_LED,HIGH);
    delay(45);
    digitalWrite(WHITE_LED,LOW);
    delay(gap);
  }
  lastFlash=millis();
}
void indicate(int code) {
  if (code!=indicator || !lastFlash || millis()-lastFlash>=4500U) {
    indicator=code;
    blinkGroup(code,280);
  }
}
void disarm(int code) {
  armed=false;
  indicator=code;
  lastFlash=0;
}

constexpr unsigned JOURNAL = 140;
Step journal[JOURNAL];
unsigned used=0;

bool fail(const String &reason) {
  if (!failure.length()) failure=reason;
  Serial.println("ERROR "+reason);
  return false;
}
void stopRobot() {
  Serial2.println("STOP");
  halted=true;
}
bool cancelled() {
  if (halted) return true;
  while (Serial.available()) {
    if (Serial.read()=='!') {
      operatorStop=true;
      stopRobot();
      fail("Cancelled by operator");
      return true;
    }
  }
  return false;
}

// Exactly one outstanding command. Send a heartbeat while the STM32 is busy.
bool requestLine(const String &cmd, String &reply, uint32_t timeout) {
  if (cancelled()) return false;
  while(Serial2.available()) Serial2.read();
  Serial.println("TX "+cmd);
  Serial2.println(cmd);
  uint32_t start=millis(), beat=start;
  reply="";
  while (millis()-start<timeout) {
    if (cancelled()) return false;
    if (cmd.startsWith("V4 ") && millis()-beat>=80) {
      Serial2.write((uint8_t)'~'); beat=millis();
    }
    while (Serial2.available()) {
      char c=(char)Serial2.read();
      if (c=='\r') continue;
      if (c=='\n') {
        if (!reply.length()) continue;
        Serial.println("RX "+reply);
        if (reply.startsWith("ERR") || reply.startsWith("READY")) return fail(cmd+" / "+reply);
        return true;
      }
      if (reply.length()>=80) return fail("Oversize UART reply");
      reply+=c;
    }
    delay(1);
  }
  Serial2.println("STOP");
  return fail("No STM32 reply to "+cmd);
}
String stmName; // what the STM32 calls itself. Empty when it does not answer.
bool ping() {
  String s;
  return requestLine("PING",s,900) && (s=="PONG AGV4_80" || fail("Flash the matching 6 cm STM32 main.c"));
}
bool command(const String &cmd, uint32_t ms) {
  String reply;
  return requestLine("V4 "+cmd,reply,ms+1300U) &&
         (reply=="DONE "+cmd || fail("Unexpected reply to "+cmd));
}
bool moveTimed(char dir, uint32_t ms, bool remember, int power=0) {
  if (!ms) return true;
  if (ms>5000 || ((dir=='L'||dir=='R') && ms>3000)) return fail("Motion outside time limits");
  if (remember && used>=JOURNAL) return fail("Route full");
  if (!command(String(dir)+" "+String(ms)+(power?" "+String(power):String("")),ms)) return false;
  if (remember) journal[used++]={dir,ms,power};
  return true;
}
bool drive(float cm) {
  return moveTimed(cm>=0?'F':'B',(uint32_t)lroundf(fabsf(cm)*MS_PER_CM),true);
}
bool turn(float degrees) {
  return moveTimed(degrees>=0?'R':'L',(uint32_t)lroundf(fabsf(degrees)*MS_PER_DEG),true);
}
int aimPower=AIM_POWER;
// Aiming turn. The next photo measures it, so its power needs no calibration.
bool aim(float degrees) {
  uint32_t ms=(uint32_t)lroundf(fabsf(degrees)*MS_PER_DEG*65/aimPower);
  return moveTimed(degrees>=0?'R':'L',min(3000U,max(20U,(unsigned)ms)),true,aimPower);
}
bool retrace() {
  while (used) {
    Step s=journal[used-1];
    char inverse=s.dir=='F'?'B':s.dir=='B'?'F':s.dir=='L'?'R':'L';
    if (!moveTimed(inverse,s.ms,false,s.power)) return false;
    --used;
  }
  return true;
}
bool setHolding(bool on) {
  if(history.putBool("held",on)!=1) return fail("Cannot persist grip state");
  holding=on;
  return true;
}
constexpr int GRIP_AT_MM = 60;
constexpr int CLOSE_ENOUGH_MM = 80;  // Must match the STM32.
constexpr int MAX_PICKUP_MM = 1000;  // Must match MAX_VALID_MM on the STM32.
int lastGripMm = 0;
int gripGuessed = 0;  // 1 echo lost, 2 box stopped coming nearer
String gripText() {
  if (!gripGuessed) return "Stopped at "+String(lastGripMm)+" mm. Hold commanded at 70 deg.";
  if (gripGuessed==2) return "The box stopped coming nearer at "+String(lastGripMm)+" mm, so the jaws closed there. Hold commanded at 70 deg. Check the grip.";
  return "Echo was lost near the box, so the last centimetres were estimated. Hold commanded at 70 deg. Check the grip.";
}
const char *echoText(int code) {
  return code==1 ? "ECHO stuck high (check ECHO wire PB11 and the sensor)" :
         code==2 ? "sensor not answering (check its 5 V, ground, TRIG PB10 and ECHO PB11)" :
         code==3 ? "no sound came back (nothing in range, or an angled or soft surface)" : "ok";
}
// Distance in mm, 0 for no echo, with the reason in echo.
bool readRange(int &mm, int &echo) {
  String s;
  mm=0; echo=0;
  if (!requestLine("DIST?",s,1000)) return false;
  return sscanf(s.c_str(),"MM %d %d",&mm,&echo)==2 || fail("Range check failed. STM32 "+s);
}
// Drive to 6 cm and grip. again=true means it stopped safely with open jaws and
// a new photo can continue from here. beforeMm is the trusted distance, or 0.
bool pick(int beforeMm, bool &again) {
  String s;
  again=false;
  if (used>=JOURNAL) return fail("Route full");
  // On loss of a reply, never open a potentially loaded gripper automatically.
  if (!setHolding(true)) return false;
  if (!requestLine("V4 PICK",s,26000)) {
    int code=0,last=0,missed=0,echo=0,start=0,driven=0;
    if (sscanf(s.c_str(),"ERR %d %d %d %d %d %d",&code,&last,&missed,&echo,&start,&driven)!=6) return false;
    // AGV4 reports these faults before applying the hold angle.
    if (code>=1 && code<=3) { if (!setHolding(false)) return false; again=true; }
    int ms=beforeMm && last ? max(0,(int)((beforeMm-last)*0.1f*MS_PER_CM)) : driven;
    if (ms) journal[used++]={'F',(uint32_t)min(ms,5000),0};
    failure=code==3 ? "The wheels pushed at full power but the distance stayed at "+String(last)+" mm. Something may touch the box or pallet before 6 cm"
                    : failure+". Last good distance "+String(last)+" mm, missed echoes "+String(missed)+", sensor: "+echoText(echo);
    return false;
  }
  int a=0,b=0,guessed=0,missed=0,driven=0;
  char extra;
  if (sscanf(s.c_str(),"PICKED %d %d %d %d %d%c",&a,&b,&guessed,&missed,&driven,&extra)!=5 ||
      a<20 || a>MAX_PICKUP_MM || b<20 || b>(guessed==2?CLOSE_ENOUGH_MM:GRIP_AT_MM))
    return fail("Unexpected pickup reply "+s);
  // Estimate the way back at the calibrated 85 percent.
  int ms=beforeMm ? max(0,(int)lroundf((beforeMm-b)*0.1f*MS_PER_CM)) : driven;
  if (ms) journal[used++]={'F',(uint32_t)min(ms,5000),0};
  lastGripMm = b;
  gripGuessed = guessed;
  Serial.printf("Grip commanded at %.1f cm, missed echoes %d. Check that the box is held.\n",b/10.0f,missed);
  return true;
}

bool initCamera() {
  camera_config_t c={};
  c.ledc_channel=LEDC_CHANNEL_0; c.ledc_timer=LEDC_TIMER_0;
  c.pin_d0=5; c.pin_d1=18; c.pin_d2=19; c.pin_d3=21;
  c.pin_d4=36; c.pin_d5=39; c.pin_d6=34; c.pin_d7=35;
  c.pin_xclk=0; c.pin_pclk=22; c.pin_vsync=25; c.pin_href=23;
  c.pin_sccb_sda=26; c.pin_sccb_scl=27; c.pin_pwdn=32; c.pin_reset=-1;
  c.xclk_freq_hz=20000000; c.pixel_format=PIXFORMAT_JPEG;
  // 320 x 240 is enough to find a box and is several times quicker to send.
  c.frame_size=FRAMESIZE_QVGA;
  c.fb_location=psramFound()?CAMERA_FB_IN_PSRAM:CAMERA_FB_IN_DRAM;
  // One buffer: the camera rests between photos, which saves power and radio noise.
  c.jpeg_quality=12; c.fb_count=1; c.grab_mode=CAMERA_GRAB_WHEN_EMPTY;
  esp_err_t err=esp_camera_init(&c);
  if (err!=ESP_OK) { Serial.printf("Camera init error 0x%x\n",err); return false; }
  camera_fb_t *f=esp_camera_fb_get();
  if (!f) return false;
  Serial.printf("Camera OK. JPEG %u bytes\n",(unsigned)f->len);
  esp_camera_fb_return(f);
  return true;
}
bool wasConnected=false;
bool connected() {
  if (WiFi.status()==WL_CONNECTED) {
    if (!wasConnected) {
      wasConnected=true;
      Serial.println("Wi-Fi OK. Camera address "+WiFi.localIP().toString()+", laptop "+BASE_URL);
    }
    return true;
  }
  if (wasConnected) Serial.println("Wi-Fi lost");
  wasConnected=false;
  if (!strlen(WIFI_PASSWORD)) return false;
  if (!lastConnect || millis()-lastConnect>=15000) {
    if (lastConnect) Serial.printf("Wi-Fi status %d. 1 means the name was not found, 4 or 6 usually a wrong password.\n",(int)WiFi.status());
    lastConnect=millis();
    WiFi.begin(WIFI_SSID,WIFI_PASSWORD);
    Serial.println(String("Connecting to Wi-Fi ")+WIFI_SSID);
  }
  return false;
}
// One connection stays open. A new one for every request costs a round trip,
// and on a weak link a lost first packet costs a second or more.
WiFiClient net;
HTTPClient web;
bool openWeb(const String &path,int timeout) {
  web.setReuse(true);
  web.setConnectTimeout(5000);
  web.setTimeout(timeout);
  return web.begin(net,String(BASE_URL)+path);
}
void closeWeb(int code) {
  web.end();
  if (code<=0) net.stop();          // never reuse a broken connection
  else if (net.connected()) net.setNoDelay(true);
}
bool httpJson(const String &path, const String &payload, String &answer) {
  HTTPClient &h=web;
  if (!openWeb(path,8500)) return false;
  h.addHeader("X-Device-Token",DEVICE_KEY);
  int code;
  if (payload.length()) {
    h.addHeader("Content-Type","application/json");
    code=h.POST(payload);
  } else code=h.GET();
  answer=code>0?h.getString():"";
  closeWeb(code);
  Serial.printf("HTTP %d %s\n",code,path.c_str());
  if (code<0) Serial.println(String("Cannot reach ")+BASE_URL+" ("+HTTPClient::errorToString(code)+"). Is the laptop on this network, at this address, with port 8000 allowed?");
  if (code==401) Serial.println("Wrong pairing key. Download a new sketch from Connect camera.");
  if (code<200 || code>=300) {Serial.println(answer); return false;}
  return true;
}
// Progress notes wait here and travel with the next photo, so the robot never
// stops just to report. Each keeps its age, which gives the right time in the log.
constexpr int NOTES = 80;
String noteText[NOTES];
uint32_t noteAt[NOTES];
int noteCount=0;
void note(const Job &,const String &text) {
  Serial.println(text);
  if (noteCount<NOTES) { noteText[noteCount]=text; noteAt[noteCount++]=millis(); }
}
String allNotes() {
  String all;
  for (int i=0;i<noteCount;i++) all+=String((unsigned long)(millis()-noteAt[i]))+"~"+noteText[i]+"|";
  return all;
}
extern bool sawItself;
bool statusOf(const Job &j,const String &status,const String &message) {
  DynamicJsonDocument d(20480);
  d["notes"]=allNotes(); d["own_look"]=sawItself;
  d["capture_id"]=j.capture; d["holding"]=holding; d["status"]=status; d["message"]=message;
  String body,reply;serializeJson(d,body);
  if (!httpJson("/api/device/task/"+j.id+"/status",body,reply)) return false;
  noteCount=0;
  return true;
}
void captureError(const Job &j,const String &message) {
  StaticJsonDocument<640> d;
  d["capture_id"]=j.capture;d["message"]=message;
  String body,reply;serializeJson(d,body);
  httpJson("/api/device/"+j.id+"/capture-error",body,reply);
}
// ---- The robot's own eyes ----
// The same colour rules as the laptop, on every second pixel. Takes a fraction
// of a second and needs no Wi-Fi. Used only after agreeing with the laptop.
constexpr int EW=160, EH=120;
uint8_t *rgbBuf=nullptr, *maskA=nullptr, *maskB=nullptr;
uint16_t *stackBuf=nullptr;
bool swapRB=false;     // colour order of the decoder, found out by comparison
bool eyesOK=false;     // agreed with the laptop in this task
bool eyesDecoded=false;
float eyesShare=0;
bool eyesTrusted=false;   // agreed with the laptop before. Survives a restart.

bool eyesReady() {
  if (stackBuf) return true;
  if (!psramFound()) return false;
  if (!rgbBuf) rgbBuf=(uint8_t*)ps_malloc(320*240*3);
  if (!maskA) maskA=(uint8_t*)malloc(EW*EH);
  if (!maskB) maskB=(uint8_t*)malloc(EW*EH);
  if (!rgbBuf || !maskA || !maskB) return false;
  stackBuf=(uint16_t*)ps_malloc(EW*EH*sizeof(uint16_t));
  return stackBuf!=nullptr;
}
bool colourMatch(int r,int g,int b,int lo,int hi,bool red) {
  int v=max(r,max(g,b)), m=min(r,min(g,b)), d=v-m;
  if (v<50 || d*255<75*v) return false;
  // Hue 0 to 179, as OpenCV counts it.
  float h=v==r ? 30.0f*(g-b)/d : v==g ? 60+30.0f*(b-r)/d : 120+30.0f*(r-g)/d;
  if (h<0) h+=180;
  int hue=(int)(h+0.5f);
  if (hue>=180) hue-=180;
  return red ? hue<=8 || hue>=170 : hue>=lo && hue<=hi;
}
// 3 x 3 erode (keep=true: all set) or dilate (keep=false: any set).
void morph(const uint8_t *in,uint8_t *out,bool all) {
  for (int y=0;y<EH;y++) for (int x=0;x<EW;x++) {
    bool hit=all;
    for (int dy=-1;dy<=1 && hit==all;dy++) for (int dx=-1;dx<=1;dx++) {
      int xx=x+dx, yy=y+dy;
      if (xx<0 || yy<0 || xx>=EW || yy>=EH) continue;
      if ((in[yy*EW+xx]!=0)!=all) {hit=!all;break;}
    }
    out[y*EW+x]=hit;
  }
}
// Works on rgbBuf. Returns the number of boxes of this colour.
int findBoxes(const String &colour,float &bearing,float &share) {
  int lo=0,hi=0;
  bool red=colour=="RED";
  if (colour=="ORANGE") {lo=9;hi=19;}
  else if (colour=="YELLOW") {lo=20;hi=36;}
  else if (colour=="GREEN") {lo=37;hi=86;}
  else if (colour=="BLUE") {lo=87;hi=130;}
  else if (colour=="PURPLE") {lo=131;hi=169;}
  else if (!red) return -1;
  for (int y=0;y<EH;y++) for (int x=0;x<EW;x++) {
    const uint8_t *p=rgbBuf+(y*2*320+x*2)*3;
    maskA[y*EW+x]=swapRB?colourMatch(p[0],p[1],p[2],lo,hi,red):colourMatch(p[2],p[1],p[0],lo,hi,red);
  }
  morph(maskA,maskB,true); morph(maskB,maskA,false);   // remove specks
  morph(maskA,maskB,false); morph(maskB,maskA,true);   // close gaps
  int found=0, best=0;
  for (int i=0;i<EW*EH;i++) {
    if (!maskA[i]) continue;
    int top=0,area=0,x0=EW,x1=0,y0=EH,y1=0;
    stackBuf[top++]=i; maskA[i]=0;
    while (top) {
      int at=stackBuf[--top], x=at%EW, y=at/EW;
      area++;
      x0=min(x0,x); x1=max(x1,x); y0=min(y0,y); y1=max(y1,y);
      if (x>0 && maskA[at-1]) {maskA[at-1]=0;stackBuf[top++]=at-1;}
      if (x<EW-1 && maskA[at+1]) {maskA[at+1]=0;stackBuf[top++]=at+1;}
      if (y>0 && maskA[at-EW]) {maskA[at-EW]=0;stackBuf[top++]=at-EW;}
      if (y<EH-1 && maskA[at+EW]) {maskA[at+EW]=0;stackBuf[top++]=at+EW;}
    }
    int w=x1-x0+1, h=y1-y0+1;
    float part=(float)area/(EW*EH), fill=(float)area/(w*h), shape=(float)w/h;
    if (part<0.0045f || min(w,h)<7 || shape<0.33f || shape>3.5f || fill<0.55f || w*h>0.88f*EW*EH) continue;
    if (part<0.012f && (fill<0.72f || shape<0.6f || shape>1.67f)) continue;
    found++;
    if (area>best) {
      best=area;
      share=(float)w/EW;
      bearing=atanf(((x0+x1+1)/(float)EW-1)*0.57735f)*57.29578f;
    }
  }
  return found;
}
// ---- end of eyes ----
bool decodeForEyes(camera_fb_t *f) {
  return eyesReady() && f->width==320 && f->height==240 &&
         fmt2rgb888(f->buf,f->len,PIXFORMAT_JPEG,rgbBuf);
}
// Compare with the laptop's answer for the same photo.
void checkEyes(const Job &j,const Observation &o) {
  eyesOK=false;
  if (!eyesDecoded || o.matches!=1) return;
  for (int tries=0;tries<2 && !eyesOK;tries++) {
    float bearing=0,share=0;
    int n=findBoxes(j.color,bearing,share);
    eyesOK=n==1 && fabsf(bearing-o.bearing)<1.5f && fabsf(share-o.share)<0.03f+0.1f*o.share;
    if (!eyesOK) swapRB=!swapRB;
  }
  eyesShare=o.share;
  if (eyesOK!=eyesTrusted || eyesOK) {
    // Remember the result, so the next task can start without the laptop.
    String want=eyesOK?(swapRB?"2":"1"):"0";
    if (history.getString("eyes","0")!=want) history.putString("eyes",want);
    eyesTrusted=eyesOK;
  }
  Serial.println(eyesOK?"Own eyes agree with the laptop":"Own eyes disagree. Using the laptop");
}
// The first photo of a task waits here and goes to the dashboard afterwards.
uint8_t *savedJpeg=nullptr;
size_t savedLen=0;
uint32_t savedAt=0;
void dropSaved() { free(savedJpeg); savedJpeg=nullptr; savedLen=0; }

// Look without Wi-Fi. False means: not sure, ask the laptop.
bool ownLook(const Job &j,Observation &o) {
  if (!eyesTrusted) return false;
  camera_fb_t *stale=esp_camera_fb_get();
  if (stale) esp_camera_fb_return(stale);
  camera_fb_t *f=esp_camera_fb_get();
  if (!f) return false;
  bool ok=decodeForEyes(f);
  if (!savedJpeg && (savedJpeg=(uint8_t*)ps_malloc(f->len))) {
    memcpy(savedJpeg,f->buf,f->len); savedLen=f->len; savedAt=millis();
  }
  esp_camera_fb_return(f);
  float bearing=0,share=0;
  if (!ok || findBoxes(j.color,bearing,share)!=1) return false;
  // A sudden change of size means that this may be another object.
  if (eyesShare>0 && (share<eyesShare*0.5f || share>eyesShare*2.5f)) return false;
  eyesShare=share;
  o.matches=1; o.bearingKnown=true; o.bearing=bearing; o.share=share; o.cm=-1;
  return true;
}
constexpr int SEND_TRIES = 6;

// Wait for Wi-Fi with the wheels stopped.
bool waitForWiFi(uint32_t ms) {
  uint32_t began=millis();
  while (!connected()) {
    if (cancelled()) return false;
    if (millis()-began>=ms) return fail("Wi-Fi lost. Move the hotspot closer to the robot");
    delay(200);
  }
  return true;
}

// One upload of a fresh photo, or of the saved one. Returns the HTTP code, or a
// negative error.
int sendPhoto(const Job &j,String &body,bool saved=false) {
  body="";
  camera_fb_t *f=nullptr;
  if (!saved) {
  // The waiting picture is old, the next one is fresh.
  camera_fb_t *stale=esp_camera_fb_get();
  if (stale) esp_camera_fb_return(stale);
  f=esp_camera_fb_get();
  if (!f) {fail("Camera capture failed");return 0;}
  }
  const uint8_t *jpeg=saved?savedJpeg:f->buf;
  size_t jpegLen=saved?savedLen:f->len;
  const String boundary="----AGV4JPEGFrame";
  String head="--"+boundary+"\r\nContent-Disposition: form-data; name=\"file\"; filename=\"esp32cam.jpg\"\r\nContent-Type: image/jpeg\r\n\r\n";
  String tail="\r\n--"+boundary+"--\r\n";
  eyesDecoded=saved ? eyesReady() && fmt2rgb888(jpeg,jpegLen,PIXFORMAT_JPEG,rgbBuf) : decodeForEyes(f);
  size_t len=head.length()+jpegLen+tail.length();
  uint8_t *buf=(uint8_t*)malloc(len);
  if (!buf) {if(f)esp_camera_fb_return(f);fail("JPEG buffer allocation failed");return 0;}
  memcpy(buf,head.c_str(),head.length());
  memcpy(buf+head.length(),jpeg,jpegLen);
  memcpy(buf+head.length()+jpegLen,tail.c_str(),tail.length());
  if (f) esp_camera_fb_return(f);
  HTTPClient &h=web;
  int code=-1;
  if (openWeb("/api/device/"+j.id+"/frame",10000)) {
    h.addHeader("Content-Type","multipart/form-data; boundary="+boundary);
    h.addHeader("X-Device-Token",DEVICE_KEY);
    h.addHeader("X-Capture-ID",j.capture);
    if (saved) h.addHeader("X-Photo-Age",String((unsigned long)(millis()-savedAt)));
    if (noteCount) h.addHeader("X-Note",allNotes());
    code=h.POST(buf,len);
  }
  free(buf);
  if (code>0) body=h.getString();
  closeWeb(code);
  Serial.printf("Frame HTTP %d, %u bytes, Wi-Fi %d dBm\n",code,(unsigned)len,(int)WiFi.RSSI());
  if (code==200 && !body.length()) code=-5;  // the reply was cut off
  return code;
}

// A weak link often breaks an upload. The robot stands still here, so simply
// take another photo and send it again.
bool frame(const Job &j,String &body) {
  int code=0;
  for (int attempt=1;attempt<=SEND_TRIES;attempt++) {
    if (cancelled() || !waitForWiFi(30000)) return false;
    code=sendPhoto(j,body);
    if (code==200) {noteCount=0;return true;}
    if (code==0) return false;
    // 4xx other than a busy server means that this task is over.
    if (code>=400 && code<500 && code!=409) break;
    note(j,"Photo upload "+String(attempt)+" failed ("+(code<0?HTTPClient::errorToString(code):String("code ")+String(code))+
           "), Wi-Fi "+String((int)WiFi.RSSI())+" dBm. Trying again");
    delay(attempt==1?50:400);
  }
  return fail(code<0 ? "Photo upload failed "+String(SEND_TRIES)+" times. Wi-Fi "+String((int)WiFi.RSSI())+" dBm. Move the hotspot closer to the robot"
                     : "Laptop refused the photo, code "+String(code));
}
bool parseFrame(const Job &j,const String &body,Observation &o) {
  StaticJsonDocument<768> filter;
  filter["movement_enabled"]=true; filter["mode"]=true;
  filter["task_id"]=true; filter["capture_id"]=true;
  filter["number_of_matching_boxes"]=true;
  filter["image_width"]=true;
  filter["target"]["width"]=true;
  filter["target"]["bearing_deg"]=true;
  filter["target"]["estimated_distance_cm"]=true;
  StaticJsonDocument<1024> d;
  if (deserializeJson(d,body,DeserializationOption::Filter(filter))) return fail("Bad frame JSON");
  if(d["task_id"].as<String>()!=j.id || d["capture_id"].as<String>()!=j.capture)
    return fail("Stale frame ID");
  if (j.action!="check" && (d["number_of_matching_boxes"] | 0)==1 &&
      (!(d["movement_enabled"].is<bool>() && d["movement_enabled"].as<bool>()) ||
      d["mode"]=="simulation"))return fail("Motion disabled in frame reply");
  o.matches=d["number_of_matching_boxes"] | 0;
  o.bearingKnown=d["target"]["bearing_deg"].is<float>();
  o.bearing=o.bearingKnown?d["target"]["bearing_deg"].as<float>():0;
  o.cm=d["target"]["estimated_distance_cm"] | -1.0f;
  float imageWidth=d["image_width"] | 0.0f, boxWidth=d["target"]["width"] | 0.0f;
  o.share=imageWidth>0?boxWidth/imageWidth:0;
  if (!isfinite(o.bearing)||fabsf(o.bearing)>180) return fail("Invalid bearing");
  Serial.printf("Matches %d, bearing %.1f deg, camera distance %.1f cm\n",o.matches,o.bearing,o.cm);
  return true;
}
// Up to three photos at one position.
const char *seenBy="photo";
bool sawItself=false;    // this task was steered without the laptop
bool look(const Job &j,bool &uploaded,Observation &o) {
  delay(SETTLE_MS);
  if(j.action!="check") {
    // Two quick looks before the slow way.
    if(ownLook(j,o) || ownLook(j,o)) {seenBy="own camera check";sawItself=true;return true;}
  }
  seenBy="photo";
  for(int attempt=0;attempt<3;attempt++) {
    String body;
    if(!frame(j,body)){taskError=CAMERA_ERROR;return false;}
    uploaded=true;
    if(!parseFrame(j,body,o))return false;
    if(o.matches>0) break;
  }
  checkEyes(j,o);
  if(o.matches>1)return fail("Multiple matches. Use one box.");
  if(o.matches==1 && !o.bearingKnown)return fail("Missing target.bearing_deg");
  return true;
}

// Real width of the box, learned whenever sensor and camera agree. With it the
// camera alone can judge the distance when the sensor hears nothing.
float boxWidthMm = 100;

bool stepForward(int cm) {
  if(used>=JOURNAL)return fail("Route full");
  uint32_t ms=(uint32_t)lroundf(cm*MS_PER_CM);
  String reply;
  int went=0;
  if(!requestLine("V4 S "+String(ms),reply,ms+1500U))return false;
  if(sscanf(reply.c_str(),"MOVED %d",&went)!=1 || went<0 || went>5000)return fail("Unexpected step reply "+reply);
  if(went)journal[used++]={'F',(uint32_t)went,0};
  return true;
}

// Photo, turn toward the box, photo again. Once aimed, drive closer and repeat.
// Ends when the box is aimed at and near enough for the final approach. A missing
// or far ultrasonic reading never stops this. The camera leads.
// There are no wheel encoders, so every new photo also shows how far the last
// turn really went, and the next turn is scaled to match.
// How this robot turns on this floor. Kept between tasks, so later tasks aim faster.
float turnScale=1.0f;
bool goToBox(const Job &j,bool &uploaded,int &sensorMm) {
  float &scale=turnScale;
  float before=0, asked=0, swing=0;
  String result;  // what the last turn did, reported together with the next move
  bool turned=false;
  int turns=0, steps=0, lost=0, backed=0;
  for(int photo=1;photo<=MAX_PHOTOS;photo++) {
    Observation o={};
    uint32_t began=millis();
    if(!look(j,uploaded,o))return false;
    String took=String(" [")+seenBy+" "+String((millis()-began)/1000.0f,1)+" s, Wi-Fi "+String((int)WiFi.RSSI())+" dBm]";
    if(o.matches<=0) {
      if(swing==0 || lost>=2)
        return fail(photo==1?String("No matching ")+j.color+" box in the photo":String("Lost sight of the box after moving"));
      // Turned past it. Swing back in two halves, then use shorter turns.
      if(!lost)scale=fmaxf(0.4f,scale*0.5f);
      lost++;
      turned=false;
      note(j,"Box left the view after the turn. Turning back "+String(fabsf(swing)/2,1)+" deg"+took);
      if(!aim(-swing/2))return false;
      continue;
    }
    lost=0;
    if(turned) {
      float moved=asked>0?before-o.bearing:o.bearing-before;  // positive in the wanted direction
      result="Last turn: asked "+String(fabsf(asked),1)+" deg, got "+String(moved,1)+" deg. ";
      if(moved<-5.0f)return fail("Turned away from the box. Check left and right motor wiring");
      // Barely moved: more power first, then longer. Otherwise use the measured ratio.
      if(moved<fabsf(asked)*0.4f) {
        if(aimPower<100) {aimPower=min(100,aimPower+15); result+="Now "+String(aimPower)+"% power. ";}
        else scale=fminf(4.0f,scale*2);
      } else scale=fminf(4.0f,fmaxf(0.3f,scale*fabsf(asked)/moved));
      turned=false;
      if(turns>=MAX_TURNS && fabsf(o.bearing)>6.0f)
        return fail(fabsf(moved)<2.0f?String("Wheels do not turn the robot. Check battery, motor wiring and floor grip")
                                     :String("Box still off center after ")+String(turns)+" turns. Bearing "+String(o.bearing,1)+" deg");
    }
    swing=0;
    int mm=0,echo=0;
    if(!readRange(mm,echo))return false;
    if(echo==1 || echo==2)return fail(String("Ultrasonic fault: ")+echoText(echo));
    // Trust the sensor only when it roughly agrees with the size in the photo.
    float share=fmaxf(o.share,0.01f), byCamera=boxWidthMm/(VIEW*share);
    bool trusted=mm>=20 && mm<=MAX_PICKUP_MM && mm<byCamera*1.8f+60;
    if(trusted && mm>=100 && mm<=500 && share<0.8f)
      boxWidthMm=fminf(200,fmaxf(40,share*VIEW*mm));
    sensorMm=trusted?mm:0;
    float away=trusted?mm:byCamera;
    String seen=trusted?String(mm/10.0f,1)+" cm away":"about "+String(away/10,0)+" cm away by camera, sensor "+(mm?String(mm/10.0f,0)+" cm":String("no echo"));

    // Sensor and camera must agree near the box. Never push into it blindly.
    if(!trusted && byCamera<=120) {
      if(backed++>=2)
        return fail("The camera sees the box about "+String(byCamera/10,0)+" cm away, but the ultrasonic does not hear it. Stopped before touching it. Aim the sensor at the flat face of the box or pallet");
      note(j,"Box is close, but the ultrasonic does not hear it. Backing up 10 cm to line up again"+took);
      if(!drive(-10))return false;
      continue;
    }
    float limit=turns>=6?5.0f:away<=200?NEAR_TOL:away<=PICK_FROM_MM?BEARING_TOL:FAR_TOL;
    int cm=min(STEP_CM,max(4,(int)(trusted?(away-230)/10:(away-270)/10*0.7f)));
    // Even a box only 5 cm wide must stay clear of a step taken on trust.
    cm=min(cm,max(5,(int)(0.06f*50/(VIEW*share))));
    if(fabsf(o.bearing)>limit) {
      if(trusted && mm<MIN_TURN_MM) {
        // Turning here could swing the jaws into the box. Make room first.
        if(backed++>=2)return fail("Too close to turn safely. Move the robot back");
        note(j,"Box is off center but only "+seen+". Backing up 10 cm to make room"+took);
        if(!drive(-10))return false;
        continue;
      }
      before=o.bearing;
      asked=fminf(TURN_STEP,fmaxf(-TURN_STEP,o.bearing));
      swing=asked*scale;
      note(j,result+"Box is "+String(fabsf(o.bearing),1)+" deg "+(o.bearing>0?"right":"left")+", "+seen+
             ". Turning toward it"+took);
      result="";
      if(!aim(swing))return false;
      turns++;
      turned=true;
      continue;
    }
    turns=0;
    if(away<=PICK_FROM_MM) {
      note(j,result+"Box centered at "+String(o.bearing,1)+" deg, "+seen+". Final approach"+took);
      return true;
    }
    if(steps++>=MAX_STEPS)return fail("Box still out of reach after "+String(MAX_STEPS)+" steps");
    note(j,result+"Box centered at "+String(o.bearing,1)+" deg, "+seen+". Driving "+String(cm)+" cm"+took);
    result="";
    if(!stepForward(cm))return false;
  }
  return fail("Could not reach the box");
}
// Keep going until the jaws close at 6 cm. If the final approach ends early,
// take a new photo, aim again and carry on.
bool catchBox(const Job &j,bool &uploaded) {
  boxWidthMm=100;
  eyesShare=0;
  int blocked=0;
  for(int attempt=1;;attempt++) {
    int sensorMm=0;
    bool again=false;
    if(!goToBox(j,uploaded,sensorMm))return false;
    if(cancelled())return false;
    if(pick(sensorMm,again))return true;
    if(!again || cancelled())return false;
    bool stuck=failure.startsWith("The wheels");
    if(attempt>=PICK_TRIES || (stuck && ++blocked>=4)) {failure="Tried "+String(attempt)+" times. "+failure;return false;}
    note(j,"Try "+String(attempt)+" ended early. "+failure+(stuck?". Backing up 8 cm for a running start":". New photo, then on"));
    failure="";
    if(stuck && !drive(-8))return false;
  }
}
String outcome;
// After the work: show the dashboard what the robot saw. The laptop also checks
// it, so a mistake here makes the next task start with the laptop again.
void sendSavedPhoto(const Job &j) {
  if (!savedJpeg) return;
  String body;
  for (int attempt=0;attempt<3 && WiFi.status()==WL_CONNECTED;attempt++) {
    if (sendPhoto(j,body,true)!=200) {delay(200);continue;}
    noteCount=0;
    String keep=failure;
    Observation o={};
    if (parseFrame(j,body,o)) checkEyes(j,o);
    failure=keep;
    break;
  }
  dropSaved();
}
bool checkOnly(const Job &j, bool &uploaded) {
  delay(400);
  String body;
  if(!frame(j,body)){taskError=CAMERA_ERROR;return false;}
  uploaded=true;
  Observation o={};
  if(!parseFrame(j,body,o))return false;
  outcome="Camera check only. No movement. Matches "+String(o.matches);
  if(o.matches==1 && o.bearingKnown)outcome+=", bearing "+String(o.bearing,1)+" deg";
  int mm=0,echo=0;
  if(!ping())outcome+=". STM32 problem: "+failure;
  else if(!readRange(mm,echo))outcome+=". Range problem: "+failure;
  else if(mm)outcome+=". Distance "+String(mm/10.0f,1)+" cm";
  else outcome+=String(". No distance: ")+echoText(echo);
  failure="";
  return true;
}
bool executeJob(const Job &j, bool &uploaded, bool &released) {
  const Drop *plan=nullptr;
  for(const auto &p:drops) if(j.color==p.name) plan=&p;
  if(!plan && j.action=="deliver")return fail("Unsupported color");
  int angle=0;
  if(j.location=="LEFT")angle=-90;
  else if(j.location=="RIGHT")angle=90;
  else if(j.location=="BACK")angle=180;
  else if(j.location!="FRONT")return fail("Unknown relative_location");
  used=0;
  if(!ping()){taskError=LINK_ERROR;return false;}
  if(holding)return fail("Release the previous box first");
  if(!command("OPEN",800))return false;
  if(angle!=0 && !turn(angle))return false;
  if(!catchBox(j,uploaded))return false;
  if(j.action=="pick") {outcome=gripText()+" Use Release gripper before the next pickup.";return true;}
  // Preserve the grip during travel. Undo individual corrections in reverse order.
  if(RETURN_BEFORE_DROP && !retrace())return false;
  if(!turn(90)||!drive(plan->firstCm))return false;
  if(plan->secondCm && (!turn(90)||!drive(plan->secondCm)))return false;
  if(!command("OPEN",800))return false;
  released=true;
  if(!setHolding(false))return false;
  // Backing away already undoes part of the final forward leg. Subtract it
  // from that leg so the return never starts by driving into the placed box.
  uint32_t back=(uint32_t)lroundf(RELEASE_BACKOFF_CM*MS_PER_CM);
  if(!used || journal[used-1].dir!='F' || back>journal[used-1].ms)
    return fail("Invalid release backoff");
  if(!moveTimed('B',back,false))return false;
  journal[used-1].ms-=back;
  if(RETURN_AFTER_DROP && !retrace())return false;
  return true;
}
bool safeId(const String &id) {
  if(!id.length()||id.length()>100)return false;
  for(unsigned i=0;i<id.length();i++) {
    char c=id[i];
    if(!isalnum((unsigned char)c)&&c!='-'&&c!='_')return false;
  }
  return true;
}
int idleEcho = 0;
// One sample between jobs. Never inject bytes into an active V4 command.
int idleMillimeters() {
  String line;
  int mm = -1;
  char extra;
  idleEcho = 0;
  // An older STM32 program answers without the reason code.
  int parts = requestLine("DIST?", line, 1000) ? sscanf(line.c_str(), "MM %d %d%c", &mm, &idleEcho, &extra) : 0;
  bool clean = parts == 2 || (parts == 1 && line == "MM " + String(mm));
  if (!clean || mm < 0 || mm > 5000) {stmName=""; return -1;}
  return mm; // 0 means an echo timeout. -1 means no valid STM32 reply.
}

// A task failure stops the robot. Only a fresh, confirmed job can move it again.
void pollTask() {
  failure=""; outcome=""; used=0; taskError=TASK_FAILED;
  halted=false;
  if(cancelled())return;
  String body;
  String query=String("?fw=50&build=")+String(BUILD)+"&cam="+(cameraOK?"1":"0")+"&held="+(holding?"1":"0");
  if(!registered){
    static bool reported=false;  // tell the laptop once why the board started
    registered=httpJson("/api/device/ready"+query+"&reset="+String(reported?0:(int)esp_reset_reason()),"{}",body);
    if(registered)reported=true;
    if(!registered){indicate(SERVER_ERROR);return;}
  }
  int sample = idleMillimeters();
  if (cancelled()) return;
  failure=""; // The task has its own independent link and range checks.
  if (sample>=0 && !stmName.length()) {
    String who;
    if (requestLine("PING",who,900) && who.startsWith("PONG ")) stmName=who.substring(5);
    failure="";
    if (cancelled()) return;
  }
  query += "&mm=" + String(sample) + "&echo=" + String(idleEcho) + "&stm=" + stmName + "&rssi=" + String((int)WiFi.RSSI()) + "&own=" + (eyesTrusted?"1":"0");
  if(!httpJson("/api/device/next-task"+query,"",body)){
    registered=false; indicate(SERVER_ERROR);return;
  }
  DynamicJsonDocument d(4096);
  if(deserializeJson(d,body) || !d.is<JsonObject>()){indicate(SERVER_ERROR);return;}
  if(d["task_id"].isNull()){indicate(!cameraOK?CAMERA_ERROR:holding?7:READY_IDLE);return;}
  Job j;
  j.id=d["task_id"] | ""; j.capture=d["capture_id"] | "";
  j.action=d["action"] | "";j.color=d["requested_color"] | "";
  j.location=d["relative_location"] | "";
  j.color.trim();j.location.trim();j.color.toUpperCase();j.location.toUpperCase();
  bool release=j.action=="release";
  bool motion=j.action=="pick" || j.action=="deliver";
  String key=j.id+"/"+j.capture;
  if(!safeId(j.id) || !safeId(j.capture) || key==lastId ||
     (d["protocol"]|0)!=50 || (!motion && !release && j.action!="check")){
    registered=false;indicate(TASK_FAILED);return;
  }
  if((motion && (holding || !j.color.length() || (j.action=="pick" && j.location!="FRONT"))) ||
     (release && !holding) || ((motion||release) && (!(d["movement_enabled"].is<bool>() && d["movement_enabled"].as<bool>()) || d["mode"]=="simulation"))){
    statusOf(j,"failed","Motion or gripper state mismatch");registered=false;return;
  }
  noteCount=0;
  sawItself=false;
  dropSaved();
  // The laptop already marked the task active. Report and start at once.
  if(motion && eyesTrusted) note(j,"Preparing motion");
  else if(!statusOf(j,"in_progress",release?"Preparing release":motion?"Preparing motion":"Camera check")){
    registered=false;indicate(SERVER_ERROR);return;
  }
  if(!history.putString("last",key)){
    statusOf(j,"failed","Cannot store task ID");registered=false;return;
  }
  lastId=key;
  bool uploaded=false,released=false,ok=false;
  if(motion || release)blinkGroup(3,80);
  if(WiFi.status()!=WL_CONNECTED) {
    taskError=NO_WIFI;
    fail("Wi-Fi lost before starting");
  } else if(!cancelled()){
    if(release){
      ok=ping() && command("OPEN",800) && setHolding(false);
      outcome="Gripper opened. Ready for another task.";
    } else ok=motion?executeJob(j,uploaded,released):checkOnly(j,uploaded);
  }
  if(!ok && (motion || release))stopRobot();
  if(savedJpeg){sendSavedPhoto(j);uploaded=true;}
  if(!ok){
    if(!failure.length())failure="Interrupted";
    if(!uploaded && !release)captureError(j,failure);
    if(released)failure="Release commanded. Inspect return path. "+failure;
    if(!statusOf(j,"failed",failure))registered=false;
    indicator=taskError;
    lastFlash=millis();
  } else {
    if(!statusOf(j,release?"released":j.action=="check"?"checked":j.action=="pick"?"picked":"completed",
           j.action=="deliver"?gripText()+" Delivery sequence finished. Verify placement.":outcome))registered=false;
    lastFlash=0;
  }
  // STOP is scoped to this job. A serial operator stop remains latched.
  halted=operatorStop;
  lastPoll=millis();
}

uint32_t lastCamera=0;
void setup() {
  pinMode(WHITE_LED,OUTPUT);
  digitalWrite(WHITE_LED,LOW);
  Serial.begin(115200);
  Serial2.begin(115200,SERIAL_8N1,13,14);
  delay(1200);
  Serial.printf("AGV7 Classic Live camera. Reset reason %d\n",(int)esp_reset_reason());
  haveStore=history.begin("agv4",false);
  if(haveStore){lastId=history.getString("last",""); holding=history.getBool("held",false);}
  { String eyes=history.getString("eyes","0"); eyesTrusted=eyes!="0"; swapRB=eyes=="2"; }
  cameraOK=initCamera();
  // A failed camera module still goes online, so the dashboard can say so.
  if(!haveStore) {Serial.println("Flash storage failed");disarm(CAMERA_ERROR);return;}
  WiFi.mode(WIFI_STA);WiFi.setSleep(false);WiFi.setAutoReconnect(true);
  connected();
  lastPoll=millis()-3000U;
}
void loop() {
  if (!armed || operatorStop) {indicate(operatorStop?TASK_FAILED:indicator);delay(20);return;}
  if (cancelled()){if(operatorStop)disarm(TASK_FAILED);return;}
  if (!connected()){registered=false;indicate(NO_WIFI);delay(30);return;}
  if (!cameraOK && millis()-lastCamera>=20000U) {
    lastCamera=millis();
    esp_camera_deinit();
    cameraOK=initCamera();
  }
  if (millis()-lastPoll>=400U) {
    lastPoll=millis();
    pollTask();
  }
  delay(10);
}
