#define _GNU_SOURCE
#include "headset.h"
#include <arpa/inet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <math.h>
#include <signal.h>
#include <sys/prctl.h>

const char *const hs_capture_name="PICO";
static char rig[8192];
static unsigned allowed;
static int valid;
int pico_peer(unsigned a){return a==allowed || a==htonl(0x7f000001);}
void hs_log(const char *s){fprintf(stderr,"%s\n",s);}
// Static musl build. Only run fixed getprop commands, never shell device data.
static char product[96],model[96],firmware[96];
static void prop(char *out,const char *command,const char *fallback){
 FILE *in=popen(command,"r");
 if(in){
  if(!fgets(out,96,in)) out[0]=0;
  pclose(in);
 }
 out[strcspn(out,"\r\n")]=0;
 if(!out[0])snprintf(out,96,"%s",fallback);
 for(char *p=out;*p;p++)if(!strchr("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_. ",*p))*p='_';
}
const char *pico_product(void){return product;}
void hs_device_info(char *s,char *m,char *f,size_t n){
 prop(product,"/system/bin/getprop ro.product.device","unknown");
 prop(model,"/system/bin/getprop ro.product.model","PICO");
 prop(firmware,"/system/bin/getprop ro.build.display.id","unknown");
 snprintf(s,n,"PICO4-local");snprintf(m,n,"%s",model);snprintf(f,n,"%s",firmware);
}
static int numbers(char *yaml,char *key,double *v,int n){
 char *p=strstr(yaml,key);if(!p||!(p=strchr(p,'[')))return 0;
 for(int i=0;i<n;i++){
  char *end;v[i]=strtod(p+1,&end);
  if(end==p+1||!isfinite(v[i]))return 0;
  p=end;while(*p==' '||*p=='\r'||*p=='\n')p++;
  if(*p!=(i==n-1?']':','))return 0;
 }
 return 1;
}
// Fit the unified omnidirectional radial mapping over the usable hemisphere.
// Angle polynomial in normalized pixels, with Brown tangential terms.
static int lens(double xi,double *d,double *k){
 // Cubic interpolation of (rho/theta-1)/theta^2 in theta^2.
 const double t[4]={.44,.9,1.27,1.52};
 for(int i=0;i<4;i++)k[i]=0;
 for(int i=0;i<4;i++){
   double a=t[i]*t[i],r=sin(t[i])/(xi+cos(t[i]));
   double weight=((1+xi)*r*(1+r*r*(d[0]+r*r*d[1]))/t[i]-1)/a;
   double poly[4]={1,0,0,0};
   for(int j=0;j<4;j++)if(i!=j){
     double b=t[j]*t[j];
     weight/=a-b;
     for(int l=3;l>0;l--)poly[l]=poly[l-1]-b*poly[l];
     poly[0]*=-b;
   }
   for(int j=0;j<4;j++)k[j]+=weight*poly[j];
 }
 for(int i=1;i<=155;i++){
   double z=i*.01,r=sin(z)/(xi+cos(z)),a=z*z;
   double target=(1+xi)*r*(1+r*r*(d[0]+r*r*d[1]));
   double estimate=z*(1+a*(k[0]+a*(k[1]+a*(k[2]+a*k[3]))));
   if(!(fabs(target-estimate)<.001))return 0;
 }
 return 1;
}
static int calibrate(void){
 FILE *out=fmemopen(rig,sizeof rig,"w");if(!out)return 0;
 fprintf(out,"{\"kind\":\"lhsync_rig\",\"version\":1,\"headset\":{\"model\":\"%s\",\"codename\":\"%s\",\"camera_api\":\"pxr\"},\"frames\":{\"time\":\"exposure\",\"periods_s\":[0.033333333]},\"dots\":\"dim\",\"cameras\":[",model,product);
 for(int c=0;c<4;c++){
  char path[128],y[4096]={0};
  snprintf(path,sizeof path,"/mnt/vendor/persist/pvr/mav0/cam%d/sensor.yaml",c);
  FILE *in=fopen(path,"r");if(!in)goto fail;
  size_t len=fread(y,1,sizeof y-1,in);fclose(in);
  double b[16],v[5],d[4],k[4],sz[2];
  if(!len||!strstr(y,"camera_model: omni")||!strstr(y,"distortion_model: radtan")||
    !numbers(y,"resolution:",sz,2)||sz[0]!=640||sz[1]!=480||
    !numbers(y,"data:",b,16)||!numbers(y,"intrinsics:",v,5)||
    !numbers(y,"distortion_coefficients:",d,4)||v[0]<2||v[0]>5||!lens(v[0],d,k))goto fail;
  double s=1+v[0];
  fprintf(out,"%s{\"id\":%d,\"size\":[640,480],\"lens\":{\"model\":\"fisheye62\",\"f\":[%.9g,%.9g],\"c\":[%.9g,%.9g],\"k\":[%.10g,%.10g,%.10g,%.10g,0,0],\"p\":[%.10g,%.10g]},\"head_from_camera\":[",c?",":"",c,v[1]/s,v[2]/s,v[3],v[4],k[0],k[1],k[2],k[3],d[3]/s,d[2]/s);
  // IMU body X up, Y left, Z back. Use the sensor rig origin; room calibration is generated locally.
  double h[12]={-b[4],-b[5],-b[6],-b[7],b[0],b[1],b[2],b[3],b[8],b[9],b[10],b[11]};
  for(int j=0;j<12;j++)fprintf(out,"%s%.10g",j?",":"",h[j]);
  fprintf(out,"]}");
 }
 fprintf(out,"]}");return fclose(out)==0;
fail:fclose(out);return 0;
}
void hs_init(int argc,char **argv){
 if(argc!=2||inet_pton(AF_INET,argv[1],&allowed)!=1||!allowed)exit(2);
 valid=calibrate();if(!valid){hs_log("Unsupported PICO rig");exit(3);}
}
int hs_calibration(char **data,size_t *len,char *name,size_t n,const char *use){
 if(!valid)return -1;
 snprintf(name,n,"pico4.json");*len=strlen(rig);*data=strdup(rig);return *data?0:-1;
}
int hs_self_check(char *msg,size_t n){
 if(access("./p4reader",X_OK)||!calibrate()){snprintf(msg,n,"pico4 missing reader or calibration");return -1;}
 msg[0]=0;return 0;
}
pid_t hs_capture_start(int fd,char *msg,size_t n){
 snprintf(msg,n,"PICO 0.5 gyro + short exposures");
 pid_t parent=getpid(),pid=fork();
 if(!pid){
  prctl(PR_SET_PDEATHSIG,SIGTERM);
  if(getppid()!=parent)_exit(1);
  setsid();dup2(fd,1);dup2(fd,2);
  for(int i=3;i<1024;i++)close(i);
  execl("./p4reader","p4reader",(char*)0);_exit(127);
 }
 if(pid<0)snprintf(msg,n,"fork failed");
 return pid;
}
const char *hs_updater(void){return NULL;}
const char *hs_relay_key(void){return NULL;}
void hs_relay_line(const char *s,size_t n){}
void hs_relay_end(void){}
