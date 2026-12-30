// PolyForm-Noncommercial-1.0.0 (see LICENSE). Small driverless IPP endpoint for a trusted LAN.
#include <stdint.h>
#include <stdbool.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#ifdef ESP_PLATFORM
#include "lwip/sockets.h"
#include "mdns.h"
#include "esp_timer.h"
#include "esp_mac.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
static SemaphoreHandle_t accept_lock;
extern int status(void),jobs(void);
extern bool submit(uint8_t*,size_t),submit_raw(uint8_t*,size_t),printer_wait_idle(void);
extern void printer_job_usb_reset(void),printer_raw_done(void);
extern int64_t printer_job_usb_us(void);
static int now(void){return esp_timer_get_time()/1000000;}
#define PORT 631
#define RAW_PORT 9100
#else
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <signal.h>
#include <time.h>
#define PORT 18632
#define RAW_PORT 19100
static int status(void){return 2;}
static int now(void){return time(NULL)%1000000;}
#endif
#define RAW_CHUNK 16384
#ifdef ESP_PLATFORM
extern const char *printer_name(void);
#define NAME printer_name()
#else
#define NAME "PrintBridge USB Printer"
#endif
#define A4 "iso_a4_210x297mm"
// Match HP 1020's 4.064 mm physical unprintable border (192px@1200 / 96px@600).
#define MARGIN_UM 407
// Match the tested iOS profile (RS1200 gives true 1200x600 effective sampling).
#define URF_RES "RS1200"
// A single high-entropy A4 page at 1200 dpi can exceed 128 MiB.
// Bound the streamed request, not an in-memory page allocation.
#define MAX_REQUEST (512*1024*1024)
typedef uint8_t U;
extern int raster(void*,int(*)(void*,U*,int),bool(*)(U*,size_t));
static char uuid[48]="urn:uuid:6ed33d32-03bb-4a43-84b0-000000000000";
static atomic_int jid,js,created,done;
static atomic_bool busy;
#ifdef ESP_PLATFORM
static atomic_int last_net,last_cpu,last_usb;
static int64_t usb_stall_us;
void metrics(int *out){
 out[0]=last_net;out[1]=last_cpu;out[2]=last_usb;out[3]=busy;
}
#endif
static atomic_flag lock=ATOMIC_FLAG_INIT;
#ifdef ESP_PLATFORM
bool maintenance_begin(void){
 if(atomic_flag_test_and_set(&lock))return false;
 if(js==3&&now()-created>120){js=8;done=now();busy=false;}
 int mode=status();
 if(busy||mode==3||mode==1){atomic_flag_clear(&lock);return false;}
 return true;
}
void maintenance_end(void){atomic_flag_clear(&lock);}
#endif
static bool ready(void){int s=status();return s==2||s==6;}
unsigned web_submit(U *p,size_t n){
 if(atomic_flag_test_and_set(&lock))return false;
 unsigned ok=0;
#ifdef ESP_PLATFORM
 extern unsigned submit_web_page(U *,size_t);
 if(!busy)ok=submit_web_page(p,n);
#endif
 atomic_flag_clear(&lock);return ok;
}
static bool emit(U *p,size_t n){
#ifdef ESP_PLATFORM
 int64_t started=esp_timer_get_time();
 for(int i=0;i<6000;i++){
  if(js!=5){free(p);return false;}
  if(submit(p,n)){usb_stall_us+=esp_timer_get_time()-started;return true;}
  int s=status();
  if(s==4||s==0||s==5){free(p);return false;}
  vTaskDelay(pdMS_TO_TICKS(5));
 }
 free(p);
 return false;
#else
 static int seq;
 char file[64];snprintf(file,sizeof file,"tests/job-%d.zjs",++seq);
 FILE *f=fopen(file,"wb");if(!f){free(p);return false;}
 bool ok=fwrite(p,1,n,f)==n;free(p);fclose(f);return ok;
#endif
}
typedef struct {
 int fd,at,end,len,used;
 int64_t wait_us;
 bool chunk,first,eof,reuse;
 U in[16384],out[6144];
 int pos,op,id,copies;
 char uri[96],web[80],fmt[80],media[80],sides[64],compression[32];
} Conn;
static bool sendall(int fd,const void *buf,int n){
 const U *p=buf;while(n>0){int k=send(fd,p,n,0);if(k<1)return false;p+=k;n-=k;}return true;
}
static bool take(Conn *c,void *buf,int n){
 U *p=buf;
 while(n>0){
  if(c->at==c->end){
#ifdef ESP_PLATFORM
   int64_t t=esp_timer_get_time();
#endif
   c->at=0;c->end=recv(c->fd,c->in,sizeof c->in,0);
#ifdef ESP_PLATFORM
   c->wait_us+=esp_timer_get_time()-t;
#endif
   if(c->end<=0)return false;
  }
  int k=c->end-c->at;if(k>n)k=n;
  memcpy(p,c->in+c->at,k);p+=k;c->at+=k;n-=k;
 }
 return true;
}
static bool getline_http(Conn *c,char *s,int cap){
 for(int i=0;i<cap-1;i++){
  if(!take(c,s+i,1)||!s[i])return false;
  if(s[i]=='\n'){s[i>0&&s[i-1]=='\r'?i-1:i]=0;return true;}
 }
 return false;
}
static int body(void *arg,U *p,int n){
 Conn *c=arg;int left=n;
 while(left){
  if(!c->len&&c->chunk&&!c->eof){
   char line[128],*end;
   if(!c->first&&(!getline_http(c,line,sizeof line)||*line))return -1;
   c->first=false;
   if(!getline_http(c,line,sizeof line))return -1;
   unsigned long z=strtoul(line,&end,16);
   if(end==line||(*end&&*end!=';')||z>MAX_REQUEST)return -1;
   c->len=z;
   if(!z){c->eof=true;if(!getline_http(c,line,sizeof line)||*line)return -1;}
  }
  if(!c->len)return left==n?0:-1;
  int k=c->len<left?c->len:left;
  if((c->used+=k)>MAX_REQUEST||!take(c,p,k))return -1;
  left-=k;c->len-=k;p+=k;
 }
 return 1;
}
static int body_some(void *arg,U *p,int cap){
 Conn *c=arg;
 if(!c->len&&c->chunk&&!c->eof){
  char line[128],*end;
  if(!c->first&&(!getline_http(c,line,sizeof line)||*line))return -1;
  c->first=false;
  if(!getline_http(c,line,sizeof line))return -1;
  unsigned long z=strtoul(line,&end,16);
  if(end==line||(*end&&*end!=';')||z>MAX_REQUEST)return -1;
  c->len=z;
  if(!z){c->eof=true;if(!getline_http(c,line,sizeof line)||*line)return -1;}
 }
 if(!c->len)return 0;
 int k=c->len<cap?c->len:cap;
 if(c->at<c->end){
  int avail=c->end-c->at;
  if(k>avail)k=avail;
  if(k>MAX_REQUEST-c->used)return -1;
  memcpy(p,c->in+c->at,k);
  c->at+=k;c->len-=k;c->used+=k;
  return k;
 }
 if(k>MAX_REQUEST-c->used)return -1;
 if(k>=512){
#ifdef ESP_PLATFORM
  int64_t t=esp_timer_get_time();
#endif
  int r=recv(c->fd,p,k,0);
#ifdef ESP_PLATFORM
  c->wait_us+=esp_timer_get_time()-t;
#endif
  if(r<=0)return -1;
  c->len-=r;c->used+=r;
  return r;
 }
 int want=c->chunk?(int)sizeof c->in:(c->len<(int)sizeof c->in?c->len:(int)sizeof c->in);
#ifdef ESP_PLATFORM
 int64_t t=esp_timer_get_time();
#endif
 c->at=0;c->end=recv(c->fd,c->in,want,0);
#ifdef ESP_PLATFORM
 c->wait_us+=esp_timer_get_time()-t;
#endif
 if(c->end<=0){c->end=0;return -1;}
 if(k>c->end)k=c->end;
 memcpy(p,c->in,k);
 c->at=k;c->len-=k;c->used+=k;
 return k;
}
static int number(U *p){return (int)((uint32_t)p[0]<<24|p[1]<<16|p[2]<<8|p[3]);}
static bool parse(Conn *c){
 char key[256];U val[1025],b[2];int group=0;
 while(c->used<65536){
  if(body(c,b,1)!=1)return false;
  int tag=b[0];if(tag==3)return group!=0;
  if(tag<16){group=tag;continue;}
  if(body(c,b,2)!=1)return false;
  int n=b[0]*256+b[1];if(n>255||body(c,(U*)key,n)!=1)return false;
  key[n]=0;
  if(body(c,b,2)!=1)return false;
  n=b[0]*256+b[1];if(n>1024||body(c,val,n)!=1)return false;
  val[n]=0;
  if(!strcmp(key,"job-id")&&n==4)c->id=number(val);
  if(!strcmp(key,"job-uri")){char *s=strrchr((char*)val,'/');if(s)c->id=atoi(s+1);}
  if(!strcmp(key,"copies")&&n==4)c->copies=number(val);
#define FIELD(k,f) if(!strcmp(key,k)){if(n>=sizeof(c->f))return false;memcpy(c->f,val,n+1);}
  FIELD("document-format",fmt)
  FIELD("sides",sides)
  FIELD("compression",compression)
  FIELD("media",media)
 }
 return false;
}
static void add(Conn *c,int tag,const char *name,const void *data,int n){
 int l=strlen(name);if(c->pos+6+l+n>sizeof c->out){c->pos=sizeof c->out;return;}
 U *p=c->out+c->pos;*p++=tag;*p++=l>>8;*p++=l;memcpy(p,name,l);p+=l;
 *p++=n>>8;*p++=n;memcpy(p,data,n);c->pos+=5+l+n;
}
static void num(Conn *c,int t,const char *k,int v){U b[]={v>>24,v>>16,v>>8,v};add(c,t,k,b,4);}
static void str(Conn *c,int t,const char *k,const char *s){add(c,t,k,s,strlen(s));}
#define S(t,k,v) str(c,t,k,v)
#define K(k,v) S(0x44,k,v)
#define I(k,v) num(c,0x21,k,v)
#define E(k,v) num(c,0x23,k,v)
#define B(k,v) add(c,0x22,k,(U[]){!!(v)},1)
#define MEMBER(v) S(0x4a,"",v)
static void sizecol(Conn *c,const char *k,bool full){
 S(0x34,k,"");
 if(full){MEMBER("media-size");S(0x34,"","");}
 MEMBER("x-dimension");I("",21000);MEMBER("y-dimension");I("",29700);S(0x37,"","");
 if(full){
  MEMBER("media-bottom-margin");I("",MARGIN_UM);MEMBER("media-left-margin");I("",MARGIN_UM);
  MEMBER("media-right-margin");I("",MARGIN_UM);MEMBER("media-top-margin");I("",MARGIN_UM);
  S(0x37,"","");
 }
}
static void attrs(Conn *c){
 c->out[c->pos++]=4;
 S(0x45,"printer-uri-supported",c->uri);S(0x45,"printer-more-info",c->web);
 S(0x45,"printer-uuid",uuid);K("uri-authentication-supported","none");K("uri-security-supported","none");
 S(0x42,"printer-name",NAME);S(0x41,"printer-info",NAME);S(0x41,"printer-make-and-model",NAME);
 S(0x41,"printer-location","ESP32-S3 LAN");K("ipp-versions-supported","1.1");K("","2.0");
 int ops[]={2,4,5,6,8,9,10,11};
 for(int i=0;i<8;i++)E(i?"":"operations-supported",ops[i]);
 S(0x47,"charset-configured","utf-8");S(0x47,"charset-supported","utf-8");
 S(0x48,"natural-language-configured","en");S(0x48,"generated-natural-language-supported","en");
 bool active=busy||status()==3;
 E("printer-state",active?4:ready()?3:5);
 K("printer-state-reasons",active||ready()?"none":"offline-report");
 B("printer-is-accepting-jobs",ready()||active);
 I("printer-up-time",now());I("printer-config-change-time",1);I("printer-state-change-time",done);
 I("queued-job-count",active);B("color-supported",0);B("multiple-document-jobs-supported",0);
 I("multiple-operation-time-out",120);K("multiple-operation-time-out-action","abort-job");
 S(0x49,"document-format-default","application/octet-stream");
 S(0x49,"document-format-supported","image/urf");S(0x49,"","image/pwg-raster");S(0x49,"","application/octet-stream");
 K("compression-supported","none");K("urf-supported","W8");K("",URF_RES);K("","DM1");K("","IS1");K("","OB9");
 K("pwg-raster-document-type-supported","sgray_8");K("","black_1");
 K("pwg-raster-document-sheet-back","normal");
 // IPP resolution values are big-endian (x, y, units=3 for dpi).
 static const U high[]={0,0,4,176,0,0,4,176,3};
 add(c,0x32,"pwg-raster-document-resolution-supported",high,9);
 add(c,0x32,"printer-resolution-supported",high,9);
 add(c,0x32,"printer-resolution-default",high,9);
 K("sides-supported","one-sided");K("sides-default","one-sided");
 K("print-color-mode-supported","monochrome");K("print-color-mode-default","monochrome");
 E("print-quality-supported",4);E("",5);E("print-quality-default",4);
 I("copies-default",1);add(c,0x33,"copies-supported","\0\0\0\1\0\0\0\1",8);
 E("finishings-default",3);E("finishings-supported",3);
 E("orientation-requested-supported",3);E("orientation-requested-default",3);
 K("media-supported",A4);K("media-ready",A4);K("media-default",A4);
 K("media-col-supported","media-size");K("","media-left-margin");K("","media-top-margin");K("","media-right-margin");K("","media-bottom-margin");
 I("media-left-margin-supported",MARGIN_UM);I("media-top-margin-supported",MARGIN_UM);
 I("media-right-margin-supported",MARGIN_UM);I("media-bottom-margin-supported",MARGIN_UM);
 sizecol(c,"media-size-supported",false);sizecol(c,"media-col-default",true);
 sizecol(c,"media-col-ready",true);sizecol(c,"media-col-database",true);
 K("job-creation-attributes-supported","job-name");K("","media");K("","media-col");K("","print-color-mode");
 K("","copies");K("","sides");K("","printer-resolution");K("","print-quality");
 K("job-sheets-default","none");K("job-sheets-supported","none");
 K("which-jobs-supported","not-completed");K("","completed");K("","all");
}
static void job(Conn *c){
 char uri[128];snprintf(uri,sizeof uri,"%s/%d",c->uri,(int)jid);
 c->out[c->pos++]=2;
 S(0x45,"job-uri",uri);I("job-id",jid);E("job-state",js);
 K("job-state-reasons",js==9?"job-completed-successfully":js==8?"aborted-by-system":js==7?"job-canceled-by-user":js==3?"job-data-insufficient":"job-printing");
 S(0x45,"job-printer-uri",c->uri);S(0x42,"job-name","LAN print");
 S(0x42,"job-originating-user-name","guest");I("time-at-creation",created);
 I("job-printer-up-time",now());if(js>=7)I("time-at-completed",done);
}
static int handle(Conn *c){
 int op=c->op;
 if(js==3&&now()-created>120){js=8;done=now();busy=false;}
 if(op==11){attrs(c);return 0;}
 if(op==10){if(busy)job(c);return 0;}
 if(op==8||op==9||op==6){
  if(!jid||c->id!=jid)return 0x406;
  if(op==9){job(c);return 0;}
  if(op==8){if(js>5)return 0x404;if(js==3)busy=false;js=7;done=now();return 0;}
  if(js!=3)return 0x404;
 }else if(op!=2&&op!=4&&op!=5)return 0x501;
 if(*c->fmt&&strcmp(c->fmt,"application/octet-stream")&&strcmp(c->fmt,"image/urf")&&strcmp(c->fmt,"image/pwg-raster"))return 0x40a;
 if(*c->compression&&strcmp(c->compression,"none"))return 0x40f;
 if(c->copies!=1||(*c->sides&&strcmp(c->sides,"one-sided"))||(*c->media&&strcasecmp(c->media,"A4")&&strcmp(c->media,A4)))return 0x40b;
 if(op==4){I("urf-resolution-preferred",1200);return 0;}
 if((busy&&op!=6)||!ready())return 0x507;
 if(op!=6){jid++;created=now();busy=true;}
 if(op==5){js=3;job(c);return 0;}
 js=5;
 atomic_flag_clear(&lock);
#ifdef ESP_PLATFORM
 int64_t start=esp_timer_get_time();
 c->wait_us=0;usb_stall_us=0;
 printer_job_usb_reset();
#endif
 int result=raster(c,body_some,emit);
#ifdef ESP_PLATFORM
 {
  int64_t w0=esp_timer_get_time();
  bool flushed=printer_wait_idle();
  usb_stall_us+=esp_timer_get_time()-w0;
  if(result>0&&!flushed)result=-2;
 }
 if(result>0){
  int64_t wall_us=esp_timer_get_time()-start;
  int64_t cpu_us=wall_us-c->wait_us-usb_stall_us;
  if(cpu_us<0)cpu_us=0;
  last_net=(int)(c->wait_us/1000);
  last_cpu=(int)(cpu_us/1000);
  last_usb=(int)(printer_job_usb_us()/1000);
 }
#endif
 while(atomic_flag_test_and_set(&lock)){
#ifdef ESP_PLATFORM
 vTaskDelay(1);
#endif
 }
 if(js!=7)js=result>0?9:8;
 done=now();busy=false;job(c);
 return js==7?0x508:result<0?(result==-1?0x411:0x504):0;
}
static void serve(Conn *c,bool again){
 char s[1024];
 if(!getline_http(c,s,sizeof s))return;
 const char *req_path=NULL;
 if(!strncmp(s,"POST /ipp/hd ",13))req_path="/ipp/hd";
 else if(!strncmp(s,"POST /ipp/print ",16))req_path="/ipp/print";
 else if(!strncmp(s,"POST / ",7))req_path="/ipp/print";
 else return;
 if(!strstr(s," HTTP/1.1"))again=false;
 bool expect=false,ipp=false;c->first=true;c->copies=1;
 for(int i=0;;i++){
  if(i>80||!getline_http(c,s,sizeof s))return;
  if(!*s)break;
  char *v=strchr(s,':');if(!v)return;*v++=0;while(*v==' '||*v=='\t')v++;
  if(!strcasecmp(s,"Connection")&&strcasecmp(v,"keep-alive"))again=false;
  if(!strcasecmp(s,"Content-Length")){
   unsigned long l=strtoul(v,NULL,10);if(l>MAX_REQUEST)return;c->len=l;
  }
  if(!strcasecmp(s,"Transfer-Encoding")&&!strcasecmp(v,"chunked"))c->chunk=true;
  if(!strcasecmp(s,"Expect")&&!strcasecmp(v,"100-continue"))expect=true;
  if(!strcasecmp(s,"Content-Type")&&!strncasecmp(v,"application/ipp",15))ipp=true;
 }
 if(!ipp||(c->chunk&&c->len))return;
 if(expect&&!sendall(c->fd,"HTTP/1.1 100 Continue\r\n\r\n",25))return;
 if(body(c,c->out,8)!=1)return;
 c->op=256*c->out[2]+c->out[3];c->pos=8;c->out[c->pos++]=1;
 S(0x47,"attributes-charset","utf-8");S(0x48,"attributes-natural-language","en");
 struct sockaddr_in sa={0};socklen_t len=sizeof sa;
 getsockname(c->fd,(struct sockaddr*)&sa,&len);
 char ip[32];inet_ntop(AF_INET,&sa.sin_addr,ip,sizeof ip);
 snprintf(c->uri,sizeof c->uri,"ipp://%s:%d%s",ip,PORT,req_path);
 snprintf(c->web,sizeof c->web,"http://%s/",ip);
 int rc=0x400;
 if(parse(c)){
  bool locked=false;
  for(int w=0;w<50;w++){
   if(!atomic_flag_test_and_set(&lock)){locked=true;break;}
#ifdef ESP_PLATFORM
   vTaskDelay(1);
#else
   usleep(1000);
#endif
  }
  if(!locked)rc=0x507;
  else {rc=handle(c);atomic_flag_clear(&lock);}
 }
 if(c->pos>=sizeof c->out)return;
 c->out[2]=rc>>8;c->out[3]=rc;c->out[c->pos++]=3;
 // Clients may issue Get-Job-Attributes on the same TCP connection.
 if(!rc&&again&&c->chunk&&!c->eof&&!c->len){
  U extra;if(body(c,&extra,1)!=0)again=false;
 }
 c->reuse=again&&!rc&&!c->len&&(!c->chunk||c->eof)&&c->at==c->end&&
          (c->op==2||c->op==5||c->op==6);
 int n=snprintf(s,sizeof s,"HTTP/1.1 200 OK\r\nContent-Type: application/ipp\r\nContent-Length: %d\r\nConnection: %s\r\n\r\n",c->pos,c->reuse?"keep-alive":"close");
 if(!sendall(c->fd,s,n)||!sendall(c->fd,c->out,c->pos)){c->reuse=false;return;}
 if(rc&&(c->len||(c->chunk&&!c->eof))){
  shutdown(c->fd,SHUT_WR);
  struct timeval tv={.tv_usec=200000};
  setsockopt(c->fd,SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof tv);
  for(int i=0;i<32&&recv(c->fd,c->in,sizeof c->in,0)>0;i++){}
 }
}
static void handle_ipp_socket(int sock){
 struct timeval tv={.tv_sec=45};
 setsockopt(sock,SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof tv);
 setsockopt(sock,SOL_SOCKET,SO_SNDTIMEO,&tv,sizeof tv);
#ifdef ESP_PLATFORM
 Conn *c=heap_caps_calloc(1,sizeof *c,MALLOC_CAP_SPIRAM);
#else
 Conn *c=calloc(1,sizeof *c);
#endif
 if(c){
  for(int requests=0;requests<4;requests++){
   memset(c,0,sizeof *c);c->fd=sock;
   serve(c,requests<3);
   if(!c->reuse)break;
   fd_set ready_set;FD_ZERO(&ready_set);FD_SET(sock,&ready_set);
   struct timeval wait={.tv_sec=2};
   if(select(sock+1,&ready_set,NULL,NULL,&wait)<=0)break;
  }
  free(c);
 }
 close(sock);
}
static int raw_read_chunk(int sock,U *buf,int cap,int min_bytes){
 int have=0;
 while(have<cap){
  if(have>=min_bytes&&have>0){
   fd_set rfds;FD_ZERO(&rfds);FD_SET(sock,&rfds);
   struct timeval tv={.tv_usec=200000};
   int sel=select(sock+1,&rfds,NULL,NULL,&tv);
   if(sel==0)break;
   if(sel<0)return -1;
  }
  int r=recv(sock,buf+have,cap-have,0);
  if(r==0)break;
  if(r<0)return have>0?have:-1;
  have+=r;
 }
 return have;
}
#ifdef ESP_PLATFORM
static bool emit_raw_chunk(U *p,size_t n){
 for(int i=0;i<6000;i++){
  if(submit_raw(p,n))return true;
  int s=status();
  if(s==4||s==0||s==5){free(p);return false;}
  vTaskDelay(pdMS_TO_TICKS(5));
 }
 free(p);
 return false;
}
#endif
// Lightweight TCP 9100 raw pass-through for legacy clients (e.g. Windows 7
// with the official HP LaserJet 1020 driver sending native ZjStream).
static void handle_raw_socket(int sock){
 struct timeval tv={.tv_sec=30};
 setsockopt(sock,SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof tv);
 setsockopt(sock,SOL_SOCKET,SO_SNDTIMEO,&tv,sizeof tv);
#ifdef ESP_PLATFORM
 U *buf=heap_caps_malloc(RAW_CHUNK,MALLOC_CAP_SPIRAM);
#else
 U *buf=malloc(RAW_CHUNK);
#endif
 if(!buf){close(sock);return;}
 // Read initial bytes before claiming the printer so 0-byte port probes
 // (e.g. Windows Standard TCP/IP Port setup) succeed without touching busy.
 int n=raw_read_chunk(sock,buf,RAW_CHUNK,4);
 if(n<=0||(buf[0]!=0x1b&&(n<4||memcmp(buf,"JZJZ",4)))){
  free(buf);close(sock);return;
 }
 bool acquired=false;
 for(int w=0;w<600;w++){
  if(!atomic_flag_test_and_set(&lock)){
   if(js==3&&now()-created>120){js=8;done=now();busy=false;}
   if(!busy&&ready()){busy=true;acquired=true;atomic_flag_clear(&lock);break;}
   bool offline=!ready();
   atomic_flag_clear(&lock);
   if(offline)break;
  }
#ifdef ESP_PLATFORM
  vTaskDelay(pdMS_TO_TICKS(50));
#else
  usleep(50000);
#endif
 }
 if(!acquired){free(buf);close(sock);return;}
#ifdef ESP_PLATFORM
 int64_t t_start=esp_timer_get_time();
 printer_job_usb_reset();
 bool ok=emit_raw_chunk(buf,n);
 buf=NULL;
 while(ok){
  buf=heap_caps_malloc(RAW_CHUNK,MALLOC_CAP_SPIRAM);
  if(!buf){ok=false;break;}
  n=raw_read_chunk(sock,buf,RAW_CHUNK,1);
  if(n<=0){free(buf);buf=NULL;if(n<0)ok=false;break;}
  ok=emit_raw_chunk(buf,n);
  buf=NULL;
 }
 if(ok&&printer_wait_idle()){
  printer_raw_done();
  int64_t total_ms=(esp_timer_get_time()-t_start)/1000;
  int64_t usb_ms=printer_job_usb_us()/1000;
  last_net=(int)(total_ms>usb_ms?total_ms-usb_ms:0);
  last_cpu=0;
  last_usb=(int)usb_ms;
 }
#else
 static int raw_seq;
 char file[64];snprintf(file,sizeof file,"tests/raw-%d.zjs",++raw_seq);
 FILE *f=fopen(file,"wb");
 bool ok=f&&fwrite(buf,1,n,f)==(size_t)n;
 while(ok){
  n=raw_read_chunk(sock,buf,RAW_CHUNK,1);
  if(n<=0){if(n<0)ok=false;break;}
  if(fwrite(buf,1,n,f)!=(size_t)n)ok=false;
 }
 if(f)fclose(f);
 free(buf);
#endif
 while(atomic_flag_test_and_set(&lock)){
#ifdef ESP_PLATFORM
  vTaskDelay(1);
#endif
 }
 done=now();busy=false;
 atomic_flag_clear(&lock);
 close(sock);
}
static int listen_tcp(int port){
 int fd=socket(AF_INET,SOCK_STREAM,0),one=1;
 struct sockaddr_in sa={.sin_family=AF_INET,.sin_port=htons(port)};
#ifndef ESP_PLATFORM
 sa.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
#endif
 if(fd<0)return -1;
 setsockopt(fd,SOL_SOCKET,SO_REUSEADDR,&one,sizeof one);
 if(bind(fd,(struct sockaddr*)&sa,sizeof sa)||listen(fd,8)){close(fd);return -1;}
 return fd;
}
#ifdef ESP_PLATFORM
static void worker(void *arg){
 int fd=(int)(intptr_t)arg;
 for(;;){
  xSemaphoreTake(accept_lock,portMAX_DELAY);
  int sock=accept(fd,NULL,NULL);
  xSemaphoreGive(accept_lock);
  if(sock<0){vTaskDelay(50);continue;}
  handle_ipp_socket(sock);
 }
}
static void raw_worker(void *arg){
 int fd=(int)(intptr_t)arg;
 for(;;){
  int sock=accept(fd,NULL,NULL);
  if(sock<0){vTaskDelay(50);continue;}
  handle_raw_socket(sock);
 }
}
bool start_ipp(void){
 U mac[6];esp_read_mac(mac,ESP_MAC_WIFI_STA);
 snprintf(uuid+33,sizeof(uuid)-33,"%02x%02x%02x%02x%02x%02x",mac[0],mac[1],mac[2],mac[3],mac[4],mac[5]);
 int fd=listen_tcp(PORT);if(fd<0){ESP_LOGE("IPP","listen failed");return false;}
 accept_lock=xSemaphoreCreateMutex();if(!accept_lock){close(fd);return false;}
 int workers=0;
 for(int i=0;i<4;i++)
  if(xTaskCreatePinnedToCore(worker,"ipp",8192,(void*)(intptr_t)fd,3,NULL,0)==pdPASS)workers++;
 if(!workers||mdns_init()!=ESP_OK)return false;
 int rfd=listen_tcp(RAW_PORT);
 if(rfd<0||xTaskCreatePinnedToCore(raw_worker,"raw9100",4096,(void*)(intptr_t)rfd,3,NULL,0)!=pdPASS){
  if(rfd>=0)close(rfd);
  ESP_LOGW("IPP","raw 9100 unavailable");
 }
 mdns_hostname_set("hp1020-hd");mdns_instance_name_set(NAME);
 return true;
}
void advertise(bool enabled){
 static const char *visible;
 const char *name=NAME;
 if(visible&&enabled&&!strcmp(visible,name))return;
 if(visible){
  if(mdns_service_remove("_ipp","_tcp")!=ESP_OK)return;
  visible=NULL;
 }
 if(!enabled)return;
 char product[64];snprintf(product,sizeof product,"(%s)",name);
 mdns_instance_name_set(name);
 // ESP-IDF mdns prepends TXT items into a linked list (reversing order);
 // pass in reverse so txtvers=1 is first on the wire per Bonjour Printing Spec.
 mdns_txt_item_t txt[]={
  {"note","ESP32-S3 LAN"},{"UUID",uuid+9},{"Duplex","F"},{"Color","F"},
  {"URF","W8," URF_RES ",DM1,IS1,OB9"},{"pdl","image/urf,image/pwg-raster"},
  {"product",product},{"ty",name},{"rp","ipp/hd"},{"qtotal","1"},{"txtvers","1"}
 };
 if(mdns_service_add(name,"_ipp","_tcp",PORT,txt,sizeof txt/sizeof *txt)!=ESP_OK)return;
 visible=name;
 ESP_ERROR_CHECK_WITHOUT_ABORT(mdns_service_subtype_add_for_host(name,"_ipp","_tcp",NULL,"_universal"));
 ESP_ERROR_CHECK_WITHOUT_ABORT(mdns_service_subtype_add_for_host(name,"_ipp","_tcp",NULL,"_print"));
}
#else
int main(void){
 signal(SIGPIPE,SIG_IGN);
 int fd=listen_tcp(PORT),rfd=listen_tcp(RAW_PORT);
 if(fd<0||rfd<0)return 1;
 int hi=(fd>rfd?fd:rfd)+1;
 for(;;){
  fd_set rfds;FD_ZERO(&rfds);FD_SET(fd,&rfds);FD_SET(rfd,&rfds);
  if(select(hi,&rfds,NULL,NULL,NULL)<=0)continue;
  if(FD_ISSET(fd,&rfds)){int s=accept(fd,NULL,NULL);if(s>=0)handle_ipp_socket(s);}
  if(FD_ISSET(rfd,&rfds)){int s=accept(rfd,NULL,NULL);if(s>=0)handle_raw_socket(s);}
 }
}
#endif
