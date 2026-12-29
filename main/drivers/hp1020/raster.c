// GPL-2.0-or-later. Based on encode.js, hp1020-macos-driver and JBIG-KIT.
#include <stdint.h>
#include <stdatomic.h>
#include <string.h>
#include <stdlib.h>
#include <stdbool.h>
#include "jbig_ar.h"
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#define LARGE(n) heap_caps_malloc(n,MALLOC_CAP_SPIRAM)
#define LARGE_ZERO(n) heap_caps_calloc(1,n,MALLOC_CAP_SPIRAM)
static inline void *alloc_fast(size_t n){
 void *p=heap_caps_calloc(1,n,MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT);
 return p?p:heap_caps_calloc(1,n,MALLOC_CAP_SPIRAM);
}
extern bool printer_wait_idle(void);
#else
#define LARGE(n) malloc(n)
#define LARGE_ZERO(n) calloc(1,n)
static inline void *alloc_fast(size_t n){return calloc(1,n);}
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
#define HD_WORDS (HD_WIDTH/32)
#define RBUF_CAP 4096
#define RING_SLOTS 128
#define RING_MASK (RING_SLOTS-1)
typedef uint8_t U;
static atomic_int last_dpi,last_bpp,last_zjs;
void raster_last_page(int *dpi,int *bpp,int *zjs){
 if(dpi)*dpi=last_dpi;
 if(bpp)*bpp=last_bpp;
 if(zjs)*zjs=last_zjs;
}
// Core JBIG encoder state; kept compact (~8.4 KiB) so it fits in internal SRAM
// while remaining directly usable by host unit tests (tests/large.c, golden.c).
typedef struct {
 struct jbg_arenc_state s;
 U *buf;
 _Alignas(4) U lines[2][HD_STRIDE];
 U head[1796];
 int pos,start,y,width,height,stride,bpp,in_dpi;
 bool old,nonblank_prev;
 uint8_t dirty_mask;
#ifdef ESP_PLATFORM
 int64_t last_yield_us;
#endif
} Page;
static void output(int b,void *arg){
 Page *p=arg;
 if(p->pos<CAP)p->buf[p->pos++]=b;
}
static void line_core(Page *p,bool is_blank){
 int y=p->y++;
#ifdef ESP_PLATFORM
 if(!(y&63)){
  int64_t now=esp_timer_get_time();
  if(now-p->last_yield_us>=50000){vTaskDelay(1);p->last_yield_us=esp_timer_get_time();}
 }
#endif
 if(p->pos>=CAP)return;
 int cur=y&1,prv=cur^1;
 U *a=p->lines[cur],*b=p->lines[prv];
 if(!(y%128)){p->start=p->pos;arith_encode_init(&p->s,y!=0);}
 bool same;
 if(is_blank){
  same=!p->nonblank_prev;
  if(!same){
   if(p->dirty_mask&(1u<<cur)){memset(a,0,p->stride);p->dirty_mask&=(uint8_t)~(1u<<cur);}
   jbig_encode_line(&p->s,a,b,p->stride,0==p->old,1,p->buf,&p->pos,CAP);
  }else{
   jbig_encode_line(&p->s,a,b,p->stride,1==p->old,0,p->buf,&p->pos,CAP);
  }
  p->old=same;
  p->nonblank_prev=false;
 }else{
  bool prev_nonblank=p->nonblank_prev;
  if(!prev_nonblank&&(p->dirty_mask&(1u<<prv))){
   memset(b,0,p->stride);p->dirty_mask&=(uint8_t)~(1u<<prv);
  }
  p->dirty_mask|=(uint8_t)(1u<<cur);
  same=!memcmp(a,b,p->stride);
  jbig_encode_line(&p->s,a,b,p->stride,same==p->old,!same,p->buf,&p->pos,CAP);
  p->old=same;
  p->nonblank_prev=prev_nonblank||!same;
 }
 if(p->y%128==0||p->y==p->height){
  arith_encode_flush(&p->s);
  if(p->pos>=CAP)return;
  while(p->pos>p->start&&!p->buf[p->pos-1])p->pos--;
  if(p->pos>p->start&&p->buf[p->pos-1]==255)output(0,p);
  output(255,p);output(2,p);
 }
}
static __attribute__((unused)) void line(Page *p){line_core(p,false);}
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
typedef struct {
 void *ctx;
 Reader read;
 U buf[RBUF_CAP];
 int at,end;
} BufRead;
static int br_fill(BufRead *br){
 br->at=0;
 int n=br->read(br->ctx,br->buf,RBUF_CAP);
 br->end=n>0?n:0;
 return n;
}
static inline int br_get(BufRead *br){
 if(br->at<br->end)return br->buf[br->at++];
 return br_fill(br)>0?br->buf[br->at++]:-1;
}
// Returns 1 on exact n bytes, 0 on clean EOF at byte 0, -1 on error/short EOF.
static int br_read(BufRead *br,U *dst,int n){
 int left=n;
 while(left>0){
  int avail=br->end-br->at;
  if(!avail){
   int r=br_fill(br);
   if(r<=0)return (r==0&&left==n)?0:-1;
   avail=r;
  }
  int k=avail<left?avail:left;
  memcpy(dst,br->buf+br->at,k);
  br->at+=k;dst+=k;left-=k;
 }
 return 1;
}
static bool br_skip(BufRead *br,int n){
 while(n>0){
  int avail=br->end-br->at;
  if(!avail){
   int r=br_fill(br);
   if(r<=0)return false;
   avail=r;
  }
  int k=avail<n?avail:n;
  br->at+=k;n-=k;
 }
 return true;
}
// 1200 dpi bitplanar row slot (~2.4 KiB in internal SRAM):
// bit 31-(x&31) of blk[x>>5] = 1 iff pixel x is pure black (0),
// bit 31-(x&31) of gry[x>>5] = 1 iff pixel x is gray (1..254, exact 8-bit value
// stored in ColdBuf.gpx[slot][x]). Disjoint invariant: (blk[w] & gry[w]) == 0;
// both 0 => pure white (255). Words outside [w_lo, w_hi) are always 0.
typedef struct {
 uint32_t blk[HD_WORDS];
 uint32_t gry[HD_WORDS];
 int w_lo,w_hi;
 bool blank,has_gray;
} HdSlot;
// 8-bit row slot in PSRAM for 300/600 dpi and 1200 dpi 1-bit/24-bit staging.
typedef struct {
 _Alignas(4) U px[2*MAX_WIDTH];
 int lo,hi;
 bool blank;
} RowSlot;
typedef struct {
 U gpx[3][HD_WIDTH];
 RowSlot lo_row;
 _Alignas(4) U cache[4][HD_STRIDE];
} ColdBuf;
#ifdef ESP_PLATFORM
enum { ROW_DATA=0, ROW_BLANK=1 };
typedef struct { uint16_t count; uint8_t kind; } RingSlot;
typedef struct {
 Page *page;
 U (*data)[HD_STRIDE];
 RingSlot slots[RING_SLOTS];
 atomic_uint head,tail;
 atomic_bool eof,abort,quit,prod_wait,cons_wait;
 TaskHandle_t prod_task,cons_task;
 SemaphoreHandle_t start_sem,done_sem,exit_sem;
} PipeRing;
static void jbig_task(void *arg){
 PipeRing *r=arg;
 for(;;){
  xSemaphoreTake(r->start_sem,portMAX_DELAY);
  if(atomic_load_explicit(&r->quit,memory_order_acquire))break;
  Page *p=r->page;
  p->last_yield_us=esp_timer_get_time();
  for(;;){
   unsigned t=atomic_load_explicit(&r->tail,memory_order_relaxed);
   unsigned h=atomic_load_explicit(&r->head,memory_order_acquire);
   if(t==h){
    if(atomic_load_explicit(&r->abort,memory_order_acquire))break;
    if(atomic_load_explicit(&r->eof,memory_order_acquire)){
     h=atomic_load_explicit(&r->head,memory_order_acquire);
     if(t==h)break;
    }else{
     atomic_store_explicit(&r->cons_wait,true,memory_order_seq_cst);
     h=atomic_load_explicit(&r->head,memory_order_seq_cst);
     if(t==h&&!atomic_load_explicit(&r->eof,memory_order_seq_cst)&&
        !atomic_load_explicit(&r->abort,memory_order_seq_cst)){
      ulTaskNotifyTake(pdTRUE,pdMS_TO_TICKS(5));
     }
     atomic_store_explicit(&r->cons_wait,false,memory_order_relaxed);
     continue;
    }
   }
   if(atomic_load_explicit(&r->abort,memory_order_relaxed))break;
   RingSlot sl=r->slots[t&RING_MASK];
   if(sl.kind==ROW_BLANK){
    for(unsigned i=0;i<sl.count;i++)line_core(p,true);
   }else{
    memcpy(p->lines[p->y&1],r->data[t&RING_MASK],p->stride);
    line_core(p,false);
   }
   atomic_store_explicit(&r->tail,t+1,memory_order_seq_cst);
   if(atomic_load_explicit(&r->prod_wait,memory_order_seq_cst))
    xTaskNotifyGive(r->prod_task);
  }
  xSemaphoreGive(r->done_sem);
 }
 xSemaphoreGive(r->exit_sem);
 vTaskDelete(NULL);
}
static inline void ring_push(PipeRing *r,uint8_t kind,uint16_t count,const U *row,int stride){
 unsigned h=atomic_load_explicit(&r->head,memory_order_relaxed);
 for(;;){
  unsigned t=atomic_load_explicit(&r->tail,memory_order_acquire);
  if(h-t<RING_SLOTS)break;
  atomic_store_explicit(&r->prod_wait,true,memory_order_seq_cst);
  t=atomic_load_explicit(&r->tail,memory_order_seq_cst);
  if(h-t>=RING_SLOTS)ulTaskNotifyTake(pdTRUE,pdMS_TO_TICKS(5));
  atomic_store_explicit(&r->prod_wait,false,memory_order_relaxed);
 }
 unsigned idx=h&RING_MASK;
 r->slots[idx]=(RingSlot){.count=count,.kind=kind};
 if(kind==ROW_DATA)memcpy(r->data[idx],row,stride);
 atomic_store_explicit(&r->head,h+1,memory_order_seq_cst);
 if(atomic_load_explicit(&r->cons_wait,memory_order_seq_cst))
  xTaskNotifyGive(r->cons_task);
}
#endif
// Core 0 working state (~12.6 KiB) fits in internal SRAM so 1200 dpi decoding
// and 32-pixel parallel vertical reduction avoid PSRAM for >99% of pixels.
typedef struct {
 BufRead br;
 HdSlot hd[3];
 U rgb[128*3];
 _Alignas(4) U tmp[HD_STRIDE];
 ColdBuf *cold;
 int out_y,pend_idx,def_idx;
 bool has_deferred;
#ifdef ESP_PLATFORM
 PipeRing *ring;
 int64_t last_yield_us;
#endif
} Decode;
static inline void emit_blank(Page *p,Decode *d,int count){
 if(count<=0)return;
 if(d->out_y+count>p->height)count=p->height-d->out_y;
 if(count<=0)return;
 d->out_y+=count;
#ifdef ESP_PLATFORM
 if(d->ring){
  ring_push(d->ring,ROW_BLANK,(uint16_t)count,NULL,0);
  return;
 }
#endif
 for(int i=0;i<count;i++)line_core(p,true);
}
static inline void emit_data(Page *p,Decode *d,const U *row){
 if(d->out_y>=p->height)return;
 d->out_y++;
#ifdef ESP_PLATFORM
 if(d->ring){
  ring_push(d->ring,ROW_DATA,1,row,p->stride);
  return;
 }
#endif
 memcpy(p->lines[p->y&1],row,p->stride);
 line_core(p,false);
}
static inline void fill_px(U *dst,U v,int n){
 if(n<=32){
  for(int i=0;i<n;i++)dst[i]=v;
 }else{
  memset(dst,v,(size_t)n);
 }
}
static inline void put_be32(U *dst,uint32_t v){
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
 memcpy(dst,&v,4);
#else
 uint32_t be=__builtin_bswap32(v);
 memcpy(dst,&be,4);
#endif
}
static inline void hd_clear_slot(HdSlot *s){
 if(!s->blank&&s->w_hi>s->w_lo){
  size_t n=(size_t)(s->w_hi-s->w_lo)*sizeof(uint32_t);
  memset(s->blk+s->w_lo,0,n);
  if(s->has_gray)memset(s->gry+s->w_lo,0,n);
 }
 s->blank=true;s->has_gray=false;s->w_lo=0;s->w_hi=0;
}
static inline void hd_set_bits(uint32_t *bits,int x0,int x1){
 int w0=x0>>5,w1=(x1-1)>>5;
 uint32_t m0=0xffffffffu>>(x0&31);
 uint32_t m1=0xffffffffu<<(31-((x1-1)&31));
 if(w0==w1){
  bits[w0]|=m0&m1;
 }else{
  bits[w0]|=m0;
  for(int w=w0+1;w<w1;w++)bits[w]=0xffffffffu;
  bits[w1]|=m1;
 }
}
// Hot path for 1200 dpi 8-bit URF/PWG (both iPhone and macOS AirPrint):
// clips directly to [HD_CLIP_X, HD_CLIP_X+HD_WIDTH), writes pure black/white
// exclusively into internal-SRAM bitmaps, and only touches PSRAM gpx[] for
// true gray pixels (1..254).
static int read_row_1200_gray8(Decode *d,int slot_idx,int width,bool ink){
 BufRead *br=&d->br;
 HdSlot *slot=&d->hd[slot_idx];
 hd_clear_slot(slot);
 uint32_t *blk=slot->blk,*gry=slot->gry;
 U *gpx=d->cold->gpx[slot_idx];
 U white=ink?0:255,black=ink?255:0;
 int w_lo=HD_WORDS,w_hi=0;
 bool has_gray=false;
 int at=br->at,end=br->end;
 const U *buf=br->buf;
 for(int j=0;j<width;){
  if(at>=end){
   br->at=at;
   if(br_fill(br)<=0)return -1;
   at=br->at;end=br->end;
  }
  U c=buf[at++];
  if(c==128)break;
  int n=c>128?257-c:c+1;
  if(n>width-j){br->at=at;return -1;}
  if(c<128){
   if(at>=end){
    br->at=at;
    if(br_fill(br)<=0)return -1;
    at=br->at;end=br->end;
   }
   U v=buf[at++];
   if(v!=white){
    int x0=j-HD_CLIP_X,x1=x0+n;
    if(x1>0&&x0<HD_WIDTH){
     if(x0<0)x0=0;
     if(x1>HD_WIDTH)x1=HD_WIDTH;
     int w0=x0>>5,w1=(x1-1)>>5;
     if(w_lo==HD_WORDS)w_lo=w0;
     w_hi=w1+1;
     if(v==black){
      hd_set_bits(blk,x0,x1);
     }else{
      has_gray=true;
      hd_set_bits(gry,x0,x1);
      fill_px(gpx+x0,ink?(U)(255-v):v,x1-x0);
     }
    }
   }
  }else{
   int x0=j-HD_CLIP_X,x1=x0+n;
   int avail=end-at;
   if(x1<=0||x0>=HD_WIDTH){
    if(n<=avail){at+=n;}
    else{
     br->at=at;
     if(!br_skip(br,n))return -1;
     at=br->at;end=br->end;
    }
   }else{
    int skip_l=x0<0?-x0:0;
    int ax0=x0<0?0:x0;
    int keep=(x1>HD_WIDTH?HD_WIDTH:x1)-ax0;
    int skip_r=n-skip_l-keep;
    U lit[128];
    const U *src;
    if(n<=avail){
     src=buf+at+skip_l;
     at+=n;
    }else{
     br->at=at;
     if(skip_l&&!br_skip(br,skip_l))return -1;
     if(br_read(br,lit,keep)!=1)return -1;
     if(skip_r&&!br_skip(br,skip_r))return -1;
     at=br->at;end=br->end;
     src=lit;
    }
    for(int k=0;k<keep;k++){
     U v=src[k];
     if(v==white)continue;
     int x=ax0+k,w=x>>5;
     if(w_lo==HD_WORDS)w_lo=w;
     w_hi=w+1;
     uint32_t mask=0x80000000u>>(x&31);
     if(v==black){
      blk[w]|=mask;
     }else{
      has_gray=true;
      gry[w]|=mask;
      gpx[x]=ink?(U)(255-v):v;
     }
    }
   }
  }
  j+=n;
 }
 br->at=at;
 if(w_lo==HD_WORDS){slot->blank=true;slot->has_gray=false;slot->w_lo=0;slot->w_hi=0;return 0;}
 slot->blank=false;slot->has_gray=has_gray;slot->w_lo=w_lo;slot->w_hi=w_hi;
 return 1;
}
// Generic row decoder for 300/600 dpi and 1200 dpi 1-bit/24-bit inputs.
static int read_row_generic(Decode *d,RowSlot *slot,int width,int bits,bool ink,int dpi,int pad_w){
 U *dst=slot->px;
 int units=bits==1?(width+7)/8:width;
 if(bits==8){
  U white=ink?0:255;
  int lo=pad_w,hi=0,filled=0;
  for(int j=0;j<units;){
   int ci=br_get(&d->br);if(ci<0)return -1;
   U c=(U)ci;
   if(c==128)break;
   int n=c>128?257-c:c+1;
   if(n>units-j)return -1;
   if(c<128){
    int vi=br_get(&d->br);if(vi<0)return -1;
    U v=(U)vi;
    if(v!=white&&j<pad_w){
     int x1=j+n;if(x1>pad_w)x1=pad_w;
     if(lo==pad_w){lo=j&~7;filled=lo;}
     if(j>filled)fill_px(dst+filled,255,j-filled);
     fill_px(dst+j,ink?(U)(255-v):v,x1-j);
     filled=x1;hi=x1;
    }
   }else{
    int keep=j<pad_w?(j+n>pad_w?pad_w-j:n):0;
    int skip_r=n-keep;
    if(keep){
     if(lo==pad_w){lo=j&~7;filled=lo;}
     if(j>filled)fill_px(dst+filled,255,j-filled);
     if(br_read(&d->br,dst+j,keep)!=1)return -1;
     if(ink)for(int k=0;k<keep;k++)dst[j+k]=(U)(255-dst[j+k]);
     filled=j+keep;hi=filled;
    }
    if(skip_r&&!br_skip(&d->br,skip_r))return -1;
   }
   j+=n;
  }
  if(lo==pad_w){slot->blank=true;slot->lo=0;slot->hi=0;return 0;}
  int hi8=(hi+7)&~7;
  if(hi8>pad_w)hi8=pad_w;
  while(hi<hi8)dst[hi++]=255;
  slot->blank=false;slot->lo=lo;slot->hi=hi8;
  return 1;
 }
 for(int j=0;j<units;){
  int ci=br_get(&d->br);if(ci<0)return -1;
  U c=(U)ci;
  if(c==128){
   if(j==0){slot->blank=true;slot->lo=0;slot->hi=0;return 0;}
   memset(dst+j,ink?0:255,units-j);
   break;
  }
  int n=c>128?257-c:c+1,stored=c>128?n:1;
  if(n>units-j)return -1;
  if(bits==24){
   if(br_read(&d->br,d->rgb,stored*3)!=1)return -1;
   for(int k=0;k<stored;k++){
    U *v=d->rgb+3*k;
    dst[j+k]=(U)((77*v[0]+150*v[1]+29*v[2])>>8);
   }
  }else if(br_read(&d->br,dst+j,stored)!=1)return -1;
  if(c<128)memset(dst+j,dst[j],n);
  j+=n;
 }
 // Expand packed samples backwards so unread bytes survive in-place.
 if(bits==1)for(int x=width-1;x>=0;x--)
  dst[x]=(dst[x/8]&(128>>(x&7)))?255:0;
 if(ink)for(int x=0;x<width;x++)dst[x]=(U)(255-dst[x]);
 if(dpi==1200){
  memmove(dst,dst+HD_CLIP_X,HD_WIDTH);
  slot->blank=false;slot->lo=0;slot->hi=HD_WIDTH;
 }else{
  if(width<pad_w)memset(dst+width,255,pad_w-width);
  slot->blank=false;slot->lo=0;slot->hi=pad_w;
 }
 return 1;
}
// Pack 1200 dpi 1-bit or 24-bit rows into the bitplanar HdSlot representation.
static int read_row_1200_other(Decode *d,int slot_idx,int width,int bits,bool ink){
 HdSlot *slot=&d->hd[slot_idx];
 hd_clear_slot(slot);
 RowSlot *tmp=&d->cold->lo_row;
 int kind=read_row_generic(d,tmp,width,bits,ink,1200,HD_WIDTH);
 if(kind<=0)return kind;
 uint32_t *blk=slot->blk,*gry=slot->gry;
 U *gpx=d->cold->gpx[slot_idx];
 const U *src=(const U*)__builtin_assume_aligned(tmp->px,4);
 int w_lo=HD_WORDS,w_hi=0;
 bool has_gray=false;
 for(int w=0;w<HD_WORDS;w++){
  const U *p=src+(w<<5);
  uint32_t bw=0,gw=0;
  for(int b=0;b<32;b++){
   U v=p[b];
   if(v==255)continue;
   uint32_t mask=0x80000000u>>b;
   if(v==0)bw|=mask;
   else{gw|=mask;gpx[(w<<5)+b]=v;}
  }
  if(bw|gw){
   blk[w]=bw;
   if(gw){gry[w]=gw;has_gray=true;}
   if(w_lo==HD_WORDS)w_lo=w;
   w_hi=w+1;
  }
 }
 if(w_lo==HD_WORDS){slot->blank=true;slot->has_gray=false;slot->w_lo=0;slot->w_hi=0;return 0;}
 slot->blank=false;slot->has_gray=has_gray;slot->w_lo=w_lo;slot->w_hi=w_hi;
 return 1;
}
static bool skip_row(Decode *d,int width,int bits){
 int units=bits==1?(width+7)/8:width;
 int bpu=bits==24?3:1;
 for(int j=0;j<units;){
  int ci=br_get(&d->br);if(ci<0)return false;
  U c=(U)ci;
  if(c==128)return true;
  int n=c>128?257-c:c+1,stored=c>128?n:1;
  if(n>units-j)return false;
  if(!br_skip(&d->br,stored*bpu))return false;
  j+=n;
 }
 return true;
}
static const U dither4[16]={0,8,2,10,12,4,14,6,3,11,1,9,15,7,13,5};
// Returns true if any output dot is black; only scans the active [lo, hi) span.
static bool dither_slot(U *row,const RowSlot *slot,int bytes,int stride,int scale,int phase){
 int t0=8+16*dither4[phase*4],t1=8+16*dither4[phase*4+1];
 int t2=8+16*dither4[phase*4+2],t3=8+16*dither4[phase*4+3];
 const U *samples=(const U*)__builtin_assume_aligned(slot->px,4);
 U any=0;
 if(scale==1){
  int b_lo=slot->lo>>3,b_hi=slot->hi>>3;
  if(b_hi>bytes)b_hi=bytes;
  if(b_lo>0)memset(row,0,(size_t)b_lo);
  for(int i=b_lo;i<b_hi;i++){
   const U *v=samples+8*i;
   uint32_t w0,w1;
   memcpy(&w0,v,4);memcpy(&w1,v+4,4);
   if((w0&w1)==0xffffffffu){row[i]=0;continue;}
   if((w0|w1)==0u){row[i]=0xff;any=0xff;continue;}
   U b=(U)(((v[0]<t0)<<7)|((v[1]<t1)<<6)|((v[2]<t2)<<5)|((v[3]<t3)<<4)|
           ((v[4]<t0)<<3)|((v[5]<t1)<<2)|((v[6]<t2)<<1)|(v[7]<t3));
   row[i]=b;any|=b;
  }
  if(stride>b_hi)memset(row+b_hi,0,(size_t)(stride-b_hi));
 }else{
  int b_lo=slot->lo>>2,b_hi=slot->hi>>2;
  if(b_hi>bytes)b_hi=bytes;
  if(b_lo>0)memset(row,0,(size_t)b_lo);
  for(int i=b_lo;i<b_hi;i++){
   const U *v=samples+4*i;
   uint32_t w0;
   memcpy(&w0,v,4);
   if(w0==0xffffffffu){row[i]=0;continue;}
   if(w0==0u){row[i]=0xff;any=0xff;continue;}
   U b=(U)(((v[0]<t0)<<7)|((v[0]<t1)<<6)|((v[1]<t2)<<5)|((v[1]<t3)<<4)|
           ((v[2]<t0)<<3)|((v[2]<t1)<<2)|((v[3]<t2)<<1)|(v[3]<t3));
   row[i]=b;any|=b;
  }
  if(stride>b_hi)memset(row+b_hi,0,(size_t)(stride-b_hi));
 }
 return any!=0;
}
static void render_slot(Page *p,Decode *d,const RowSlot *slot,int scale,int end){
 int bytes=p->width/8,stride=p->stride;
 if(end>p->height)end=p->height;
 if(d->out_y>=end)return;
 if(slot->blank){emit_blank(p,d,end-d->out_y);return;}
 if(d->out_y+1==end){
  if(dither_slot(d->tmp,slot,bytes,stride,scale,d->out_y&3))emit_data(p,d,d->tmp);
  else emit_blank(p,d,1);
  return;
 }
 // The 4x4 ordered dither repeats after four output rows.
 unsigned cached=0,nonzero=0;
 while(d->out_y<end){
  int phase=d->out_y&3;
  U *row=d->cold->cache[phase];
  if(!(cached&(1u<<phase))){
   if(dither_slot(row,slot,bytes,stride,scale,phase))nonzero|=(1u<<phase);
   cached|=(1u<<phase);
  }
  if(nonzero&(1u<<phase))emit_data(p,d,row);
  else emit_blank(p,d,1);
 }
}
static bool dither_hd_slot(U *row,const Decode *d,int slot_idx,int phase){
 const HdSlot *slot=&d->hd[slot_idx];
 if(slot->blank){memset(row,0,HD_STRIDE);return false;}
 const uint32_t *sb=slot->blk;
 int w_lo=slot->w_lo,w_hi=slot->w_hi;
 if(w_lo>0)memset(row,0,(size_t)(w_lo*4));
 uint32_t any=0;
 if(!slot->has_gray){
  for(int w=w_lo;w<w_hi;w++){
   uint32_t out_w=sb[w];
   any|=out_w;
   put_be32(row+w*4,out_w);
  }
 }else{
  const uint32_t *sg=slot->gry;
  const U *gpx=d->cold->gpx[slot_idx];
  int t[4]={
   8+16*dither4[phase*4],8+16*dither4[phase*4+1],
   8+16*dither4[phase*4+2],8+16*dither4[phase*4+3]
  };
  for(int w=w_lo;w<w_hi;w++){
   uint32_t out_w=sb[w];
   uint32_t g=sg[w];
   if(__builtin_expect(g!=0,0)){
    int base=w<<5;
    while(g){
     int bit=__builtin_clz(g);
     uint32_t mask=0x80000000u>>bit;
     g^=mask;
     if(gpx[base+bit]<t[bit&3])out_w|=mask;
    }
   }
   any|=out_w;
   put_be32(row+w*4,out_w);
  }
 }
 if(HD_STRIDE>w_hi*4)memset(row+w_hi*4,0,(size_t)(HD_STRIDE-w_hi*4));
 return any!=0;
}
static void render_hd_slot(Page *p,Decode *d,int slot_idx,int end){
 const HdSlot *slot=&d->hd[slot_idx];
 if(end>p->height)end=p->height;
 if(d->out_y>=end)return;
 if(slot->blank){emit_blank(p,d,end-d->out_y);return;}
 if(d->out_y+1==end||!slot->has_gray){
  if(dither_hd_slot(d->tmp,d,slot_idx,d->out_y&3)){
   while(d->out_y<end)emit_data(p,d,d->tmp);
  }else{
   emit_blank(p,d,end-d->out_y);
  }
  return;
 }
 unsigned cached=0,nonzero=0;
 while(d->out_y<end){
  int phase=d->out_y&3;
  U *row=d->cold->cache[phase];
  if(!(cached&(1u<<phase))){
   if(dither_hd_slot(row,d,slot_idx,phase))nonzero|=(1u<<phase);
   cached|=(1u<<phase);
  }
  if(nonzero&(1u<<phase))emit_data(p,d,row);
  else emit_blank(p,d,1);
 }
}
// Vertical 2-to-1 reduction for true 1200x1200 input (horizontal stays native
// 1200 dpi). Keep exact samples when paired rows match, sample a fixed top
// phase on sharp horizontal edges so stroke weight and narrow counters hold,
// and keep isolated 1-row odd hairlines or diagonals using 1-row lookahead.
static inline U reduce_vertical(int top,int bot,int below){
 if(top==bot)return (U)top;
 if(top<48&&bot>=235)return (U)top;
 if(top>=235&&bot<48)return (U)(below>=235?bot:top);
 return (U)((top+bot+1)>>1);
}
// 32-pixel-parallel bitplanar vertical reduction + dithering in internal SRAM:
// for pure black/white pixels (a, b, n in {0, 1}), reduce_vertical simplifies
// identically to out = a | (b & ~n) with zero branches and zero PSRAM access;
// exact scalar reduce_vertical + dither4 runs only on the sparse gray bits.
static void flush_deferred_hd(Page *p,Decode *d,int next_idx){
 if(!d->has_deferred)return;
 int a_idx=d->pend_idx,b_idx=d->def_idx;
 d->has_deferred=false;d->pend_idx=-1;d->def_idx=-1;
 if(d->out_y>=p->height)return;
 const HdSlot *a=&d->hd[a_idx],*b=&d->hd[b_idx];
 int w_lo=HD_WORDS,w_hi=0;
 if(!a->blank){w_lo=a->w_lo;w_hi=a->w_hi;}
 if(!b->blank){
  if(b->w_lo<w_lo)w_lo=b->w_lo;
  if(b->w_hi>w_hi)w_hi=b->w_hi;
 }
 if(w_lo>=w_hi){emit_blank(p,d,1);return;}
 const HdSlot *n=(next_idx>=0&&!d->hd[next_idx].blank)?&d->hd[next_idx]:NULL;
 const uint32_t *ab=a->blk,*bb=b->blk,*nb=n?n->blk:NULL;
 U *out=d->tmp;
 if(w_lo>0)memset(out,0,(size_t)(w_lo*4));
 uint32_t any=0;
 if(!a->has_gray&&!b->has_gray&&(!n||!n->has_gray)){
  if(nb){
   for(int w=w_lo;w<w_hi;w++){
    uint32_t out_w=ab[w]|(bb[w]&~nb[w]);
    any|=out_w;
    put_be32(out+w*4,out_w);
   }
  }else{
   for(int w=w_lo;w<w_hi;w++){
    uint32_t out_w=ab[w]|bb[w];
    any|=out_w;
    put_be32(out+w*4,out_w);
   }
  }
 }else{
  const uint32_t *ag=a->has_gray?a->gry:NULL;
  const uint32_t *bg=b->has_gray?b->gry:NULL;
  const uint32_t *ng=(n&&n->has_gray)?n->gry:NULL;
  const U *apx=d->cold->gpx[a_idx],*bpx=d->cold->gpx[b_idx];
  const U *npx=n?d->cold->gpx[next_idx]:NULL;
  int phase=d->out_y&3;
  int t[4]={
   8+16*dither4[phase*4],8+16*dither4[phase*4+1],
   8+16*dither4[phase*4+2],8+16*dither4[phase*4+3]
  };
  for(int w=w_lo;w<w_hi;w++){
   uint32_t aw=ab[w],bw=bb[w],nw=nb?nb[w]:0;
   uint32_t out_w=aw|(bw&~nw);
   uint32_t ga=ag?ag[w]:0,gb=bg?bg[w]:0,gn=ng?ng[w]:0;
   uint32_t need=ga|gb|(gn&~aw&bw);
   if(__builtin_expect(need!=0,0)){
    int base=w<<5;
    while(need){
     int bit=__builtin_clz(need);
     uint32_t mask=0x80000000u>>bit;
     need^=mask;
     int x=base+bit;
     int top=(ga&mask)?apx[x]:((aw&mask)?0:255);
     int bot=(gb&mask)?bpx[x]:((bw&mask)?0:255);
     int bel=(gn&mask)?npx[x]:((nw&mask)?0:255);
     if(reduce_vertical(top,bot,bel)<t[bit&3])out_w|=mask;
     else out_w&=~mask;
    }
   }
   any|=out_w;
   put_be32(out+w*4,out_w);
  }
 }
 if(HD_STRIDE>w_hi*4)memset(out+w_hi*4,0,(size_t)(HD_STRIDE-w_hi*4));
 if(any)emit_data(p,d,out);
 else emit_blank(p,d,1);
}
// Zero-copy 3-slot 1200x1200 -> 1200x600 reduction: swaps slot indices instead
// of memcpy/memcmp, deferring every odd-completed non-blank pair by one source
// row so isolated odd hairlines survive without fattening horizontal edges.
static void reduce1200_slot(Page *p,Decode *d,int cur_idx,int y,int end){
 const HdSlot *cur=&d->hd[cur_idx];
 if(y&1){
  const HdSlot *pend=&d->hd[d->pend_idx];
  if(pend->blank&&cur->blank){
   d->pend_idx=-1;
   emit_blank(p,d,(y+1)/2-d->out_y);
  }else{
   d->def_idx=cur_idx;
   d->has_deferred=true;
  }
  y++;
 }
 if(y<end){
  if(d->has_deferred)flush_deferred_hd(p,d,cur_idx);
  if(y+2<=end)render_hd_slot(p,d,cur_idx,end/2);
  if(end&1)d->pend_idx=cur_idx;
 }
}
typedef struct {
 unsigned w,r,xdpi,ydpi,bits,xfactor;
 bool ink;
} PageGeom;
static bool parse_page_header(Page *p,bool apple,PageGeom *g){
 U *h=p->head;
 unsigned w=get(h+(apple?12:372)),r=get(h+(apple?16:376)),xdpi=get(h+(apple?20:276));
 unsigned ydpi=apple?xdpi:get(h+280);
 unsigned bits=apple?h[0]:get(h+388),cs=apple?h[1]:get(h+400);
 bool ink=!apple&&cs==3;
 if(xdpi!=300&&xdpi!=600&&xdpi!=1200)return false;
 if(ydpi!=xdpi&&(apple||xdpi!=1200||ydpi!=600))return false;
 unsigned xfactor=xdpi/300,yfactor=ydpi/300;
 // Clients round A4 in different directions. Clip excess at the far edge
 // and pad shortages with white, without resampling any interior pixels.
 if(w<2479*xfactor||w>(MAX_WIDTH/2)*xfactor||r<3506*yfactor||r>3509*yfactor)return false;
 if(bits==24){if(cs!=1&&(apple||cs!=19))return false;}
 else if((bits!=8&&bits!=1)||(cs!=0&&!ink&&(apple||cs!=18)))return false;
 if(!apple&&(get(h+396)||get(h+392)!=(w*bits+7)/8||get(h+384)!=(bits==1?1:8)))return false;
 p->in_dpi=(int)xdpi;
 if(xdpi==1200){
  p->width=HD_WIDTH;p->height=HD_HEIGHT;p->stride=HD_STRIDE;p->bpp=2;
 }else{
  p->width=A4_WIDTH;p->height=A4_HEIGHT;p->stride=624;p->bpp=1;
 }
 *g=(PageGeom){.w=w,.r=r,.xdpi=xdpi,.ydpi=ydpi,.bits=bits,.xfactor=xfactor,.ink=ink};
 return true;
}
static bool decode_page(Page *p,Decode *d,const PageGeom *g){
 int r=(int)g->r,w=(int)g->w,bits=(int)g->bits,xdpi=(int)g->xdpi,ydpi=(int)g->ydpi;
 bool hd_reduce=xdpi==1200&&ydpi==1200;
 const int top_clip=hd_reduce?HD_CLIP_Y:HD_CLIP_Y/2;
 const int bot_clip=top_clip+(hd_reduce?2*HD_HEIGHT:HD_HEIGHT);
 int pad_w=(int)(A4_WIDTH/2*g->xfactor);
 bool ink=g->ink;
#ifdef ESP_PLATFORM
 d->last_yield_us=esp_timer_get_time();
#endif
 for(int y=0;y<r;){
#ifdef ESP_PLATFORM
  if(!(y&255)){
   int64_t now=esp_timer_get_time();
   if(now-d->last_yield_us>=50000){vTaskDelay(1);d->last_yield_us=esp_timer_get_time();}
  }
#endif
  int rep_i=br_get(&d->br);
  if(rep_i<0||y+rep_i>=r)return false;
  int end=y+rep_i+1;
  if(xdpi==1200){
   if(end<=top_clip||(y>=bot_clip&&!d->has_deferred)){
    if(!skip_row(d,w,bits))return false;
    y=end;continue;
   }
   int cur_idx=0;
   if(hd_reduce)while(cur_idx==d->pend_idx||cur_idx==d->def_idx)cur_idx++;
   int kind=(bits==8)?read_row_1200_gray8(d,cur_idx,w,ink)
                     :read_row_1200_other(d,cur_idx,w,bits,ink);
   if(kind<0)return false;
   if(hd_reduce){
    int lo=y<top_clip?top_clip:y,hi=end>bot_clip?bot_clip:end;
    if(lo<hi)reduce1200_slot(p,d,cur_idx,lo-top_clip,hi-top_clip);
    if(end>bot_clip&&d->has_deferred)flush_deferred_hd(p,d,cur_idx);
   }else{
    int hi=end>bot_clip?bot_clip:end;
    render_hd_slot(p,d,cur_idx,hi-top_clip);
   }
  }else{
   RowSlot *cur=&d->cold->lo_row;
   if(read_row_generic(d,cur,w,bits,ink,xdpi,pad_w)<0)return false;
   render_slot(p,d,cur,600/xdpi,end*(600/xdpi));
  }
  y=end;
 }
 if(hd_reduce)flush_deferred_hd(p,d,-1);
 if(d->out_y<p->height)emit_blank(p,d,p->height-d->out_y);
 return true;
}
// emit takes ownership, including on USB failure.
// read returns >0 bytes read, 0 on clean EOF, or -1 on error.
int raster(void *ctx,Reader read,bool (*emit)(U*,size_t)){
 // Keep hot JBIG state (Page, ~8.4 KiB) and compact Decode (~5.7 KiB, incl.
 // 4 KiB read buffer) in internal SRAM; keep 3-slot row ring & cache in PSRAM.
 Decode *d=alloc_fast(sizeof(Decode));
 ColdBuf *cold=d?LARGE(sizeof(ColdBuf)):NULL;
 Page *p=cold?alloc_fast(sizeof(Page)):NULL;
 U *scratch=p?LARGE(CAP):NULL;
 if(!d||!cold||!p||!scratch){free(scratch);free(p);free(cold);free(d);return -2;}
 d->br.ctx=ctx;d->br.read=read;d->cold=cold;
#ifdef ESP_PLATFORM
 PipeRing *ring=alloc_fast(sizeof(PipeRing));
 U (*ring_data)[HD_STRIDE]=ring?LARGE(RING_SLOTS*HD_STRIDE):NULL;
 bool pipe_ok=false;
 if(ring&&ring_data){
  ring->page=p;ring->data=ring_data;ring->prod_task=xTaskGetCurrentTaskHandle();
  ring->start_sem=xSemaphoreCreateBinary();
  ring->done_sem=xSemaphoreCreateBinary();
  ring->exit_sem=xSemaphoreCreateBinary();
  if(ring->start_sem&&ring->done_sem&&ring->exit_sem&&
     xTaskCreatePinnedToCore(jbig_task,"jbig",4096,ring,3,&ring->cons_task,1)==pdPASS){
   pipe_ok=true;d->ring=ring;
  }
 }
 if(!pipe_ok&&ring){
  if(ring->start_sem)vSemaphoreDelete(ring->start_sem);
  if(ring->done_sem)vSemaphoreDelete(ring->done_sem);
  if(ring->exit_sem)vSemaphoreDelete(ring->exit_sem);
  free(ring_data);free(ring);ring=NULL;ring_data=NULL;
 }
#endif
 int ret=-1;
 U sig[12];
 if(br_read(&d->br,sig,4)==1){
  bool apple=!memcmp(sig,"UNIR",4);
  unsigned count=0;
  bool sig_ok=apple?(br_read(&d->br,sig+4,8)==1&&!memcmp(sig,"UNIRAST\0",8)):!memcmp(sig,"RaS2",4);
  if(sig_ok){
   if(apple)count=get(sig+8);
   for(int i=0;;i++){
    int rc=br_read(&d->br,p->head,apple?32:1796);
    if(rc!=1||i>=100||(count&&(unsigned)i>=count)){
     ret=(!rc&&i&&(!count||count==(unsigned)i))?i:-1;
     break;
    }
    PageGeom geom;
    if(!parse_page_header(p,apple,&geom)){ret=-1;break;}
    if(!scratch){
     scratch=LARGE(CAP);
     if(!scratch){ret=-2;break;}
    }
    p->pos=0;p->start=0;p->y=0;p->old=false;p->nonblank_prev=false;p->dirty_mask=0;
    memset(p->lines,0,sizeof p->lines);
    p->buf=scratch;p->s.file=p;p->s.byte_out=output;
    d->out_y=0;d->pend_idx=-1;d->def_idx=-1;d->has_deferred=false;
    for(int s=0;s<3;s++)hd_clear_slot(&d->hd[s]);
#ifdef ESP_PLATFORM
    if(ring){
     atomic_store_explicit(&ring->head,0,memory_order_relaxed);
     atomic_store_explicit(&ring->tail,0,memory_order_relaxed);
     atomic_store_explicit(&ring->eof,false,memory_order_relaxed);
     atomic_store_explicit(&ring->abort,false,memory_order_relaxed);
     atomic_store_explicit(&ring->prod_wait,false,memory_order_relaxed);
     atomic_store_explicit(&ring->cons_wait,false,memory_order_relaxed);
     xSemaphoreGive(ring->start_sem);
    }
#endif
    bool ok=decode_page(p,d,&geom);
#ifdef ESP_PLATFORM
    if(ring){
     if(ok)atomic_store_explicit(&ring->eof,true,memory_order_seq_cst);
     else atomic_store_explicit(&ring->abort,true,memory_order_seq_cst);
     xTaskNotifyGive(ring->cons_task);
     xSemaphoreTake(ring->done_sem,portMAX_DELAY);
    }
#endif
    int n=ok?finish(p):0;
    if(!n){ret=-1;break;}
    last_dpi=p->in_dpi;last_bpp=p->bpp;last_zjs=n;
    // Shrink to exact page size so multiple encoded pages can queue for USB asynchronously.
    U *out=LARGE(n);
#ifdef ESP_PLATFORM
    if(!out){printer_wait_idle();out=LARGE(n);}
#endif
    if(out){
     memcpy(out,scratch,n);
     if(!emit(out,n)){ret=-2;break;}
    }else{
     bool sent=emit(scratch,n);
     scratch=NULL;
     if(!sent){ret=-2;break;}
#ifdef ESP_PLATFORM
     printer_wait_idle();
#endif
    }
   }
  }
 }
#ifdef ESP_PLATFORM
 if(ring){
  atomic_store_explicit(&ring->quit,true,memory_order_release);
  xSemaphoreGive(ring->start_sem);
  xSemaphoreTake(ring->exit_sem,portMAX_DELAY);
  vSemaphoreDelete(ring->start_sem);
  vSemaphoreDelete(ring->done_sem);
  vSemaphoreDelete(ring->exit_sem);
  free(ring_data);
  free(ring);
 }
#endif
 free(scratch);free(p);free(cold);free(d);
 return ret;
}
