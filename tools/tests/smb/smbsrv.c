/* Host test: Pi4000's SMB server (bm_smb.c), its lwIP glue (bm_netsvc.c), lwIP
   and the FAT/exFAT driver on a card image, reachable from this machine as
   10.77.0.2 through a TAP device - for smbclient and wintest.py. The WLAN
   driver's queues are modelled (64 frames out, 16 in a round), packet loss and
   a slow card can be set. Needs root. SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <net/if.h>
#include <linux/if_tun.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include "lwip/init.h"
#include "lwip/netif.h"
#include "lwip/timeouts.h"
#include "lwip/etharp.h"
#include "lwip/tcp.h"
#include "netif/ethernet.h"
#include "../../../machine/arm/bm_fat.h"
static FILE *lg;
void kprintf(const char *f, ...) { va_list v; va_start(v, f); vfprintf(lg, f, v); va_end(v); fflush(lg); }
#include "../../../machine/arm/bm_sd.h"
static FILE *sd_img; static int sd_cmd_us, sd_sec_us; static unsigned long sd_cmds, sd_secs;
int bm_sd_init(void){ return 0; }
int bm_sd_read(uint32_t lba, uint32_t n, void *b){ sd_cmds++; if(sd_cmd_us) usleep(getenv("SINGLE") ? (useconds_t)n*sd_cmd_us/20 : sd_cmd_us/4+ (useconds_t)n*sd_sec_us/4); fseeko(sd_img,(off_t)lba*512,SEEK_SET); return fread(b,512,n,sd_img)==n?0:-2; }
int bm_sd_write(uint32_t lba, uint32_t n, const void *b){ sd_cmds++; sd_secs+=n; if(sd_cmd_us) usleep(getenv("SINGLE") ? (useconds_t)n*sd_cmd_us : sd_cmd_us+(useconds_t)n*sd_sec_us); fseeko(sd_img,(off_t)lba*512,SEEK_SET); int r=fwrite(b,512,n,sd_img)==n?0:-2; fflush(sd_img); return r; }
void bm_sd_set_shared(int on){} uint32_t bm_sd_sectors(void){ return 0; }
int bm_smb_in_use(const char *path){ return 0; }
uint64_t bm_smb_unix_now(void){ return (uint64_t)time(0); }
const char *bm_smb_password(void){ return "amiga"; }
uint32_t bm_smb_random(void){ return (uint32_t)rand() ^ ((uint32_t)rand() << 16); }
uint32_t bm_smb_ms(void){ struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return t.tv_sec*1000+t.tv_nsec/1000000; }
uint32_t bm_net_rand(void){ return bm_smb_random(); }
int bm_net_ip(char *o){ strcpy(o,"10.77.0.2"); return 1; }
uint32_t bm_wlan_ms(void){ struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return t.tv_sec*1000+t.tv_nsec/1000000; }
uint32_t sys_now(void){ return bm_wlan_ms(); }
static uint8_t mac[6]={2,0,0,0,0,7}; const uint8_t *bm_wlan_mac(void){return mac;}
extern void bm_netsvc_start(void); extern void bm_netsvc_poll(void);

/* ---- the WLAN stand-in: a TAP device, with the driver's queues ---- */
static int tap;
#define TXQ 64
static uint8_t txq[TXQ][1536]; static int txl[TXQ]; static unsigned txw, txr;
static unsigned long txdrop, rxdrop, rxn, txn; static int loss_pm;   /* per mille */
static err_t linkout(struct netif *n, struct pbuf *p){ static uint8_t fr[1600]; if(p->tot_len>sizeof fr) return ERR_BUF; pbuf_copy_partial(p,fr,p->tot_len,0);
  if(txw-txr>=TXQ){ txdrop++; return ERR_MEM; } memcpy(txq[txw%TXQ],fr,p->tot_len); txl[txw%TXQ]=p->tot_len; txw++; return ERR_OK; }
static err_t nif_init(struct netif *n){ n->name[0]='w'; n->name[1]='l'; n->output=etharp_output; n->linkoutput=linkout; n->mtu=1500; n->hwaddr_len=6; memcpy(n->hwaddr,mac,6); n->flags=NETIF_FLAG_BROADCAST|NETIF_FLAG_ETHARP|NETIF_FLAG_ETHERNET|NETIF_FLAG_UP|NETIF_FLAG_LINK_UP; return ERR_OK; }
static struct netif nif;
/* the chip: holds at most CHIPQ frames while the host is busy, the rest is lost */
#define CHIPQ 64
static void wlan_service(void){
  int txper=getenv("TXPER")?atoi(getenv("TXPER")):1000; while(txr!=txw && txper-->0){ if(!(loss_pm && rand()%1000<loss_pm)) { if(write(tap,txq[txr%TXQ],txl[txr%TXQ])<0){} } txn++; txr++; }
  static uint8_t fr[2000];
  for(int i=0;i<16;i++){ int n=read(tap,fr,sizeof fr); if(n<=0) break; rxn++;
    if(loss_pm && rand()%1000<loss_pm) continue;
    struct pbuf *p=pbuf_alloc(PBUF_RAW,(u16_t)n,PBUF_POOL); if(!p){ rxdrop++; continue; } pbuf_take(p,fr,(u16_t)n); if(nif.input(p,&nif)!=ERR_OK) pbuf_free(p); }
}
int main(int argc,char**argv){
  lg=fopen(getenv("SMBLOG")?getenv("SMBLOG"):"smb.log","w");
    if(argc<4){ puts("usage: smbsrv <card ms per command in us> <loss per mille> <image>"); return 1; }
  { sd_cmd_us=atoi(argv[1]); sd_sec_us=sd_cmd_us/20; }
  sd_img=fopen(argv[3],"r+b"); if(!sd_img||bm_fat_mount(1)){ puts("mount failed"); return 1; }
  { bm_file_t f; bm_fat_create("","amiga",1,&f); const char *d[]={"rom","adf","hdf","hdd","config","sys"}; for(int i=0;i<6;i++) bm_fat_create("amiga",d[i],1,&f); }
 if(argc>2) loss_pm=atoi(argv[2]);
  tap=open("/dev/net/tun",O_RDWR); struct ifreq ifr; memset(&ifr,0,sizeof ifr); ifr.ifr_flags=IFF_TAP|IFF_NO_PI; strcpy(ifr.ifr_name,"tap7");
  if(ioctl(tap,TUNSETIFF,&ifr)<0){perror("TUNSETIFF");return 1;}
  int s=socket(AF_INET,SOCK_DGRAM,0); struct sockaddr_in *a=(void*)&ifr.ifr_addr; a->sin_family=AF_INET; inet_aton("10.77.0.1",&a->sin_addr); ioctl(s,SIOCSIFADDR,&ifr);
  inet_aton("255.255.255.0",&a->sin_addr); ioctl(s,SIOCSIFNETMASK,&ifr); ioctl(s,SIOCGIFFLAGS,&ifr); ifr.ifr_flags|=IFF_UP|IFF_RUNNING; ioctl(s,SIOCSIFFLAGS,&ifr);
  /* the chip's buffer: a short queue on the kernel's side */
  ifr.ifr_qlen=CHIPQ; ioctl(s,SIOCSIFTXQLEN,&ifr);
  fcntl(tap,F_SETFL,O_NONBLOCK);
  lwip_init(); ip4_addr_t ip,nm,gw; IP4_ADDR(&ip,10,77,0,2); IP4_ADDR(&nm,255,255,255,0); IP4_ADDR(&gw,10,77,0,1);
  netif_add(&nif,&ip,&nm,&gw,0,nif_init,ethernet_input); netif_set_default(&nif); netif_set_up(&nif); netif_set_link_up(&nif);
  bm_netsvc_start();
  uint32_t tt=0, ts=0;
  for(;;){ uint32_t t=bm_wlan_ms(); wlan_service(); if(t-tt>=5){ tt=t; sys_check_timeouts(); } bm_netsvc_poll();
    if(t-ts>=2000){ ts=t; 
    kprintf("[H] sd cmds %lu sectors %lu\n",sd_cmds,sd_secs);
    kprintf("[H] rx %lu tx %lu txdrop %lu rxdrop(pool) %lu\n",rxn,txn,txdrop,rxdrop); }
    usleep(getenv("LOOPUS")?atoi(getenv("LOOPUS")):200); }
}
