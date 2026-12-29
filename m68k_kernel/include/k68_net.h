#ifndef AMIGAOS68K_K68_NET_H
#define AMIGAOS68K_K68_NET_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/* Clean-room AmigaOS68k TCP/IP Stack, bsdsocket.library v4.307, and POSIX Socket API */

#define K68_AF_INET      2
#define K68_SOCK_STREAM  1
#define K68_SOCK_DGRAM   2
#define K68_SOCK_RAW     3
#define K68_IPPROTO_TCP  6
#define K68_IPPROTO_UDP  17
#define K68_IPPROTO_ICMP 1

#define K68_MSG_PEEK     0x02U
#define K68_MSG_DONTWAIT 0x40U
#define K68_MSG_NOSIGNAL 0x4000U

typedef struct {
    uint16_t sin_family;
    uint16_t sin_port;      /* network byte order (big-endian) */
    uint32_t sin_addr;      /* network byte order (big-endian) */
    uint8_t  sin_zero[8];
} k68_sockaddr_in_t;

typedef struct {
    bool     present;
    bool     link_up;
    uint8_t  mac[6];
    uint32_t ip_be;
    uint32_t mask_be;
    uint32_t gw_be;
    uint32_t dns_be;
    uint32_t tx_pkts;
    uint32_t rx_pkts;
    uint32_t tx_bytes;
    uint32_t rx_bytes;
    bool     dhcp_ok;
} k68_net_info_t;

void net_init(void);
void net_poll(void);
void net_get_info(k68_net_info_t *out);
void net_set_static(uint32_t ip_be, uint32_t mask_be, uint32_t gw_be, uint32_t dns_be);
int  net_dhcp_acquire(uint32_t timeout_ms);
int  net_dns_resolve(const char *host, uint32_t *out_ip_be);
int  net_ping(uint32_t dst_ip_be, uint16_t seq, uint32_t timeout_ms, uint32_t *out_rtt_ms);
int  net_http_get(const char *url, char *out_buf, uint32_t max_len, uint32_t *out_len, int *out_status);

/* Clean-room bsdsocket.library v4.307 & internal POSIX socket backend */
int      bsd_socket(int domain, int type, int proto);
int      bsd_bind(int s, const void *addr, uint32_t addrlen);
int      bsd_listen(int s, int backlog);
int      bsd_accept(int s, void *addr, uint32_t *addrlen);
int      bsd_connect(int s, const void *addr, uint32_t addrlen);
int      bsd_sendto(int s, const void *buf, uint32_t len, uint32_t flags, const void *to, uint32_t tolen);
int      bsd_send(int s, const void *buf, uint32_t len, uint32_t flags);
int      bsd_recvfrom(int s, void *buf, uint32_t len, uint32_t flags, void *from, uint32_t *fromlen);
int      bsd_recv(int s, void *buf, uint32_t len, uint32_t flags);
int      bsd_shutdown(int s, int how);
int      bsd_setsockopt(int s, int level, int optname, const void *optval, uint32_t optlen);
int      bsd_getsockopt(int s, int level, int optname, void *optval, uint32_t *optlen);
int      bsd_getsockname(int s, void *addr, uint32_t *addrlen);
int      bsd_getpeername(int s, void *addr, uint32_t *addrlen);
int      bsd_ioctl_socket(int s, uint32_t req, void *argp);
int      bsd_close_socket(int s);
int      bsd_errno(void);
uint32_t bsd_inet_addr(const char *cp);
char    *bsd_inet_ntoa(uint32_t in_be);
void    *bsd_gethostbyname(const char *name);
int      bsd_gethostname(char *buf, int len);
uint32_t bsd_gethostid(void);
int      bsd_poll_readable(int s);
int      bsd_poll_events(int s);
int      bsd_accept_nb(int s, void *addr, uint32_t *addrlen);
int      bsd_recvfrom_nb(int s, void *buf, uint32_t len, uint32_t flags, void *from, uint32_t *fromlen);
int      bsd_set_nonblock(int s, bool nb);
int      bsd_bytes_avail(int s);
int      bsd_wait_select(int nfds, void *rfds, void *wfds, void *efds, void *timeout, uint32_t *sigmask);
void     bsd_set_socket_signals(uint32_t intmask, uint32_t iomask, uint32_t urgmask);
int      bsd_getdtablesize(void);
void     bsd_set_errno_ptr(int *errno_p, int size);
int      bsd_socket_base_tag_list(void *tags);

/* AmigaDOS networking CLI commands */
int cmd_ifconfig(const char *args);
int cmd_ping(const char *args);
int cmd_netstat(const char *args);
int cmd_wget(const char *args);
int cmd_curl(const char *args);
int cmd_nslookup(const char *args);
int cmd_httpserve(const char *args);

/* Host unit-test loopback frame injection hook (unused on bare-metal) */
#ifndef K68_NET_NO_TEST_HOOKS
typedef struct {
    int  (*send_frame)(const void *frame, uint32_t len);
    int  (*recv_frame)(void *buf, uint32_t max_len);
    uint64_t (*now_ms)(void);
    const uint8_t *mac;
} k68_net_backend_t;
void net_set_test_backend(const k68_net_backend_t *be);
#endif

#endif /* AMIGAOS68K_K68_NET_H */
