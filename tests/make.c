#include <cups/cups.h>
#include <cups/raster.h>
#include <cups/pwg.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
int main(int argc,char **argv){
 cups_raster_t *r=cupsRasterOpen(1,atoi(argv[1])?CUPS_RASTER_WRITE_APPLE:CUPS_RASTER_WRITE_PWG);
 cups_page_header2_t h;
 int dpi=argc>3?atoi(argv[3]):300;
 int ydpi=argc>4?atoi(argv[4]):dpi;
 int mono=!strcmp(argv[2],"black_1"),rgb=!strcmp(argv[2],"srgb_8");
 if(!cupsRasterInitPWGHeader(&h,pwgMediaForPWG("iso_a4_210x297mm"),argv[2],dpi,ydpi,"one-sided",NULL))return 1;
 fprintf(stderr,"%dx%d, %d\n",h.cupsWidth,h.cupsHeight,h.cupsBytesPerLine);
 unsigned char *b=malloc(h.cupsBytesPerLine);
 for(int page=0;page<2;page++){
  h.cupsInteger[0]=2;
  if(!cupsRasterWriteHeader2(r,&h))return 2;
  for(int y=0;y<h.cupsHeight;y++){
   memset(b,mono?0:255,h.cupsBytesPerLine);
   if(dpi==600||dpi==1200){
    // Odd coordinates and one-dot strokes catch both horizontal and vertical doubling.
    int xscale=dpi/600,yscale=ydpi/600,dy=y/yscale-101-100*page;
    if(dy>=0&&dy<61){
     for(int x=(83+dy)*xscale;x<(84+dy)*xscale;x++){
      if(mono)b[x/8]|=128>>(x%8);
      else memset(b+x*(rgb?3:1),0,rgb?3:1);
     }
    }
   }else if(y>=100+100*page&&y<150+100*page)memset(b+(mono?10:80),mono?255:0,mono?16:128);
   if(!cupsRasterWritePixels(r,b,h.cupsBytesPerLine))return 3;
  }
 }
 cupsRasterClose(r);return 0;
}
