#include "stm32f1xx_hal.h"
#include <assert.h>
#include <stdio.h>
#include <setjmp.h>
#include <string.h>
#undef GPIOA
#undef GPIOB
#undef GPIOC
#undef TIM1
#undef TIM2
#undef TIM3
#undef CoreDebug
static GPIO_TypeDef a,b,c;
static TIM_TypeDef t1,t2,t3;
static CoreDebug_Type fake_debug;
static uint16_t clock_us;
static TIM_TypeDef *tick(void) {t3.CNT=clock_us++;return &t3;}
#define TIM3 (tick())
#define TIM1 (&t1)
#define TIM2 (&t2)
#define CoreDebug (&fake_debug)
#define GPIOA (&a)
#define GPIOB (&b)
#define GPIOC (&c)
#undef USART1
static USART_TypeDef port;
#define USART1 (&port)
#define main bench_main
#include "../STM32/Core/Src/main.c"
#undef main
static int ping;
static uint32_t now, moving, drive_time, obs, count, starts, fast, slow;
static int source[200], pwm_at_sample[200];
/* Physical model: box distance changes only while the wheels turn. */
static int model, lose_below, drop_every, behind, friction_ms, fail_code;
static double box_mm, speed; static int run_ms, min_power, wall_mm;
static int fake_at,fake_n,fake_mm,fakes;
static int model_echo(void){
 if(fake_at&&box_mm<=fake_at&&fakes<fake_n){fakes++;return fake_mm;}
 int d=(int)(box_mm+.5);
 if(drop_every && obs%drop_every==0) return 0;
 if(lose_below && d<lose_below) return behind;
 return d;
}
static uint16_t pulse_start;
static void off(void) {assert(!a.ODR && t2.CCR1==t2.CCR2 && t2.CCR1==(braking?1000:0) && !drive_percent);}

static int link_mode;
static unsigned ticks, hold_ticks;
static unsigned beat_due;
static char reply[128];
HAL_StatusTypeDef HAL_UART_Transmit(UART_HandleTypeDef *h,const uint8_t *data,uint16_t size,uint32_t timeout) {
 (void)h;(void)timeout;
 strncat(reply,(const char *)data,size);
 return HAL_OK;
}
uint32_t HAL_GetTick(void){
 /* Time also passes for the echo pin while the firmware waits. */
 clock_us+=10; if(ping&&(uint16_t)(clock_us-pulse_start)>38000)ping=0;
 if(++ticks%100==0){
  now++;
  if (grip_angle==70 && !a.ODR) ++hold_ticks;
  if (a.ODR) {
   int bias=(a.ODR==20 || a.ODR==40) ? STRAIGHT_TRIM : 0;
   assert(t2.CCR1==(drive_percent-bias)*10 && t2.CCR2==(drive_percent+bias)*10);
  }
  if(a.ODR){drive_time++;if(drive_percent==65)fast++;else slow++;}
 }
 if(ticks%100==0 && model){
  /* Inertia: the wheels need time to speed up and the robot coasts. */
  double want=0;
  if(a.ODR==20){ if(++run_ms>friction_ms && (int)drive_percent>=min_power) want=(drive_percent-30)*.0045; }
  else if(!a.ODR) run_ms=0;
  speed+=(want-speed)/(!a.ODR&&t2.CCR1?12:40); if(box_mm>wall_mm) box_mm-=speed;
 }
 if(ticks%100==0) port.SR=0;
 if(link_mode==2 && drive_time>=30){port.SR=USART_SR_RXNE;port.DR='S';}
 else if(link_mode==0 && now-beat_due>=80){port.SR=USART_SR_RXNE;port.DR='~';beat_due=now;}
 return now;
}
static void check_pwm(void){
 if(a.ODR) {
  assert(a.ODR==20 && t2.CCR1==(drive_percent-STRAIGHT_TRIM)*10 && t2.CCR2==(drive_percent+STRAIGHT_TRIM)*10 && t1.CCR1==1611);
  assert(drive_percent>=58&&drive_percent<=100);
 } else off();
}
void HAL_Delay(uint32_t ms){
 now+=ms;check_pwm();
 if(a.ODR){
  assert(ms==63);moving++;drive_time+=ms;
  if(drive_percent==65)fast++;else slow++;
 }
}
void HAL_GPIO_WritePin(GPIO_TypeDef *p,uint16_t pins, GPIO_PinState state){
 if(p==&a && state) {assert(!a.ODR);starts++;}
 if(state) p->ODR |= pins; else p->ODR &= ~pins;
 if(p==&b && pins==TRIG && !state){
  check_pwm();if(model)source[obs%200]=model_echo();else assert(obs<count);pwm_at_sample[obs%200]=drive_percent;pulse_start=clock_us;ping=1;
  ++obs;
 }
}
GPIO_PinState HAL_GPIO_ReadPin(GPIO_TypeDef *p,uint16_t pin){
 assert(p==&b && pin==ECHO);check_pwm();
 if(fail_code==1)return GPIO_PIN_SET;
 if(!ping)return GPIO_PIN_RESET;
 unsigned us=(uint16_t)(clock_us-pulse_start);
 int d=source[(obs-1)%200];
 if(fail_code==1)return GPIO_PIN_SET;
 if(fail_code==2||us<300)return GPIO_PIN_RESET;
 if(!d){ if(us<38000)return GPIO_PIN_SET; ping=0;return GPIO_PIN_RESET; }
 if(d<0||us<300+(unsigned)(58*d/10))return GPIO_PIN_SET;
 ping=0;return GPIO_PIN_RESET;
}
static int checks=0;
/* start mm, echo lost below (0 = never), echo then shows (0 = none), drop every nth, friction */
static unsigned pick(double d,int lose,int far,int drop,int friction){
 model=1;box_mm=d;lose_below=lose;behind=far;drop_every=drop;friction_ms=friction;fail_code=0;
 obs=0;speed=0;drive_time=starts=0;run_ms=0;link_mode=0;gripper(100);hold_ticks=0;
 last_beat=beat_due=now;unsigned e=approach();off();
 assert(grip_angle==(e?100:70)); if(!e)assert(hold_ticks>=500&&stop_mm>=20&&stop_mm<=(estimated==2?80:60));
 ++checks;return e;
}
#define CMD(in,out) do{reply[0]=0;last_beat=beat_due=now;handle(in);off();if(strcmp(reply,out))fprintf(stderr,"%s: got [%s] expected [%s]\n",in,reply,out);assert(!strcmp(reply,out));}while(0)
#define STARTS(in,out) do{reply[0]=0;last_beat=beat_due=now;handle(in);off();if(strncmp(reply,out,strlen(out)))fprintf(stderr,"%s: got [%s] expected [%s...]\n",in,reply,out);assert(!strncmp(reply,out,strlen(out)));}while(0)
int main(void){
 htim1.Instance=TIM1;htim2.Instance=TIM2;now=0xfffff000U;clock_us=65200;
 min_power=0;wall_mm=0;
 double lo=999,hi=0;
#define NEARBY(name) do{if(box_mm<lo)lo=box_mm;if(box_mm>hi)hi=box_mm;}while(0)
#define SHOW(name) do{printf("%s: jaws close with the box at %.0f to %.0f mm\n",name,lo,hi);lo=999;hi=0;}while(0)
 for(int d=62;d<=1000;d++){unsigned e=pick(d,0,0,0,5);if(e||estimated)fprintf(stderr,"clean %d -> %u est %u at %.0f\n",d,e,estimated,box_mm);assert(!e&&!estimated&&box_mm<=61);NEARBY();}
 SHOW("Good echo");
 for(int d=20;d<62;d++)assert(!pick(d,0,0,0,5));
 lo=999;hi=0;
 /* Weak battery or heavy robot: nothing moves below this power. */
 for(min_power=50;min_power<=98;min_power+=6)for(int d=70;d<=400;d+=30){unsigned e=pick(d,0,0,0,20);if(e||estimated)fprintf(stderr,"needs %d%% from %d -> %u est %u at %.0f\n",min_power,d,e,estimated,box_mm);assert(!e&&box_mm>=30);NEARBY();}
 SHOW("Weak wheels");
 min_power=0;
 for(int n=2;n<=5;n++)for(int d=62;d<=1000;d+=40){unsigned e=pick(d,0,0,n,5);if(e)fprintf(stderr,"drop %d from %d -> %u at %.0f\n",n,d,e,box_mm);assert(!e);NEARBY();}
 SHOW("Some echoes missing");
 for(int far=0;far<=1700;far+=850)for(int f=0;f<=40;f+=20)for(int l=65;l<=100;l+=5)for(int d=150;d<=400;d+=50){
  unsigned e=pick(d,l,far,0,f);if(e)fprintf(stderr,"lost<%d behind %d friction %d from %d -> %u at %.0f\n",l,far,f,d,e,box_mm);
  assert(!e);NEARBY();}
 SHOW("Echo lost near the box");
 /* Echo gone for good at any distance: must stop well before the box. */
 for(int far=0;far<=1700;far+=850)for(int f=0;f<=40;f+=20)for(int l=130;l<=480;l+=10){
  unsigned e=pick(500,l,far,0,f);
  if(l-box_mm>95||box_mm<48||e>2||(!e&&!estimated))fprintf(stderr,"echo lost at %d (behind %d, friction %d): result",l,far,f),fprintf(stderr," %d result %u, box at %.0f\n",l,e,box_mm);
  assert(e==1||e==2||(!e&&estimated));assert(l-box_mm<=95&&box_mm>=48);if(e)assert(box_mm>=60);if(!e)NEARBY();}
 SHOW("Echo lost farther away");
 for(int m=0;m<=98;m+=49){min_power=m;assert(pick(300,9999,0,0,5)==1&&box_mm>190);}   /* never heard */
 min_power=0;
 /* False short readings, also as the very first ones, must never close the jaws early. */
 {int runs=0,again=0;for(int n=1;n<=3;n++)for(int m=20;m<=300;m+=10)for(int at=90;at<=400;at+=5){
  fake_at=at;fake_n=n;fake_mm=m;fakes=0;unsigned e=pick(400,0,0,0,5);
  if(e==1&&box_mm>61&&n>1){again++;runs++;continue;}   /* open jaws, new photo */
  if(e||box_mm>61)fprintf(stderr,"%d false %d mm at %d: result %u est %u, box at %.0f\n",n,m,at,e,estimated,box_mm);
  assert(!e&&box_mm<=61);runs++;}
 fake_at=0;printf("False readings: %d runs, jaws never closed early, %d asked for a new photo\n",runs,again);}
 wall_mm=139;assert(pick(200,0,0,0,5)==3&&box_mm>=138);  /* something blocks the robot */
 wall_mm=74;assert(!pick(200,0,0,0,5)&&estimated==2);     /* box pushed along at 7.4 cm */
 wall_mm=0;
 for(int m=58;m<=98;m+=20){min_power=m;uint32_t t=now;pick(400,0,0,0,20);printf("400 mm, wheels need %d%%: %.1f s\n",m,(now-t)/1000.0);t=now;pick(122,0,0,0,20);printf("122 mm, wheels need %d%%: %.1f s\n",m,(now-t)/1000.0);}
 min_power=0;
 model=1;lose_below=drop_every=0;friction_ms=5;gripper(100);
 CMD("PING","PONG AGV4_80\n");CMD("STOP","OK STOP\n");CMD("MOVE FWD 85 200","ERR CMD\n");
 CMD("V4 F 5001","ERR 8\n");CMD("V4 S 5001","ERR 8\n");CMD("V4 R 3001","ERR 8\n");CMD("V4 L 0","ERR 8\n");CMD("V4 F 80x","ERR 8\n");
 CMD("V4 L 142 75","DONE L 142 75\n");CMD("V4 R 20 100","DONE R 20 100\n");CMD("V4 L 142 54","ERR 8\n");CMD("V4 L 142 101","ERR 8\n");CMD("V4 L 142 ","ERR 8\n");CMD("V4 F 142 75","ERR 8\n");CMD("V4 L 3001 75","ERR 8\n");
 CMD("V4 B 1400","DONE B 1400\n");CMD("V4 R 1080","DONE R 1080\n");CMD("V4 L 2160","DONE L 2160\n");CMD("V4 OPEN","DONE OPEN\n");
 box_mm=150;CMD("DIST?","MM 150 0\n");box_mm=3900;CMD("DIST?","MM 3900 0\n");
 lose_below=9999;behind=0;CMD("DIST?","MM 0 3\n");
 fail_code=2;CMD("DIST?","MM 0 2\n");fail_code=1;CMD("DIST?","MM 0 1\n");fail_code=0;lose_below=0;
 box_mm=2000;speed=0;CMD("V4 S 800","MOVED 800\n");assert(box_mm<1830&&box_mm>1780);
 lose_below=9999;box_mm=3000;STARTS("V4 S 800","MOVED 8");lose_below=0;
 box_mm=300;STARTS("V4 S 2000","MOVED ");assert(box_mm>200);   /* stops itself */
 lose_below=9999;behind=0;box_mm=900;speed=0;gripper(100);STARTS("V4 PICK","ERR 1 0 ");lose_below=0;
 gripper(100);speed=0;box_mm=200;STARTS("V4 PICK","PICKED 200 ");assert(grip_angle==70);
 CMD("V4 B 360","DONE B 360\n");CMD("V4 F 2680","DONE F 2680\n");assert(grip_angle==70&&t1.CCR1==1277);
 CMD("V4 PICK","ERR 7\n");CMD("V4 OPEN","DONE OPEN\n");
 fake_debug.DHCSR=1;assert(pick(300,0,0,0,5)==4);fake_debug.DHCSR=0;
 box_mm=3000;
 link_mode=1;drive_time=0;CMD("V4 F 4720","ERR 5\n");assert(drive_time<=401);
 link_mode=1;drive_time=0;CMD("V4 S 2000","ERR 5\n");assert(drive_time<=470);
 link_mode=2;drive_time=0;CMD("V4 F 4720","ERR 6\n");assert(drive_time<=32);
 printf("%d modelled pickups + command, sensor fault and link checks passed\n",checks);
}
