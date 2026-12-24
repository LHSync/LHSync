// android/sensor.h arm64 event ABI. Only angular speed leaves the device.
typedef struct {
 int version,sensor,type,reserved;
 long timestamp;
 float data[16]; unsigned char unused[16];
} Event;
_Static_assert(sizeof(Event)==104,"bad sensor event layout");
extern void *ASensorManager_getInstance(void);
extern int ASensorManager_getSensorList(void*,void***);
extern int ASensor_getType(const void*);
extern void *ALooper_prepare(int);
extern int ALooper_pollOnce(int,int*,int*,void**);
extern void *ASensorManager_createEventQueue(void*,void*,int,void*,void*);
extern int ASensorManager_destroyEventQueue(void*,void*);
extern int ASensorEventQueue_registerSensor(void*,const void*,int,long);
extern int ASensorEventQueue_disableSensor(void*,const void*);
extern long ASensorEventQueue_getEvents(void*,Event*,unsigned long);

static long ns(int clockid) {
 long t[2]={0};
 clock_gettime(clockid,t);
 return t[0]*1000000000L+t[1];
}

// Same thread and pipe as the reader. A missing sensor leaves cameras operational.
static void *gm, *gq, *gs;
static long gyro_last;
static void gyro_start(void){
 void *loop=ALooper_prepare(1);
 gm=ASensorManager_getInstance();
 if(!loop || !gm)return;
 void **list=0;
 int n=ASensorManager_getSensorList(gm,&list);
 for(int i=0;i<n;i++)if(ASensor_getType(list[i])==4){gs=list[i];break;}
 if(!gs)return;
 gq=ASensorManager_createEventQueue(gm,loop,1,0,0);
 if(gq && ASensorEventQueue_registerSensor(gq,gs,5000,0)<0){
  ASensorManager_destroyEventQueue(gm,gq);gq=0;
 }
}
static void gyro_stop(void){
 if(!gq)return;
 ASensorEventQueue_disableSensor(gq,gs);
 ASensorManager_destroyEventQueue(gm,gq);
 gq=0;
}
static void gyro_read(void){
 if(!gq)return;
 Event e[32];
 ALooper_pollOnce(0,0,0,0);
 long n=ASensorEventQueue_getEvents(gq,e,32);
 if(n<=0)return;
 // Sensor events use BOOTTIME. Re-evaluate the suspend offset after sleep.
 long a=ns(1),boot=ns(7),b=ns(1);
 if(b-a>1000000L)return;
 long delta=boot-(a+b)/2;
 char buf[1536];
 int used=0;
 for(int i=0;i<n;i++){
  if(e[i].version!=sizeof(Event)||e[i].type!=4)continue;
  long t=e[i].timestamp-delta;
  if(t<=gyro_last || t>b || t<b-150000000L)continue;
  float *v=e[i].data;
  float speed=__builtin_sqrtf(v[0]*v[0]+v[1]*v[1]+v[2]*v[2])*57295.7795f;
  if(!(speed>=0 && speed<=2000000))continue;
  gyro_last=t;
  int k=snprintf(buf+used,sizeof buf-used,"G %ld %d\n",t/1000,(int)(speed+0.5f));
  if(k<=0 || k>=(int)sizeof buf-used)break;
  used+=k;
 }
 if(used && write(1,buf,used)!=used)stop=1;
}
