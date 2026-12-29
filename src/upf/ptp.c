/*
 * The PTP instance of the NW-TT of the UPF.
 *
 * The TSN AF or TSCTSF configures the transport protocol of a PTP instance of the NW-TT with the UMIC (src/upf/nw-tt.c). The instance
 * then runs on the PTP port of the NW-TT, the device upf.nw_tt.ptp.interface, as a slave-only ordinary clock that uses the end-to-end
 * delay request-response mechanism of IEEE Std 1588-2019: it selects the grandmaster from the Announce messages (clause 9.3, the data set
 * comparison), takes the time of the Sync and Follow_Up messages, sends Delay_Req and takes the Delay_Resp, and computes the offset from
 * the master and the mean path delay (clause 11.3). The time stamps are the software ones of the kernel (SO_TIMESTAMPNS on reception, the
 * clock read just before the sending), and the result is logged; the UPF does not set its clock.
 *
 * The transport protocols are those of TS 23.501 clause K.2.2.6:
 *  - Ethernet (IEEE Std 1588 Annex E): frames of the Ethertype 0x88F7 to the multicast address 01-1B-19-00-00-00;
 *  - UDP over IPv4 (Annex C): the event messages on port 319 and the general ones on 320 of the group 224.0.1.129;
 *  - UDP over IPv6 (Annex D): the same ports of the group ff0e::181.
 */

#include <errno.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netpacket/packet.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <linux/if_ether.h>
#include <linux/net_tstamp.h>

#include "ogs-app.h"
#include "ptp.h"

#define MAX_ENGINES             8
#define PTP_ETHERTYPE           0x88F7
#define PTP_EVENT_PORT          319
#define PTP_GENERAL_PORT        320
#define PTP_V4_GROUP            "224.0.1.129"
#define PTP_V6_GROUP            "ff0e::181"

/* the message types of IEEE Std 1588-2019 table 36 */
#define MSG_SYNC                0x0
#define MSG_DELAY_REQ           0x1
#define MSG_FOLLOW_UP           0x8
#define MSG_DELAY_RESP          0x9
#define MSG_ANNOUNCE            0xB

#define HEADER_LEN              34
#define ANNOUNCE_LEN            64
#define SYNC_LEN                44
#define FOLLOW_UP_LEN           44
#define DELAY_REQ_LEN           44
#define DELAY_RESP_LEN          54
#define FLAG_TWO_STEP           0x02

static const uint8_t ptp_mac[6] = { 0x01, 0x1b, 0x19, 0x00, 0x00, 0x00 };

static struct {
    char        interface[IFNAMSIZ];
    int         domain;
    int         delay_req_interval_ms;
} cfg = { "", 0, 1000 };

/* the data of an Announce message that the best master selection compares (clause 9.3.2.5) */
typedef struct announce_s {
    uint8_t     priority1;
    uint8_t     clock_class;
    uint8_t     accuracy;
    uint16_t    variance;
    uint8_t     priority2;
    uint8_t     gm_id[8];
    uint16_t    steps;
} announce_t;

typedef struct engine_s {
    bool            used;
    uint16_t        id;
    uint8_t         transport;
    int             fd[2];              /* the event socket (the only one with Ethernet) and the general socket */
    ogs_poll_t      *poll[2];
    ogs_timer_t     *t_announce;
    int             ifindex;
    uint8_t         mac[6];
    uint8_t         port[10];           /* our port identity: the clock identity (EUI-64 of the MAC) and the port number */

    bool            has_master;
    uint8_t         master[10];
    announce_t      ann;

    bool            sync_pending;       /* a two-step Sync waits for its Follow_Up */
    uint16_t        sync_seq;
    int64_t         t2, sync_corr;
    bool            has_ms;
    int64_t         ms;                 /* the master to slave difference of the last Sync: t2 - t1 and the corrections */
    int64_t         last_delay_req;     /* the monotonic time of the last Delay_Req (ns); 0 for none yet */
    bool            delay_pending;
    uint16_t        delay_seq;
    int64_t         t3;
    bool            has_mpd;
    int64_t         mpd;                /* the mean path delay */
    int64_t         offset;
} engine_t;

static engine_t engines[MAX_ENGINES];
static bool warned_no_interface;

void upf_ptp_config_reset(void)
{
    memset(&cfg, 0, sizeof(cfg));
    cfg.delay_req_interval_ms = 1000;
    warned_no_interface = false;
}

void upf_ptp_config(const char *interface, int domain, int delay_req_interval_ms)
{
    if (interface)
        ogs_cpystrn(cfg.interface, interface, sizeof(cfg.interface));
    if (domain >= 0)
        cfg.domain = domain;
    if (delay_req_interval_ms > 0)
        cfg.delay_req_interval_ms = delay_req_interval_ms;
}

static uint16_t be16(const uint8_t *p)
{
    return (uint16_t)((p[0] << 8) | p[1]);
}

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static int64_t now_ns(clockid_t clock)
{
    struct timespec ts;

    clock_gettime(clock, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

/* A PTP timestamp (48 bits of seconds and 32 of nanoseconds) in nanoseconds */
static int64_t timestamp_ns(const uint8_t *p)
{
    int64_t sec = ((int64_t)be16(p) << 32) | be32(p + 2);

    return sec * 1000000000LL + be32(p + 6);
}

static void put_timestamp(uint8_t *p, int64_t ns)
{
    uint64_t sec = (uint64_t)(ns / 1000000000LL);
    uint32_t nsec = (uint32_t)(ns % 1000000000LL);

    p[0] = (uint8_t)(sec >> 40);
    p[1] = (uint8_t)(sec >> 32);
    p[2] = (uint8_t)(sec >> 24);
    p[3] = (uint8_t)(sec >> 16);
    p[4] = (uint8_t)(sec >> 8);
    p[5] = (uint8_t)sec;
    p[6] = (uint8_t)(nsec >> 24);
    p[7] = (uint8_t)(nsec >> 16);
    p[8] = (uint8_t)(nsec >> 8);
    p[9] = (uint8_t)nsec;
}

/* The correctionField of a header is in nanoseconds multiplied by 2^16 */
static int64_t correction_ns(const uint8_t *header)
{
    int64_t scaled = (int64_t)(((uint64_t)be32(header + 8) << 32) | be32(header + 12));

    return scaled / 65536;
}

static char *hex_id(const uint8_t *id, size_t len, char *out)
{
    size_t i;

    for (i = 0; i < len; i++)
        snprintf(out + 2 * i, 3, "%02x", id[i]);
    return out;
}

/* ---- the sockets --------------------------------------------------------------------------------------------------------- */

static int timestamping(int fd)
{
    int on = 1;

    return setsockopt(fd, SOL_SOCKET, SO_TIMESTAMPNS, &on, sizeof(on));
}

static int open_ethernet(engine_t *e)
{
    struct sockaddr_ll sll;
    struct packet_mreq mreq;
    int fd = socket(AF_PACKET, SOCK_RAW, htons(PTP_ETHERTYPE));

    if (fd < 0) {
        ogs_error("PTP instance %u: socket(AF_PACKET): %s", e->id, strerror(errno));
        return -1;
    }
    memset(&sll, 0, sizeof(sll));
    sll.sll_family = AF_PACKET;
    sll.sll_protocol = htons(PTP_ETHERTYPE);
    sll.sll_ifindex = e->ifindex;
    if (bind(fd, (struct sockaddr *)&sll, sizeof(sll)) < 0) {
        ogs_error("PTP instance %u: bind to [%s]: %s", e->id, cfg.interface, strerror(errno));
        close(fd);
        return -1;
    }
    memset(&mreq, 0, sizeof(mreq));
    mreq.mr_ifindex = e->ifindex;
    mreq.mr_type = PACKET_MR_MULTICAST;
    mreq.mr_alen = 6;
    memcpy(mreq.mr_address, ptp_mac, 6);
    if (setsockopt(fd, SOL_PACKET, PACKET_ADD_MEMBERSHIP, &mreq, sizeof(mreq)) < 0)
        ogs_warn("PTP instance %u: the PTP multicast address on [%s]: %s", e->id, cfg.interface, strerror(errno));
    timestamping(fd);
    return fd;
}

static int open_udp(engine_t *e, bool v6, int port)
{
    int fd = socket(v6 ? AF_INET6 : AF_INET, SOCK_DGRAM, 0), on = 1, off = 0, ttl = 1;

    if (fd < 0) {
        ogs_error("PTP instance %u: socket: %s", e->id, strerror(errno));
        return -1;
    }
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, cfg.interface, strlen(cfg.interface) + 1);
    if (v6) {
        struct sockaddr_in6 sa;
        struct ipv6_mreq mreq;
        unsigned ifindex = e->ifindex;

        setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &on, sizeof(on));
        memset(&sa, 0, sizeof(sa));
        sa.sin6_family = AF_INET6;
        sa.sin6_port = htons(port);
        if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
            ogs_error("PTP instance %u: bind to port %d: %s", e->id, port, strerror(errno));
            close(fd);
            return -1;
        }
        memset(&mreq, 0, sizeof(mreq));
        inet_pton(AF_INET6, PTP_V6_GROUP, &mreq.ipv6mr_multiaddr);
        mreq.ipv6mr_interface = ifindex;
        if (setsockopt(fd, IPPROTO_IPV6, IPV6_JOIN_GROUP, &mreq, sizeof(mreq)) < 0)
            ogs_warn("PTP instance %u: join of [%s] on [%s]: %s", e->id, PTP_V6_GROUP, cfg.interface, strerror(errno));
        setsockopt(fd, IPPROTO_IPV6, IPV6_MULTICAST_IF, &ifindex, sizeof(ifindex));
        setsockopt(fd, IPPROTO_IPV6, IPV6_MULTICAST_HOPS, &ttl, sizeof(ttl));
        setsockopt(fd, IPPROTO_IPV6, IPV6_MULTICAST_LOOP, &off, sizeof(off));
    } else {
        struct sockaddr_in sa;
        struct ip_mreqn mreq;

        memset(&sa, 0, sizeof(sa));
        sa.sin_family = AF_INET;
        sa.sin_port = htons(port);
        if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
            ogs_error("PTP instance %u: bind to port %d: %s", e->id, port, strerror(errno));
            close(fd);
            return -1;
        }
        memset(&mreq, 0, sizeof(mreq));
        inet_pton(AF_INET, PTP_V4_GROUP, &mreq.imr_multiaddr);
        mreq.imr_ifindex = e->ifindex;
        if (setsockopt(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq)) < 0)
            ogs_warn("PTP instance %u: join of [%s] on [%s]: %s", e->id, PTP_V4_GROUP, cfg.interface, strerror(errno));
        setsockopt(fd, IPPROTO_IP, IP_MULTICAST_IF, &mreq, sizeof(mreq));
        setsockopt(fd, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));
        setsockopt(fd, IPPROTO_IP, IP_MULTICAST_LOOP, &off, sizeof(off));
    }
    timestamping(fd);
    return fd;
}

/* ---- the messages -------------------------------------------------------------------------------------------------------- */

/* Sends the event message \p msg of the engine to the multicast address of its transport protocol */
static bool send_event(engine_t *e, const uint8_t *msg, size_t len)
{
    ssize_t n;

    if (e->transport == UPF_PTP_ETHERNET) {
        uint8_t frame[128];
        struct sockaddr_ll sll;

        /*
         * The Ethernet frames carry the Ethertype of PTP and the PTP multicast Ethernet destination MAC address.
         * Basis: 3GPP TS 23.501 V19.9.0, clause K.2.2.6.
         */
        memcpy(frame, ptp_mac, 6);
        memcpy(frame + 6, e->mac, 6);
        frame[12] = PTP_ETHERTYPE >> 8;
        frame[13] = PTP_ETHERTYPE & 0xff;
        memcpy(frame + 14, msg, len);
        memset(&sll, 0, sizeof(sll));
        sll.sll_family = AF_PACKET;
        sll.sll_ifindex = e->ifindex;
        sll.sll_halen = 6;
        memcpy(sll.sll_addr, ptp_mac, 6);
        n = sendto(e->fd[0], frame, 14 + len, 0, (struct sockaddr *)&sll, sizeof(sll));
    } else if (e->transport == UPF_PTP_UDP_IPV6) {
        struct sockaddr_in6 sa;

        memset(&sa, 0, sizeof(sa));
        sa.sin6_family = AF_INET6;
        sa.sin6_port = htons(PTP_EVENT_PORT);
        sa.sin6_scope_id = e->ifindex;
        inet_pton(AF_INET6, PTP_V6_GROUP, &sa.sin6_addr);
        n = sendto(e->fd[0], msg, len, 0, (struct sockaddr *)&sa, sizeof(sa));
    } else {
        struct sockaddr_in sa;

        memset(&sa, 0, sizeof(sa));
        sa.sin_family = AF_INET;
        sa.sin_port = htons(PTP_EVENT_PORT);
        inet_pton(AF_INET, PTP_V4_GROUP, &sa.sin_addr);
        n = sendto(e->fd[0], msg, len, 0, (struct sockaddr *)&sa, sizeof(sa));
    }
    if (n < 0) {
        ogs_warn("PTP instance %u: sending: %s", e->id, strerror(errno));
        return false;
    }
    return true;
}

static void send_delay_req(engine_t *e)
{
    uint8_t msg[DELAY_REQ_LEN];

    memset(msg, 0, sizeof(msg));
    msg[0] = MSG_DELAY_REQ;
    msg[1] = 0x02;
    msg[2] = DELAY_REQ_LEN >> 8;
    msg[3] = DELAY_REQ_LEN & 0xff;
    msg[4] = (uint8_t)cfg.domain;
    memcpy(msg + 20, e->port, 10);
    e->delay_seq++;
    msg[30] = e->delay_seq >> 8;
    msg[31] = e->delay_seq & 0xff;
    msg[32] = 1;                    /* controlField of Delay_Req */
    msg[33] = 0x7f;                 /* logMessageInterval: not used */
    e->t3 = now_ns(CLOCK_REALTIME);
    put_timestamp(msg + HEADER_LEN, e->t3);
    if (send_event(e, msg, sizeof(msg))) {
        e->delay_pending = true;
        e->last_delay_req = now_ns(CLOCK_MONOTONIC);
    }
}

/* The master of the engine goes: its timers and measures are reset, and the next Announce selects a master */
static void lose_master(engine_t *e)
{
    e->has_master = false;
    e->sync_pending = false;
    e->has_ms = false;
    e->has_mpd = false;
    e->delay_pending = false;
    e->last_delay_req = 0;
}

static void announce_timeout_cb(void *data)
{
    engine_t *e = data;

    ogs_warn("PTP instance %u: no Announce from the master for the announce receipt timeout", e->id);
    lose_master(e);
}

/* The announceReceiptTimeout of three announce intervals (clause 8.2.15.3.2), in milliseconds */
static int announce_timeout_ms(int8_t log_interval)
{
    int ms = 1000;

    if (log_interval >= 0)
        ms <<= log_interval > 8 ? 8 : log_interval;
    else
        ms >>= -log_interval > 8 ? 8 : -log_interval;
    ms *= 3;
    return ms < 300 ? 300 : ms;
}

/* The comparison of the data sets of two Announce messages (clause 9.3.4): less than zero when \p a is the better */
static int announce_compare(const announce_t *a, const announce_t *b)
{
    int c;

    if (a->priority1 != b->priority1)
        return a->priority1 < b->priority1 ? -1 : 1;
    if (a->clock_class != b->clock_class)
        return a->clock_class < b->clock_class ? -1 : 1;
    if (a->accuracy != b->accuracy)
        return a->accuracy < b->accuracy ? -1 : 1;
    if (a->variance != b->variance)
        return a->variance < b->variance ? -1 : 1;
    if (a->priority2 != b->priority2)
        return a->priority2 < b->priority2 ? -1 : 1;
    c = memcmp(a->gm_id, b->gm_id, 8);
    if (c)
        return c < 0 ? -1 : 1;
    if (a->steps != b->steps)
        return a->steps < b->steps ? -1 : 1;
    return 0;
}

static void handle_announce(engine_t *e, const uint8_t *m, size_t len)
{
    announce_t ann;
    bool from_master = e->has_master && !memcmp(m + 20, e->master, 10);
    char port_id[24], gm_id[24];

    if (len < ANNOUNCE_LEN)
        return;
    ann.priority1 = m[47];
    ann.clock_class = m[48];
    ann.accuracy = m[49];
    ann.variance = be16(m + 50);
    ann.priority2 = m[52];
    memcpy(ann.gm_id, m + 53, 8);
    ann.steps = be16(m + 61);

    /* an Announce of a master that is worse than the one that is followed does not change it */
    if (e->has_master && !from_master && announce_compare(&ann, &e->ann) >= 0)
        return;
    if (!from_master) {
        lose_master(e);
        e->has_master = true;
        memcpy(e->master, m + 20, 10);
        ogs_info("PTP instance %u: the master is the port [%s] of the grandmaster [%s]", e->id, hex_id(e->master, 10, port_id),
                hex_id(ann.gm_id, 8, gm_id));
    }
    e->ann = ann;
    ogs_timer_start(e->t_announce, ogs_time_from_msec(announce_timeout_ms((int8_t)m[33])));
}

/* Offset and mean path delay (clause 11.3) are computed and logged */
static void update_offset(engine_t *e)
{
    char id[24];

    if (!e->has_ms || !e->has_mpd)
        return;
    e->offset = e->ms - e->mpd;
    ogs_info("PTP instance %u: offsetFromMaster %lld ns, meanPathDelay %lld ns, master [%s]", e->id, (long long)e->offset,
            (long long)e->mpd, hex_id(e->master, 10, id));
}

static void sync_complete(engine_t *e, int64_t t1)
{
    e->ms = e->t2 - t1 - e->sync_corr;
    e->has_ms = true;
    e->sync_pending = false;
    if (e->has_mpd) {
        e->offset = e->ms - e->mpd;
        ogs_debug("PTP instance %u: offsetFromMaster %lld ns", e->id, (long long)e->offset);
    }
    /* a Delay_Req goes when the interval since the last one is over */
    if (!e->last_delay_req || now_ns(CLOCK_MONOTONIC) - e->last_delay_req >= (int64_t)cfg.delay_req_interval_ms * 1000000LL)
        send_delay_req(e);
}

static void handle_message(engine_t *e, const uint8_t *m, size_t len, int64_t rx_ns)
{
    int type;

    if (len < HEADER_LEN || (m[1] & 0x0f) != 2 || be16(m + 2) > len || m[4] != cfg.domain)
        return;
    if (!memcmp(m + 20, e->port, 10))
        return;                     /* what this port sent */
    type = m[0] & 0x0f;

    if (type == MSG_ANNOUNCE) {
        handle_announce(e, m, len);
        return;
    }
    if (!e->has_master || memcmp(m + 20, e->master, 10))
        return;                     /* only the master selected is followed */

    switch (type) {
    case MSG_SYNC:
        if (len < SYNC_LEN)
            return;
        e->t2 = rx_ns;
        e->sync_corr = correction_ns(m);
        e->sync_seq = be16(m + 30);
        if (m[6] & FLAG_TWO_STEP) {
            e->sync_pending = true;
        } else {
            sync_complete(e, timestamp_ns(m + HEADER_LEN));
        }
        break;

    case MSG_FOLLOW_UP:
        if (len < FOLLOW_UP_LEN || !e->sync_pending || be16(m + 30) != e->sync_seq)
            return;
        e->sync_corr += correction_ns(m);
        sync_complete(e, timestamp_ns(m + HEADER_LEN));
        break;

    case MSG_DELAY_RESP:
        if (len < DELAY_RESP_LEN || !e->delay_pending || be16(m + 30) != e->delay_seq || memcmp(m + 44, e->port, 10))
            return;
        e->delay_pending = false;
        if (e->has_ms) {
            int64_t t4 = timestamp_ns(m + HEADER_LEN) - correction_ns(m);
            int64_t sm = t4 - e->t3;

            e->mpd = (e->ms + sm) / 2;
            e->has_mpd = true;
            update_offset(e);
        }
        break;

    default:
        break;
    }
}

static void recv_cb(short when, ogs_socket_t fd, void *data)
{
    engine_t *e = data;
    uint8_t buf[1600], control[256];
    struct iovec iov;
    struct msghdr mh;
    struct sockaddr_storage from;
    struct cmsghdr *cm;
    ssize_t n;
    int64_t rx_ns = 0;
    size_t off = 0;
    bool stamped = false;

    iov.iov_base = buf;
    iov.iov_len = sizeof(buf);
    memset(&mh, 0, sizeof(mh));
    mh.msg_name = &from;
    mh.msg_namelen = sizeof(from);
    mh.msg_iov = &iov;
    mh.msg_iovlen = 1;
    mh.msg_control = control;
    mh.msg_controllen = sizeof(control);
    n = recvmsg(fd, &mh, MSG_DONTWAIT);
    if (n <= 0)
        return;
    for (cm = CMSG_FIRSTHDR(&mh); cm; cm = CMSG_NXTHDR(&mh, cm)) {
        if (cm->cmsg_level == SOL_SOCKET && cm->cmsg_type == SCM_TIMESTAMPNS) {
            struct timespec ts;

            memcpy(&ts, CMSG_DATA(cm), sizeof(ts));
            rx_ns = (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
            stamped = true;
        }
    }
    if (!stamped)
        rx_ns = now_ns(CLOCK_REALTIME);

    if (e->transport == UPF_PTP_ETHERNET) {
        struct sockaddr_ll *sll = (struct sockaddr_ll *)&from;
        uint16_t ethertype;

        if (sll->sll_pkttype == PACKET_OUTGOING || n < 14)
            return;
        ethertype = be16(buf + 12);
        off = 14;
        if (ethertype == ETH_P_8021Q && n >= 18) {
            ethertype = be16(buf + 16);
            off = 18;
        }
        if (ethertype != PTP_ETHERTYPE)
            return;
    }
    handle_message(e, buf + off, (size_t)n - off, rx_ns);
}

/* ---- the engines --------------------------------------------------------------------------------------------------------- */

static void engine_stop(engine_t *e)
{
    int i;

    if (!e->used)
        return;
    for (i = 0; i < 2; i++) {
        if (e->poll[i])
            ogs_pollset_remove(e->poll[i]);
        if (e->fd[i] >= 0)
            close(e->fd[i]);
    }
    if (e->t_announce)
        ogs_timer_delete(e->t_announce);
    memset(e, 0, sizeof(*e));
}

static bool engine_start(engine_t *e, uint16_t id, uint8_t transport)
{
    struct ifreq ifr;
    int s;
    int sockets = transport == UPF_PTP_ETHERNET ? 1 : 2, i;

    memset(e, 0, sizeof(*e));
    e->id = id;
    e->transport = transport;
    e->fd[0] = e->fd[1] = -1;
    e->ifindex = if_nametoindex(cfg.interface);
    if (!e->ifindex) {
        ogs_error("PTP instance %u: no device [%s]", id, cfg.interface);
        return false;
    }

    /* the clock identity is the EUI-64 of the MAC address of the device (IEEE Std 1588-2019 clause 7.5.2.2.2), the port number 1 */
    s = socket(AF_INET, SOCK_DGRAM, 0);
    memset(&ifr, 0, sizeof(ifr));
    ogs_cpystrn(ifr.ifr_name, cfg.interface, sizeof(ifr.ifr_name));
    if (s < 0 || ioctl(s, SIOCGIFHWADDR, &ifr) < 0) {
        ogs_error("PTP instance %u: the MAC address of [%s]: %s", id, cfg.interface, strerror(errno));
        if (s >= 0)
            close(s);
        return false;
    }
    close(s);
    memcpy(e->mac, ifr.ifr_hwaddr.sa_data, 6);
    memcpy(e->port, e->mac, 3);
    e->port[3] = 0xff;
    e->port[4] = 0xfe;
    memcpy(e->port + 5, e->mac + 3, 3);
    e->port[8] = 0;
    e->port[9] = 1;

    if (transport == UPF_PTP_ETHERNET) {
        e->fd[0] = open_ethernet(e);
    } else {
        bool v6 = transport == UPF_PTP_UDP_IPV6;

        e->fd[0] = open_udp(e, v6, PTP_EVENT_PORT);
        e->fd[1] = open_udp(e, v6, PTP_GENERAL_PORT);
        if (e->fd[1] < 0) {
            close(e->fd[0]);
            e->fd[0] = -1;
        }
    }
    if (e->fd[0] < 0)
        return false;

    e->t_announce = ogs_timer_add(ogs_app()->timer_mgr, announce_timeout_cb, e);
    ogs_assert(e->t_announce);
    e->used = true;
    for (i = 0; i < sockets; i++) {
        e->poll[i] = ogs_pollset_add(ogs_app()->pollset, OGS_POLLIN, e->fd[i], recv_cb, e);
        ogs_assert(e->poll[i]);
    }
    return true;
}

/*
 * The PTP instance is configured to use one of the transport protocols; it runs on the PTP port of the NW-TT with that one.
 * Basis: 3GPP TS 23.501 V19.9.0, clause K.2.2.6.
 */
void upf_ptp_instance(uint16_t id, uint8_t transport)
{
    engine_t *e = NULL;
    int i;

    if (!cfg.interface[0]) {
        if (!warned_no_interface)
            ogs_warn("upf.nw_tt.ptp.interface is not set: the PTP instances of the NW-TT have no PTP port to run on");
        warned_no_interface = true;
        return;
    }
    for (i = 0; i < MAX_ENGINES; i++)
        if (engines[i].used && engines[i].id == id)
            e = &engines[i];
    if (e && e->transport == transport)
        return;
    if (e) {
        engine_stop(e);
    } else {
        for (i = 0; i < MAX_ENGINES; i++)
            if (!engines[i].used) {
                e = &engines[i];
                break;
            }
    }
    if (!e) {
        ogs_error("PTP instance %u: no room for another PTP instance", id);
        return;
    }
    if (!engine_start(e, id, transport)) {
        engine_stop(e);
        return;
    }
    ogs_info("PTP instance %u runs on [%s] with the transport type %u", id, cfg.interface, transport);
}

void upf_ptp_close(void)
{
    int i;

    for (i = 0; i < MAX_ENGINES; i++)
        engine_stop(&engines[i]);
}
