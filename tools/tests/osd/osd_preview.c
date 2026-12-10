/* osd_preview.c — Pi4000: draws the F11 menu with the real aga_hvs.c code
 * (aarch64, run under qemu-aarch64) into a picture. ./run_osd_preview.sh
 * args: lang(unused) level area/row row out.ppm. SPDX-License-Identifier: MIT */
#include "aga_hvs.c"
#include <stdio.h>
#include <stdlib.h>
/* nicer stubs for text producers */
void bm_osd_kick_text(char *b, int n){ (void)n; strcpy(b,"Kickstart 3.1 (40.68)"); }
void bm_osd_hd_text(int u, char *b, int n){ (void)n; static const char *t[4]={"[Workbench]","[Games]","[RTG]","Aus"}; strcpy(b,t[u&3]); }
void bm_hd_status(char *b, int n, int en){ (void)n;(void)en; strcpy(b,"bmhd.device ok"); }
int bm_osd_chip_kb(void){return 2048;} int bm_osd_z3_mb(void){return 128;} int bm_osd_nfloppy(void){return 2;} int bm_osd_nfloppy_boot(void){return 2;}
int bm_osd_sd_ok(void){return 1;} int bm_osd_clock_pct(void){return 80;} int bm_osd_clock_mhz(void){return 960;}
static const char *fl[]={"Workbench","Turrican_2.adf","Lemmings.adf","Monkey_Island_1.adf","Monkey_Island_2.adf","Speedball_2.adf"};
int bm_flp_count(void){return 6;} const char *bm_flp_name(int e){return fl[e%6];} int bm_flp_is_dir(int e){return e==0;}
int bm_flp_at_root(void){return 1;} const char *bm_flp_dir(void){return "adf";} const char *bm_flp_drive_name(int d){return d?"":"Turrican_2.adf";}
static uint32_t img[800*286];
static void dump(const char *fn, int sx, int sy){
  FILE *f=fopen(fn,"wb"); fprintf(f,"P6 %d %d 255\n",800*sx,286*sy);
  for(int y=0;y<286*sy;y++)for(int x=0;x<800*sx;x++){uint32_t c=img[(y/sy)*800+x/sx];fputc(c>>16&255,f);fputc(c>>8&255,f);fputc(c&255,f);}
  fclose(f);}
int main(int argc,char**argv){
  int lang=argc>1?atoi(argv[1]):0, lvl=argc>2?atoi(argv[2]):0, cat=argc>3?atoi(argv[3]):0, row=argc>4?atoi(argv[4]):0;
  extern int bm_osd_lang_en(void);
  (void)lang;
  for(int i=0;i<800*286;i++) img[i]=0xFF606060;
  struct osd_fb f={0}; f.d=img; f.pitch=800; f.sx=1; f.sy=1; f.bw=800; f.bh=286; f.x0=80; f.y0=15; f.w=640; f.h=256;
  osd_open=1; if(lvl==7){ osd_direct=4; welcome_mb=30419; help_page=cat; } else if(lvl==8){ osd_direct=3; welcome_mb=30419; } else if(lvl==10){ osd_direct=5; } else if(lvl==9){ osd_direct=1; flp_drive=cat; flp_row=row; } else { osd_show(lvl, lvl? OI_CAT_SYSTEM+cat : 0, row); if(!lvl) osd_row=cat; }
  osd_draw(&f);
  if(getenv("OSD_MEAS")){ struct osd_meas m={1<<30,1<<30,-(1<<30),-(1<<30),0}; struct osd_fb g=f; g.m=&m; osd_draw(&g);
    printf("%s %d %d\n",argv[5]?argv[5]:"o",m.x1-m.x0,m.y1-m.y0); }
  dump(argv[5]?argv[5]:"o.ppm",2,4);
  return 0; }
