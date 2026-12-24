// PXR four-camera ABI, 640x480. Verify live frames before enabling autostart.
// Freestanding build links Android libc and libdl. No images leave this process.
extern void __libc_init(void*,void*,void*,void*);
extern int printf(const char*,...),usleep(unsigned),atoi(const char*),fflush(void*);
extern void *dlopen(const char*,int),*dlsym(void*,const char*);
extern char *dlerror(void);
int main(int,char**);
void entry(void *sp){static void *ctors[8];__libc_init(sp,0,main,ctors);}
__asm__(".global _start\n_start: mov x0,sp\nb entry");
typedef struct {unsigned a,b,c,d,e,pad; unsigned long f,g,h; unsigned i,j; unsigned char *data;} Frame;

#include "../common/blobs.h"
extern int clock_gettime(int,long*),snprintf(char*,unsigned long,const char*,...);
extern long write(int,const void*,unsigned long);
extern void *memcpy(void*,const void*,unsigned long);
extern void (*signal(int,void(*)(int)))(int);
static volatile int stop;
#include "gyro.h"
static void done(int s){stop=1;}
static unsigned char pixels[640*480],hot[1200];
static unsigned short cells[1200];
static int lab[1200];
static struct bl_bufs buf={pixels,cells,lab,hot,1200};
static long mono(void){long t[2];clock_gettime(1,t);return t[0]*1000000000+t[1];}
static long qt(void){
 unsigned long a,hz;
 __asm__ volatile("mrs %0,cntvct_el0":"=r"(a));
 __asm__ volatile("mrs %0,cntfrq_el0":"=r"(hz));
 return a/hz*1000000000+(a%hz)*1000000000/hz;
}
static void emit(Frame *x,long stamp){
 memcpy(pixels,x->data,307200);
 unsigned sum=0;
 for(unsigned i=0;i<307200;i++)sum+=pixels[i];
 int mean=sum/30720;
 struct bl_out o;
 int count=bl_scan(&buf,640,480,mean,32,&o);
 char line[3072];
 int n=snprintf(line,sizeof line,"F %u %u %ld %d %d",x->a,(unsigned)x->h,stamp/1000,mean,count);
 for(int i=0;i<count;i++) n+=snprintf(line+n,sizeof line-n," %llu %llu %u %d",o.sx[i]/o.np[i],o.sy[i]/o.np[i],o.np[i],o.pk[i]);
 line[n++]='\n';
 if(write(1,line,n)!=n)stop=1;
}
int main(int argc,char**argv){
 signal(15,done);signal(2,done);
 void *l=dlopen("/system/lib64/libtrackingclient.pxr.so",2);
 if(!l)return 2;
 void *(*create)(void)=dlsym(l,"CreateClient");
 int (*attach)(void*,int)=dlsym(l,"AttachCamera"),(*detach)(void*,int)=dlsym(l,"DetachCamera");
 int (*get)(void*,int,Frame*)=dlsym(l,"GetCameraControllerFrame");
 if(!create||!get||!attach||!detach)return 3;
 void *ctx=create();if(!ctx)return 4;
 int type[4]={0,3,4,5},ok[4]={0};
 unsigned long last[4]={0};
 for(int i=0;i<4;i++)ok[i]=attach(ctx,type[i])==0;
 long start=mono(),lastgood=start;
 gyro_start();
 while(!stop){
  gyro_read();
  long now=mono(),offset=now-qt();
  for(int i=0;i<4;i++){
   if(!ok[i])continue;
   Frame x={0};
   if(get(ctx,type[i],&x)||x.a!=i||x.b!=640||x.c!=480||x.i!=307200||!x.data||x.h==last[i])continue;
   last[i]=x.h;
   long stamp=(long)x.g+offset;
   if(argc>1)printf("cam%u age_us %ld\n",x.a,(now-stamp)/1000);
   if(stamp>now+5000000||stamp<now-150000000)continue;
   lastgood=now;
   emit(&x,stamp);
  }
  if(now-lastgood>8000000000L || (argc>1&&now-start>1000000000L))break;
  usleep(3000);
 }
 gyro_stop();
 for(int i=0;i<4;i++)if(ok[i])detach(ctx,type[i]);
 return 0;
}
