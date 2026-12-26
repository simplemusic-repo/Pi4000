/* v1.69: thousands of random operations on a card, with file handles that are
 * kept while others change the same files (log.txt and the share, the Amiga
 * and a PC in one folder), then tools/tests/fat/check.py looks at the card:
 * every cluster of a file marked in use, none in two files, none lost.
 * SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bm_fat.h"
extern FILE *sd_img;
static unsigned s; static uint32_t R(uint32_t n){return rand_r(&s)%n;}
static uint8_t buf[1<<21];
static struct { bm_file_t f; int used; } old[8];                 /* handles somebody still has */
int main(int c,char**v){
 sd_img=fopen(v[1],"r+b"); s=atoi(v[2]); int n=atoi(v[3]);
 if(bm_fat_mount(1)) return 2;
 for(int i=0;i<(int)sizeof buf;i++) buf[i]=i*7+s;
 const char*dirs[]={"amiga/sys","amiga/hdd","amiga/hdd/A","amiga/iso"};
 bm_file_t f; bm_fat_create("","amiga",1,&f); bm_fat_create("amiga","sys",1,&f);bm_fat_create("amiga","hdd",1,&f);bm_fat_create("amiga/hdd","A",1,&f);bm_fat_create("amiga","iso",1,&f);
 static bm_file_t log; bm_fat_create("amiga/sys","log.txt",0,&log); uint32_t ll=0;
 for(int i=0;i<n;i++){
  char nm[40],p[99]; int d=R(4); sprintf(nm,"f%u with a long name.bin",R(25)); sprintf(p,"%s/%s",dirs[d],nm);
  int ok=!bm_fat_find(p,&f);
  if(ok&&!R(3)){ int k=R(8); old[k].f=f; old[k].used=1; }
  if(!R(4)){ int k=R(8); if(old[k].used){ bm_file_t*g=&old[k].f; int r; if(R(3)) r=bm_fat_write_at(g,R(2)?g->size:R(900000),buf,R(700000)); else r=bm_fat_truncate(g,R((uint32_t)g->size+1)); if(r) old[k].used=0; } }
  switch(R(12)){
   case 0: case 1: if(!ok) bm_fat_create(dirs[d],nm,0,&f); break;
   case 2: if(ok) bm_fat_write_at(&f,R(3000000),buf,R(1500000)); break;
   case 3: if(ok) bm_fat_write_at(&f,f.size,buf,R(400000)); break;
   case 4: if(ok) bm_fat_rewrite(&f,buf,R(1500000)); break;
   case 5: if(ok) bm_fat_truncate(&f,R((uint32_t)f.size+1)); break;
   case 6: if(ok) bm_fat_delete(p); break;
   case 7: if(!ok){ bm_fat_create(dirs[d],nm,0,&f); bm_fat_alloc_run(&f,R(4000000),R(1000000)); } break;
   case 8: if(ok){ char q[40]; sprintf(q,"f%u with a long name.bin",R(25)); bm_fat_rename(p,dirs[R(4)],q);} break;
   case 9: case 10: { uint32_t a=ll&~511u,l=R(60000); ll=a+l; bm_fat_write_at(&log,a,buf,l); } break;
   case 11: if(!R(3)){ bm_file_t g; if(!bm_fat_find("amiga/sys/log.txt",&g)){ if(R(2)) bm_fat_truncate(&g,0); else { bm_fat_delete("amiga/sys/log.txt"); if(R(2)) bm_fat_create("amiga/sys",nm,0,&g); bm_fat_create("amiga/sys","log.txt",0,&g);} } break; }
    if(!R(4)){ /* next start */ bm_fat_mount(1); if(bm_fat_find("amiga/sys/log.txt",&log)) return 3; memset(old,0,sizeof old); ll=R(40000); bm_fat_write_at(&log,0,buf,ll); if(log.size>ll) bm_fat_truncate(&log,ll);} break;
  }
 }
 fclose(sd_img); return 0; }
