/* lwIP hook file (LWIP_HOOK_FILENAME, lwipopts.h): included by the lwIP sources that use hooks. */
#ifndef LAN_HOOKS_H
#define LAN_HOOKS_H

#include "lwip/ip_addr.h"

/* RFC 6528 initial sequence number (LAN/common/lan_netif.c over lan_rand.c; LWIP-013 T6, eSPL issue #229) */
u32_t lan_tcp_isn(const ip_addr_t *local_ip, u16_t local_port, const ip_addr_t *remote_ip, u16_t remote_port);

#endif /* LAN_HOOKS_H */
