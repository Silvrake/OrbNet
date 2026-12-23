#ifndef ORBNET_COMMON_H
#define ORBNET_COMMON_H

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <bcrypt.h>
typedef SOCKET orb_sock_t;
#define ORB_INVALID_SOCK INVALID_SOCKET
#else
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <netdb.h>
#include <errno.h>
#include <sys/select.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>
typedef int orb_sock_t;
#define ORB_INVALID_SOCK (-1)
#endif

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <time.h>

#define ORBNET_VERSION        "2.2.10-test"
#define ORBNET_BRAND          "OrbNet"
#define ORBNET_INVITE_PREFIX  "orbnet2-"
#define ORBNET_ROOT_PREFIX    "orbroot1-"
#define ORBNET_DEFAULT_PORT   41641
#define ORBNET_DEFAULT_IPC    41642
#define ORBNET_MAX_PEERS      128
#define ORBNET_MAX_ADMINS     16
#define ORBNET_MAX_RECORDS    512
#define ORBNET_MAX_SUBNETS    16
#define ORBNET_MAX_RULES      32
#define ORBNET_MAX_CANDS      12
#define ORBNET_MAX_BROKERS    4
#define ORBNET_MAX_STUNS      8
#define ORBNET_LOG_RING_SIZE  256

/* Wire outer packet types (Section 10.3) */
#define PKT_OUTER_HANDSHAKE1  1
#define PKT_OUTER_HANDSHAKE2  2
#define PKT_OUTER_DATA        3
#define PKT_OUTER_RELAY       5

/* Encrypted tunnel inner packet types */
#define PKT_INNER_KEEPALIVE     0x00
#define PKT_INNER_IPV4          0x01
#define PKT_INNER_STATE_DIGEST  0x02
#define PKT_INNER_STATE_RECORDS 0x03
#define PKT_INNER_TOPOLOGY      0x04
#define PKT_INNER_INTRO         0x05
#define PKT_INNER_JOIN          0x06
#define PKT_INNER_PING          0x07
#define PKT_INNER_PONG          0x08
#define PKT_INNER_ROUTE         0x0a  /* authenticated UDP hop carrying an E2E packet */
#define PKT_INNER_CAPS_REQ      0x09  /* member -> admin: desired relay/gateway caps (awaiting signed cert) */

/* NAT types */
typedef enum {
    NAT_UNKNOWN   = 0,
    NAT_OPEN_CONE = 1,
    NAT_SYMMETRIC = 2,
    NAT_BLOCKED   = 3
} orb_nat_type_t;

/* Link status for each peer */
typedef enum {
    LINK_OFFLINE    = 0,
    LINK_LAN_DIRECT = 1,
    LINK_WAN_DIRECT = 2,
    LINK_RELAYED    = 3,
    LINK_DIRECT_UNKNOWN = 4
} orb_link_mode_t;

typedef struct {
    uint32_t network_be; /* network address masked, network byte order */
    uint32_t mask_be;    /* subnet mask, network byte order */
    uint8_t  prefix_len;
    char     str[32];    /* e.g. "192.168.1.0/24" */
} orb_cidr_t;
#ifdef __APPLE__
bool orb_underlay_allowed(uint32_t addr_be);
#endif

typedef struct {
    uint64_t ts_ms;
    char     level[8];
    char     msg[320];
} orb_log_entry_t;

/* Time helpers */
uint64_t orb_now_ms(void);
uint64_t orb_now_sec(void);
void     orb_utc_date_str(int day_offset, char out_yyyymmdd[16]);

/* Logging */
void     orb_log(const char *level, const char *fmt, ...);
size_t   orb_log_snapshot(orb_log_entry_t *out, size_t max_entries);

/* IPv4 & CIDR helpers */
bool     orb_parse_ipv4(const char *ip_str, uint32_t *out_be);
void     orb_format_ipv4(uint32_t ip_be, char out_str[16]);
bool     orb_parse_cidr(const char *cidr_str, orb_cidr_t *out);
bool     orb_cidr_contains(const orb_cidr_t *cidr, uint32_t ip_be);
bool     orb_cidr_overlaps(const orb_cidr_t *a, const orb_cidr_t *b);
uint32_t orb_cidr_translate(uint32_t ip_be, const orb_cidr_t *from, const orb_cidr_t *to);
bool     orb_sockaddr_from_str(const char *ip_port, struct sockaddr_in *out);
void     orb_sockaddr_to_str(const struct sockaddr_in *addr, char out[32]);
bool     orb_sockaddr_equal(const struct sockaddr_in *a, const struct sockaddr_in *b);
bool     orb_is_private_ipv4(uint32_t ip_be);
uint32_t orb_node_id4(const uint8_t pk[32]);

/* File I/O helpers */
bool     orb_mkdir_p(const char *dir);
char    *orb_read_file_text(const char *path, size_t *out_len);
bool     orb_write_file_atomic(const char *path, const void *data, size_t len);

#endif /* ORBNET_COMMON_H */
