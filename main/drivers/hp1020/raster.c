// GPL-2.0-or-later. Based on encode.js, hp1020-macos-driver and JBIG-KIT.
#include <stdint.h>
#include <stdatomic.h>
#include <string.h>
#include <stdlib.h>
#include <stdbool.h>
#include "jbig_ar.h"
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#define LARGE(n) heap_caps_malloc(n,MALLOC_CAP_SPIRAM)
#else
#define LARGE(n) malloc(n)
#endif
#define CAP (5600*1024)
#define A4_WIDTH 4960
#define A4_HEIGHT 7016
#define MAX_WIDTH (A4_WIDTH+4)
// Match OpenPrinting foo2zjs-wrapper A4 model 1 (-z1 -P -L0 -u192x96 -l192x96):
// clip the 4.064 mm physical unprintable border for native 1200x600 dpi output.
#define HD_CLIP_X 192
#define HD_CLIP_Y 192
#define HD_WIDTH 9536
#define HD_HEIGHT 6824
#define HD_STRIDE 1200
typedef uint8_t U;
extern void encode_zero_run(struct jbg_arenc_state*,unsigned);
static atomic_int last_dpi,last_bpp,last_zjs;
void raster_last_page(int *dpi,int *bpp,int *zjs){
 if(dpi)*dpi=last_dpi;
 if(bpp)*bpp=last_bpp;
 if(zjs)*zjs=last_zjs;
}
typedef struct {
 struct jbg_arenc_state s;
 U *buf, lines[2][HD_STRIDE],cache[4][HD_STRIDE],in[2*MAX_WIDTH],rgb[128*3],head[1796];
 U pending[HD_WIDTH];
 U deferred[HD_WIDTH];
 int pos,start,y,width,height,stride,bpp,in_dpi;
 bool old,has_deferred;
} Page;
static void output(int b,void *arg){
 Page *p=arg;
 if(p->pos<CAP)p->buf[p->pos++]=b;
}
static void line(Page *p){
 int y=p->y++;
#ifdef ESP_PLATFORM
 if(!(y%32))vTaskDelay(1);
#endif
 if(p->pos>=CAP)return;
 U *a=p->lines[y&1],*b=p->lines[!(y&1)];
 if(!(y%128)){p->start=p->pos;arith_encode_init(&p->s,y!=0);}
 bool same=!memcmp(a,b,p->stride);
 arith_encode(&p->s,405,same==p->old);p->old=same;
 if(!same){
  unsigned zeros=0;
  uint32_t l=0,u=b[0]<<8;
  for(int k=0;k<p->stride;k++){
   l|=a[k];if(k+1<p->stride)u|=b[k+1];
   // Only these bits can affect current pixels or contexts in the next 8 shifts.
   if(!(l&0xfff)&&!(u&0x7ffc0)){
    zeros+=8;l<<=8;u<<=8;continue;
   }
   if(zeros){encode_zero_run(&p->s,zeros);zeros=0;}
   for(int i=0;i<8;i++){
    l<<=1;u<<=1;arith_encode(&p->s,((u>>10)&1008)|((l>>9)&15),(l>>8)&1);
   }
  }
  if(zeros)encode_zero_run(&p->s,zeros);
 }
 if(p->y%128==0||p->y==p->height){
  arith_encode_flush(&p->s);
  if(p->pos>=CAP)return;
  while(p->pos>p->start&&!p->buf[p->pos-1])p->pos--;
  if(p->pos>p->start&&p->buf[p->pos-1]==255)output(0,p);
  output(255,p);output(2,p);
 }
}
static uint32_t get(const U *b){return (uint32_t)b[0]<<24|b[1]<<16|b[2]<<8|b[3];}
static U *word(U *b,uint32_t v){*b++=v>>24;*b++=v>>16;*b++=v>>8;*b++=v;return b;}
static U *record(U *b,int t,int size,int n,const int *a){
 b=word(word(word(word(b,16+12*n+size),t),n),(n*12<<16)|0x5a5a);
 while(n--){b=word(word(word(b,12),(a[0]<<16)|256),a[1]);a+=2;}
 return b;
}
#define UEL "\033%-12345X"
static int finish(Page *p){
 static const char intro[]=UEL "@PJL JOB\n@PJL SET JAMRECOVERY=OFF\n@PJL SET DENSITY=3\n@PJL SET ECONOMODE=OFF\n@PJL SET RET=MEDIUM\n@PJL INFO STATUS\n@PJL USTATUS DEVICE = ON\n@PJL USTATUS JOB = ON\n@PJL USTATUS PAGE = ON\n@PJL USTATUS TIMED = 30\n@PJL SET JOBATTR=\"JobAttr4=20000101000000\"\0" UEL "JZJZ";
 static const char end[]=UEL "@PJL EOJ\n" UEL;
 U *h=p->head,*b=p->buf;
 memcpy(h,intro,sizeof intro-1);h+=sizeof intro-1;
 int w=p->width,r=p->height,bpp=p->bpp?p->bpp:1;
 h=record(h,0,0,3,(int[]){1,0,2,1,0,0});
 h=record(h,2,0,13,(int[]){23,0,17,w/bpp,18,r,16,bpp,12,w,13,r,7,1,8,600,9,600,5,7,4,1,3,9,6,1});
 h=record(h,4,20,0,NULL);
 h=word(word(word(word(word(h,256),p->stride*8),r),128),0x035c);
 int off=h-p->head,n=p->pos,m=(n+65535)/65536,pad=16+((-n)&3);
 int last=off+n+16*m;
 if(last+pad+48+sizeof end>CAP)return 0;
 for(int i=m-1;i>=0;i--){
  int start=i*65536,len=i==m-1?n-start:65536;
  U *q=b+off+start+16*i;
  memmove(q+16,b+start,len);record(q,5,len+(i==m-1?pad:0),0,NULL);
 }
 memcpy(b,p->head,off);memset(b+last,0,pad);
 h=b+last+pad;
 h=record(record(record(h,6,0,0,NULL),3,0,0,NULL),1,0,0,NULL);
 memcpy(h,end,sizeof end-1);return h-b+sizeof end-1;
}
typedef int (*Reader)(void*,U*,int);
// Decode a single compressed row into gray samples. A literal RGB run has
// at most 128 pixels, so even 1200 dpi RGB never needs a second full row.
static bool read_row(Page *p,void *ctx,Reader read,int width,int bits,bool ink){
 int units=bits==1?(width+7)/8:width;
 for(int j=0;j<units;){
  U c;if(read(ctx,&c,1)!=1)return false;
  if(c==128){memset(p->in+j,ink?0:255,units-j);break;}
  int n=c>128?257-c:c+1,stored=c>128?n:1;
  if(n>units-j)return false;
  if(bits==24){
   if(read(ctx,p->rgb,stored*3)!=1)return false;
   for(int k=0;k<stored;k++){
    U *v=p->rgb+3*k;
    p->in[j+k]=(77*v[0]+150*v[1]+29*v[2])>>8;
   }
  }else if(read(ctx,p->in+j,stored)!=1)return false;
  if(c<128)memset(p->in+j,p->in[j],n);
  j+=n;
 }
 // Expand packed samples backwards so unread bytes survive in-place.
 if(bits==1)for(int x=width-1;x>=0;x--)
  p->in[x]=(p->in[x/8]&(128>>(x&7)))?255:0;
 if(ink)for(int x=0;x<width;x++)p->in[x]=255-p->in[x];
 return true;
}
static const U dither4[16]={0,8,2,10,12,4,14,6,3,11,1,9,15,7,13,5};
static void dither_row(U *row,const U *samples,int bytes,int stride,int scale,int phase){
 int t0=8+16*dither4[phase*4],t1=8+16*dither4[phase*4+1];
 int t2=8+16*dither4[phase*4+2],t3=8+16*dither4[phase*4+3];
 if(scale==1){
  // Each input sample (600 dpi or native 1200x600 dpi) controls one output dot.
  for(int i=0;i<bytes;i++){
   const U *v=samples+8*i;
   row[i]=((v[0]<t0)<<7)|((v[1]<t1)<<6)|((v[2]<t2)<<5)|((v[3]<t3)<<4)|
          ((v[4]<t0)<<3)|((v[5]<t1)<<2)|((v[6]<t2)<<1)|(v[7]<t3);
  }
 }else{
  for(int i=0;i<bytes;i++){
   const U *v=samples+4*i;
   row[i]=((v[0]<t0)<<7)|((v[0]<t1)<<6)|((v[1]<t2)<<5)|((v[1]<t3)<<4)|
          ((v[2]<t0)<<3)|((v[2]<t1)<<2)|((v[3]<t2)<<1)|(v[3]<t3);
  }
 }
 if(stride>bytes)memset(row+bytes,0,stride-bytes);
}
static void render(Page *p,const U *samples,int scale,int end){
 int bytes=p->width/8,stride=p->stride;
 if(end>p->height)end=p->height;
 if(p->y+1==end){
  dither_row(p->lines[p->y&1],samples,bytes,stride,scale,p->y&3);
  line(p);
  return;
 }
 // The 4x4 ordered dither repeats after four output rows.
 unsigned cached=0;
 while(p->y<end){
  int phase=p->y&3;
  U *out=p->lines[p->y&1],*row=p->cache[phase];
  if(!(cached&(1u<<phase))){
   dither_row(row,samples,bytes,stride,scale,phase);
   cached|=1u<<phase;
  }
  memcpy(out,row,stride);
  line(p);
 }
}
// Vertical 2-to-1 reduction for true 1200x1200 input (horizontal stays native
// 1200 dpi). Keep exact samples when paired rows match, sample a fixed top
// phase on sharp horizontal edges so stroke weight and narrow counters hold,
// and keep isolated 1-row odd hairlines or diagonals using 1-row lookahead.
static inline U reduce_vertical(int top,int bot,int below){
 if(top==bot)return top;
 if(top<48&&bot>=235)return top;
 if(top>=235&&bot<48)return below>=235?bot:top;
 return (top+bot+1)>>1;
}
static void flush_deferred(Page *p,const U *next){
 if(!p->has_deferred)return;
 p->has_deferred=false;
 if(p->y>=p->height)return;
 int phase=p->y&3,bytes=p->width/8;
 int t0=8+16*dither4[phase*4],t1=8+16*dither4[phase*4+1];
 int t2=8+16*dither4[phase*4+2],t3=8+16*dither4[phase*4+3];
 U *out=p->lines[p->y&1];
 const U *a=p->pending,*b=p->deferred;
 for(int i=0;i<bytes;i++){
  int base=8*i;
  out[i]=((reduce_vertical(a[base],b[base],next?next[base]:255)<t0)<<7)|
         ((reduce_vertical(a[base+1],b[base+1],next?next[base+1]:255)<t1)<<6)|
         ((reduce_vertical(a[base+2],b[base+2],next?next[base+2]:255)<t2)<<5)|
         ((reduce_vertical(a[base+3],b[base+3],next?next[base+3]:255)<t3)<<4)|
         ((reduce_vertical(a[base+4],b[base+4],next?next[base+4]:255)<t0)<<3)|
         ((reduce_vertical(a[base+5],b[base+5],next?next[base+5]:255)<t1)<<2)|
         ((reduce_vertical(a[base+6],b[base+6],next?next[base+6]:255)<t2)<<1)|
         (reduce_vertical(a[base+7],b[base+7],next?next[base+7]:255)<t3);
 }
 if(p->stride>bytes)memset(out+bytes,0,p->stride-bytes);
 line(p);
}
// Keep an unpaired input row across run boundaries and defer mismatched pairs
// by one source row so isolated odd-row hairlines survive without fattening edges.
static void reduce1200(Page *p,const U *row,int y,int end){
 if(y&1){
  if(!memcmp(p->pending,row,HD_WIDTH)){
   render(p,row,1,(y+1)/2);
  }else{
   memcpy(p->deferred,row,HD_WIDTH);
   p->has_deferred=true;
  }
  y++;
 }
 if(y<end){
  flush_deferred(p,row);
  if(y+2<=end)render(p,row,1,end/2);
  if(end&1)memcpy(p->pending,row,HD_WIDTH);
 }
}
static bool page(Page *p,void *ctx,Reader read,bool apple){
 U *h=p->head;
 unsigned w=get(h+(apple?12:372)),r=get(h+(apple?16:376)),dpi=get(h+(apple?20:276));
 unsigned bits=apple?h[0]:get(h+388),cs=apple?h[1]:get(h+400);
 bool ink=!apple&&cs==3;
 if(dpi!=300&&dpi!=600&&dpi!=1200)return false;
 unsigned factor=dpi/300;
 // Clients round A4 in different directions. Clip excess at the far edge
 // and pad shortages with white, without resampling any interior pixels.
 if(w<2479*factor||w>(MAX_WIDTH/2)*factor||r<3506*factor||r>3509*factor)return false;
 if(bits==24){if(cs!=1&&(apple||cs!=19))return false;}
 else if((bits!=8&&bits!=1)||(cs!=0&&!ink&&(apple||cs!=18)))return false;
 if(!apple&&(get(h+280)!=dpi||get(h+396)||get(h+392)!=(w*bits+7)/8||get(h+384)!=(bits==1?1:8)))return false;
 p->in_dpi=(int)dpi;
 if(dpi==1200){
  p->width=HD_WIDTH;p->height=HD_HEIGHT;p->stride=HD_STRIDE;p->bpp=2;
 }else{
  p->width=A4_WIDTH;p->height=A4_HEIGHT;p->stride=624;p->bpp=1;
 }
 const int bot1200=HD_CLIP_Y+2*HD_HEIGHT;
 for(int y=0;y<(int)r;){
  U rep;
  if(read(ctx,&rep,1)!=1||y+rep>=(int)r)return false;
  if(!read_row(p,ctx,read,w,bits,ink))return false;
  int end=y+rep+1;
  if(dpi==1200){
   const U *row=p->in+HD_CLIP_X;
   int lo=y<HD_CLIP_Y?HD_CLIP_Y:y,hi=end>bot1200?bot1200:end;
   if(lo<hi)reduce1200(p,row,lo-HD_CLIP_Y,hi-HD_CLIP_Y);
   if(end>bot1200&&p->has_deferred)flush_deferred(p,row);
  }else{
   unsigned width=A4_WIDTH/2*factor;
   if(w<width)memset(p->in+w,255,width-w);
   render(p,p->in,600/dpi,end*(600/dpi));
  }
  y=end;
 }
 if(dpi==1200)flush_deferred(p,NULL);
 while(p->y<p->height){memset(p->lines[p->y&1],0,p->stride);line(p);}
 return true;
}
// emit takes ownership, including on USB failure
int raster(void *ctx,Reader read,bool (*emit)(U*,size_t)){
 U sig[12];if(read(ctx,sig,4)!=1)return -1;
 bool apple=!memcmp(sig,"UNIR",4);unsigned count=0;
 if(apple){
  if(read(ctx,sig+4,8)!=1||memcmp(sig,"UNIRAST\0",8))return -1;
  count=get(sig+8);
 }else if(memcmp(sig,"RaS2",4))return -1;
 for(int i=0;;i++){
  Page *p=calloc(1,sizeof(Page));if(!p)return -2;
  int rc=read(ctx,p->head,apple?32:1796);
  if(rc!=1||i>=100||(count&&(unsigned)i>=count)){free(p);return !rc&&i&&(!count||count==(unsigned)i)?i:-1;}
  p->s.file=p;p->s.byte_out=output;
  U *b=p->buf=LARGE(CAP);if(!b){free(p);return -2;}
  int n=page(p,ctx,read,apple)?finish(p):0;
  if(n>0){last_dpi=p->in_dpi;last_bpp=p->bpp;last_zjs=n;}
  free(p);
  if(!n){free(b);return -1;}
  if(!emit(b,n))return -2;
 }
}
