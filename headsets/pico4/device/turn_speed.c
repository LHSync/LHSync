// Read-only Android sensor timing check. No camera access or motion history.
// Freestanding arm64 Android API 29 build, like p4reader. No root required.
extern void __libc_init(void*,void*,void*,void*);
extern int printf(const char*,...),clock_gettime(int,long*);
extern void qsort(void*,unsigned long,unsigned long,int(*)(const void*,const void*));
int main(int,char**);
void entry(void *sp){static void *ctors[8];__libc_init(sp,0,main,ctors);}
__asm__(".global _start\n_start: mov x0,sp\nb entry");

// android/sensor.h arm64 event ABI. Only angular speed leaves the device.
typedef struct {
 int version,sensor,type,reserved;
 long timestamp;
 float data[16]; unsigned char unused[16];
} Event;
_Static_assert(sizeof(Event)==104,"bad sensor event layout");
extern void *ASensorManager_getInstance(void);
extern void *ASensorManager_getDefaultSensor(void*,int);
extern int ASensorManager_getSensorList(void*,void***);
extern int ASensor_getType(const void*);
extern int ASensor_getMinDelay(const void*);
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
extern long read(int,void*,unsigned long);
extern int fflush(void*);
static int sync_clocks(void){
 char op;
 for(int k=0;k<32;k++){
  if(read(0,&op,1)!=1 || op!='p')return 0;
  long stamp=ns(1);
  printf("P %ld\n",stamp);fflush(0);
 }
 return 1;
}
int main(int argc,char **argv){
 void *loop=ALooper_prepare(1),*manager=ASensorManager_getInstance();
 if(!loop || !manager)return 2;
 void *queue=ASensorManager_createEventQueue(manager,loop,1,0,0);
 if(!queue)return 3;
 void **list=0,*gyro=0;
 int size=ASensorManager_getSensorList(manager,&list);
 for(int i=0;i<size;i++)if(ASensor_getType(list[i])==4){gyro=list[i];break;}
 if(!gyro || ASensorEventQueue_registerSensor(queue,gyro,5000,0)<0)return 4;
 printf("READY\n");fflush(0);
 if(!sync_clocks())return 5;
 long start=ns(1),end=start+20000000000L,prev=0;
 while(ns(1)<end){
  if(ALooper_pollOnce(20,0,0,0)==-4)break;
  Event events[32];
  long n;
  while(ns(1)<end && (n=ASensorEventQueue_getEvents(queue,events,32))>0){
   long a=ns(1),boot=ns(7),b=ns(1);
   long offset=boot-(a+b)/2;
   for(int i=0;i<n;++i){
    if(events[i].type!=4 || events[i].version!=sizeof(Event))continue;
    long stamp=events[i].timestamp-offset;
    if(stamp<start || stamp<=prev)continue;
    prev=stamp;
    float *v=events[i].data;
    printf("G %ld %.9g\n",stamp,v[0]*v[0]+v[1]*v[1]+v[2]*v[2]);
   }
   fflush(0);
  }
 }
 ASensorEventQueue_disableSensor(queue,gyro);
 ASensorManager_destroyEventQueue(manager,queue);
 printf("END\n");fflush(0);
 return sync_clocks()?0:6;
}
