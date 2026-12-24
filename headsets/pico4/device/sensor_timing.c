// Read-only Android sensor timing check. No camera access or motion history.
// Freestanding arm64 Android API 29 build, like p4reader. No root required.
extern void __libc_init(void*,void*,void*,void*);
extern int printf(const char*,...),clock_gettime(int,long*);
extern void qsort(void*,unsigned long,unsigned long,int(*)(const void*,const void*));
int main(int,char**);
void entry(void *sp){static void *ctors[8];__libc_init(sp,0,main,ctors);}
__asm__(".global _start\n_start: mov x0,sp\nb entry");

// android/sensor.h arm64 event ABI. The payload is ignored.
typedef struct {
 int version,sensor,type,reserved;
 long timestamp;
 unsigned char unused[80];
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
static int cmp(const void *pa,const void *pb) {
 long a=*(const long*)pa,b=*(const long*)pb;
 return (a>b)-(a<b);
}
enum { MAX_SAMPLES=16000 };
typedef struct {
 int type,period;
 const char *label;
 void *device;
 long first,last,maxgap;
 int n,bad,negative,late;
 long ages[MAX_SAMPLES];
} Stats;
static Stats sensors[]={{4,5000,"gyro"},{1,5000,"accel"},{16,5000,"raw_gyro"},{35,5000,"raw_accel"}};
enum { N=sizeof(sensors)/sizeof(sensors[0]) };
int main(int argc,char **argv){
 void *loop=ALooper_prepare(1),*manager=ASensorManager_getInstance();
 if(!loop || !manager)return 2;
 void *queue=ASensorManager_createEventQueue(manager,loop,1,0,0);
 if(!queue)return 3;
 printf("clock_delta_us=%ld pose6dof_available=%d\n",(ns(7)-ns(1))/1000,
        ASensorManager_getDefaultSensor(manager,28)!=0);
 int active=0;
 void **list=0;
 int size=ASensorManager_getSensorList(manager,&list);
 printf("public sensors=%d types",size);
 for(int i=0;i<size;i++)printf(" %d",ASensor_getType(list[i]));
 printf("\n");
 for(int k=0;k<N;k++){
  Stats *s=sensors+k;
  s->device=ASensorManager_getDefaultSensor(manager,s->type);
  for(int i=0;i<size && !s->device;i++)
    if(ASensor_getType(list[i])==s->type)s->device=list[i];
  if(!s->device){printf("%s unavailable\n",s->label);continue;}
  int min=ASensor_getMinDelay(s->device);
  if(s->period<min)s->period=min;
  int rc=ASensorEventQueue_registerSensor(queue,s->device,s->period,0);
  printf("%s request_us=%d min_us=%d rc=%d\n",s->label,s->period,min,rc);
  if(rc<0)s->device=0;else active++;
 }
 long start=ns(1),end=start+8000000000L;
 while(active && ns(1)<end){
  if(ALooper_pollOnce(20,0,0,0)==-4)break;
  Event events[32];
  long n;
  while(ns(1)<end && (n=ASensorEventQueue_getEvents(queue,events,32))>0){
   long now=ns(7);
   for(int i=0;i<n;++i)for(int k=0;k<N;++k){
    Stats *s=sensors+k;
    if(events[i].type!=s->type || s->n>=MAX_SAMPLES)continue;
    long stamp=events[i].timestamp;
    if(events[i].version!=sizeof(Event) || stamp<=s->last){s->bad++;continue;}
    long gap=stamp-s->last;
    if(s->n && gap>s->maxgap)s->maxgap=gap;
    if(!s->n)s->first=stamp;
    s->last=stamp;
    long age=(now-stamp)/1000;
    s->ages[s->n++]=age;
    if(age<0)s->negative++;
    if(age>20000)s->late++;
   }
  }
 }
 printf("elapsed_ms=%ld clock_delta_end_us=%ld\n",(ns(1)-start)/1000000,(ns(7)-ns(1))/1000);
 for(int k=0;k<N;k++)if(sensors[k].device)ASensorEventQueue_disableSensor(queue,sensors[k].device);
 ASensorManager_destroyEventQueue(manager,queue);
 for(int k=0;k<N;k++){
  Stats *s=sensors+k;
  int n=s->n;
  qsort(s->ages,n,sizeof(long),cmp);
  printf("%s count=%d hz=%.2f median_us=%ld p95_us=%ld maxgap_us=%ld invalid=%d future=%d late20ms=%d\n",
         s->label,n,n>1?(n-1)*1e9/(s->last-s->first):0.,s->ages[n/2],s->ages[n*95/100],s->maxgap/1000,s->bad,s->negative,s->late);
 }
 return sensors[0].n>1 || sensors[2].n>1 ? 0:4;
}
