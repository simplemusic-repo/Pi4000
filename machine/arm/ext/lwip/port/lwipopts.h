/* lwIP options for Pi4000: one Ethernet interface (the Pi's WLAN), no OS,
   raw API only, polled from core 2 (bm_net.c). */
#ifndef PI4000_LWIPOPTS_H
#define PI4000_LWIPOPTS_H

#define NO_SYS                      1
#define SYS_LIGHTWEIGHT_PROT        0
#define LWIP_SOCKET                 0
#define LWIP_NETCONN                0
#define LWIP_IPV4                   1
#define LWIP_IPV6                   0
#define LWIP_ARP                    1
#define LWIP_ETHERNET               1
#define LWIP_ICMP                   1
#define LWIP_RAW                    1     /* ping on the Amiga (bm_sock.c) */
#define MEMP_NUM_RAW_PCB            8
#define LWIP_UDP                    1
#define LWIP_TCP                    1
#define LWIP_DHCP                   1
#define LWIP_DHCP_DOES_ACD_CHECK    0
#define LWIP_ACD                    0
#define LWIP_AUTOIP                 0
#define LWIP_DNS                    1
#define LWIP_IGMP                   1
#define LWIP_NETIF_HOSTNAME         1
#define LWIP_NETIF_STATUS_CALLBACK  1
#define LWIP_NETIF_LINK_CALLBACK    1
#define LWIP_NUM_NETIF_CLIENT_DATA  2
#define LWIP_SINGLE_NETIF           1

#define MEM_ALIGNMENT               8
#define MEM_SIZE                    (512 * 1024)
#define MEMP_NUM_PBUF               64
#define MEMP_NUM_UDP_PCB            40
#define MEMP_NUM_TCP_PCB            64
#define MEMP_NUM_TCP_PCB_LISTEN     16
#define MEMP_NUM_TCP_SEG            512
#define MEMP_NUM_SYS_TIMEOUT        16
#define PBUF_POOL_SIZE              96
#define PBUF_POOL_BUFSIZE           1600

#define TCP_MSS                     1460
#define TCP_WND                     (16 * TCP_MSS)
#define TCP_SND_BUF                 (16 * TCP_MSS)
#define TCP_SND_QUEUELEN            64
#define TCP_QUEUE_OOSEQ             1
#define LWIP_TCP_KEEPALIVE          1

/* the sockets of the Amiga's programs (bm_sock.c) */
#define SO_REUSE                    1
#define LWIP_NETIF_LOOPBACK         1     /* to our own address, as from one Amiga program to another */
#define LWIP_LOOPBACK_MAX_PBUFS     32
#define DNS_TABLE_SIZE              8

#define LWIP_MDNS_RESPONDER         1
#define MDNS_MAX_SERVICES           4
#define LWIP_NETBIOS_RESPOND_NAME_QUERY 1

#define SNTP_SERVER_DNS             1
#define SNTP_UPDATE_DELAY           (3600 * 1000)
extern void bm_net_sntp_set(unsigned long sec);
#define SNTP_SET_SYSTEM_TIME(sec)   bm_net_sntp_set((unsigned long)(sec))

#define LWIP_CHECKSUM_ON_COPY       1
#define LWIP_STATS                  0
#define LWIP_DEBUG                  0
#define LWIP_PROVIDE_ERRNO          1
#define LWIP_TIMERS                 1
#define LWIP_NETIF_TX_SINGLE_PBUF   1


/* DHCP times: a lease shorter than 10 minutes (or none at all, which
   lwIP turns into "1 minute") is taken as 10 minutes - the address went
   away and came back every minute, and Windows/Mac lost the Pi each time */
#define DHCP_DEFINE_CUSTOM_TIMEOUTS 1
#define DHCP_COARSE_TIMER_SECS 60
#define DHCP_COARSE_TIMER_MSECS (DHCP_COARSE_TIMER_SECS * 1000UL)
#define DHCP_FINE_TIMER_MSECS 500
#define BM_DHCP_MIN(x) ((x) < 600 ? 600 : (x))
#define SET_TIMEOUT_FROM_OFFERED(result, offered, min, max) do { \
  u32_t timeout = (BM_DHCP_MIN(offered) + DHCP_COARSE_TIMER_SECS / 2) / DHCP_COARSE_TIMER_SECS; \
  if (timeout > max) timeout = max; \
  if (timeout == min) timeout = 1; \
  result = (dhcp_timeout_t)timeout; } while (0)
#define DHCP_SET_TIMEOUT_FROM_OFFERED_T0_LEASE(res, dhcp)  SET_TIMEOUT_FROM_OFFERED(res, (dhcp)->offered_t0_lease, 0, 0xffff)
#define DHCP_SET_TIMEOUT_FROM_OFFERED_T1_RENEW(res, dhcp)  SET_TIMEOUT_FROM_OFFERED(res, (dhcp)->offered_t1_renew, 0, 0xffff)
#define DHCP_SET_TIMEOUT_FROM_OFFERED_T2_REBIND(res, dhcp) SET_TIMEOUT_FROM_OFFERED(res, (dhcp)->offered_t2_rebind, 0, 0xffff)
#define DHCP_NEXT_TIMEOUT_THRESHOLD ((60 + DHCP_COARSE_TIMER_SECS / 2) / DHCP_COARSE_TIMER_SECS)
#define DHCP_REQUEST_BACKOFF_SEQUENCE(tries)   (u16_t)(( (tries) < 6 ? 1 << (tries) : 60) * 1000)

#define NETBIOS_LWIP_NAME "PI4000"
#define LWIP_MDNS_SEARCH 0
#endif
