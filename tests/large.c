#include "../main/drivers/hp1020/raster.c"
#include <stdio.h>
int main(int argc,char **argv){
 bool hd=argc>1&&!strcmp(argv[1],"1200");
 Page *p=calloc(1,sizeof(Page));
 if(!p)return 1;
 p->width=hd?HD_WIDTH:4960;
 p->height=hd?HD_HEIGHT:7016;
 p->stride=hd?HD_STRIDE:624;
 p->bpp=hd?2:1;
 p->buf=malloc(CAP);
 p->s.file=p;p->s.byte_out=output;
 int bytes=p->width/8;
 for(int i=0;i<p->height;i++){if(fread(p->lines[i&1],bytes,1,stdin)!=1)return 1;line(p);}
 int n=finish(p);fwrite(p->buf,1,n,stdout);free(p->buf);free(p);return n?0:1;
}
