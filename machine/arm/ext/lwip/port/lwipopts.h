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
#define LWIP_RAW                    0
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
#define MEM_SIZE                    (256 * 1024)
#define MEMP_NUM_PBUF               64
#define MEMP_NUM_UDP_PCB            8
#define MEMP_NUM_TCP_PCB            16
#define MEMP_NUM_TCP_PCB_LISTEN     4
#define MEMP_NUM_TCP_SEG            128
#define MEMP_NUM_SYS_TIMEOUT        16
#define PBUF_POOL_SIZE              96
#define PBUF_POOL_BUFSIZE           1600

#define TCP_MSS                     1460
#define TCP_WND                     (16 * TCP_MSS)
#define TCP_SND_BUF                 (16 * TCP_MSS)
#define TCP_SND_QUEUELEN            64
#define TCP_QUEUE_OOSEQ             1
#define LWIP_TCP_KEEPALIVE          1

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


#define NETBIOS_LWIP_NAME "PI4000"
#define LWIP_MDNS_SEARCH 0
#endif
