/*
 * 5G-MAG Reference Tools
 *
 * This file is part of Open5GS.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/*
 * The IGMP and MLD messages that the UPF reads and sends, and the multicast router that it is for a PDU session (RFC 2236,
 * RFC 9776, RFC 2710 and RFC 4604, which clause 5.25 of TS 29.244 V19.6.0 names, and RFC 3810 for MLDv2). The time is that of the test.
 */

#include "context.h"
#include "group-router.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

/* === The messages of the UE =========================================== */

static uint16_t checksum(const uint8_t *p, size_t len, uint32_t sum)
{
    size_t i;

    for (i = 0; i < len; i++)
        sum += i & 1 ? p[i] : p[i] << 8;
    while (sum >> 16)
        sum = (sum & 0xffff) + (sum >> 16);
    return ~sum;
}

static void put16(uint8_t *p, uint16_t value)
{
    p[0] = value >> 8;
    p[1] = value;
}

static void put_addr(uint8_t *p, int family, const char *addr)
{
    ogs_assert(inet_pton(family, addr, p) == 1);
}

static uint32_t pseudo_header(const uint8_t *ip6, size_t len)
{
    return (uint16_t)~checksum(ip6 + 8, 32, 0) + len + IPPROTO_ICMPV6;
}

/* The IP packet of \p len octets of IGMP or MLD that are at the end of \p packet's headers; returns its length */
static size_t with_headers(uint8_t *packet, int family, size_t len)
{
    if (family == AF_INET) {
        uint8_t *igmp = packet + 24;

        put16(igmp + 2, 0);
        put16(igmp + 2, checksum(igmp, len, 0));
        memset(packet, 0, 24);
        packet[0] = 0x46;
        put16(packet + 2, 24 + len);
        packet[8] = 1;
        packet[9] = IPPROTO_IGMP;
        put_addr(packet + 12, AF_INET, "10.45.0.2");
        put_addr(packet + 16, AF_INET, "224.0.0.22");
        packet[20] = 0x94;
        packet[21] = 4;
        put16(packet + 10, checksum(packet, 24, 0));
        return 24 + len;
    } else {
        uint8_t *icmp = packet + 48;
        static const uint8_t hop_by_hop[8] = { IPPROTO_ICMPV6, 0, 5, 2, 0, 0, 1, 0 };

        memset(packet, 0, 48);
        packet[0] = 0x60;
        put16(packet + 4, 8 + len);
        packet[7] = 1;
        put_addr(packet + 8, AF_INET6, "fe80::2");
        put_addr(packet + 24, AF_INET6, "ff02::16");
        memcpy(packet + 40, hop_by_hop, 8);
        put16(icmp + 2, 0);
        put16(icmp + 2, checksum(icmp, len, pseudo_header(packet, len)));
        return 48 + len;
    }
}

static uint8_t *payload_of(uint8_t *packet, int family)
{
    return packet + (family == AF_INET ? 24 : 48);
}

static int len_of(int family)
{
    return family == AF_INET ? 4 : 16;
}

/* A message of an IGMPv2 or MLDv1 host */
static size_t old_message(uint8_t *packet, uint8_t type, int family, const char *group)
{
    uint8_t *p = payload_of(packet, family);
    size_t len = family == AF_INET ? 8 : 24;

    memset(p, 0, len);
    p[0] = type;
    put_addr(p + len - len_of(family), family, group);
    return with_headers(packet, family, len);
}

/* Adds a record of an IGMPv3 or MLDv2 report; \p sources are "S1 S2" */
static size_t add_record(uint8_t *p, int family, uint8_t type, const char *group, const char *sources)
{
    char copy[2000], *saveptr = NULL, *source = NULL;
    int num = 0;

    p[0] = type;
    p[1] = 0;
    put_addr(p + 4, family, group);
    ogs_cpystrn(copy, sources, sizeof(copy));
    for (source = ogs_strtok_r(copy, " ", &saveptr); source; source = ogs_strtok_r(NULL, " ", &saveptr))
        put_addr(p + 4 + ++num * len_of(family), family, source);
    put16(p + 2, num);
    return 4 + (1 + num) * len_of(family);
}

static size_t report(uint8_t *packet, int family, uint8_t type, const char *group, const char *sources)
{
    uint8_t *p = payload_of(packet, family);
    size_t len = 8;

    memset(p, 0, 8);
    p[0] = family == AF_INET ? 0x22 : 143;
    p[7] = 1;
    len += add_record(p + len, family, type, group, sources);
    return with_headers(packet, family, len);
}

/* === What is read ===================================================== */

/* The packet is in a buffer of its own size, for the tools that find reads out of it */
static int parse(const uint8_t *packet, size_t len, int *num)
{
    uint8_t *copy = malloc(len ? len : 1);
    upf_group_message_t message;
    upf_group_record_t record;
    int rv;

    ogs_assert(copy);
    memcpy(copy, packet, len);
    *num = 0;
    rv = upf_igmp_mld_parse(&message, copy, len);
    while (rv == OGS_OK && upf_igmp_mld_next(&message, &record)) {
        CHECK(record.group >= copy && record.group < copy + len);
        CHECK(!record.num_of_source || record.source + record.num_of_source * len_of(message.family) <= copy + len);
        (*num)++;
    }
    free(copy);
    return rv;
}

static bool is_refused(const uint8_t *packet, size_t len)
{
    int num;

    return parse(packet, len, &num) != OGS_OK || num == 0;
}

static void fix_ipv4_checksum(uint8_t *packet)
{
    put16(packet + 10, 0);
    put16(packet + 10, checksum(packet, 24, 0));
}

static void test_igmp_messages(void)
{
    uint8_t packet[2000], good[2000];
    size_t len, i, record_len;
    int num;

    len = old_message(packet, 0x16, AF_INET, "239.1.1.1");
    CHECK(upf_igmp_mld_is(packet, len));
    CHECK(parse(packet, len, &num) == OGS_OK && num == 1);
    len = old_message(packet, 0x17, AF_INET, "239.1.1.1");
    CHECK(parse(packet, len, &num) == OGS_OK && num == 1);
    /* an IGMPv1 report, a query and an unknown type */
    len = old_message(packet, 0x12, AF_INET, "239.1.1.1");
    CHECK(is_refused(packet, len));
    len = old_message(packet, 0x11, AF_INET, "239.1.1.1");
    CHECK(is_refused(packet, len));

    /* two records, of which the second one has auxiliary data and one source */
    memset(payload_of(packet, AF_INET), 0, 8);
    payload_of(packet, AF_INET)[0] = 0x22;
    payload_of(packet, AF_INET)[7] = 2;
    record_len = 8 + add_record(payload_of(packet, AF_INET) + 8, AF_INET, UPF_GROUP_IS_EX, "239.1.1.1", "");
    record_len += add_record(payload_of(packet, AF_INET) + record_len, AF_INET, UPF_GROUP_IS_IN, "232.1.1.1", "192.0.2.1");
    payload_of(packet, AF_INET)[17] = 2;
    memset(payload_of(packet, AF_INET) + record_len, 0xee, 8);
    len = with_headers(packet, AF_INET, record_len + 8);
    CHECK(parse(packet, len, &num) == OGS_OK && num == 2);
    /* more records, sources or auxiliary data than there are octets */
    memcpy(good, packet, len);
    payload_of(packet, AF_INET)[7] = 3;
    with_headers(packet, AF_INET, record_len + 8);
    CHECK(parse(packet, len, &num) == OGS_OK && num == 2);
    payload_of(packet, AF_INET)[7] = 2;
    payload_of(packet, AF_INET)[18] = 0xff;
    with_headers(packet, AF_INET, record_len + 8);
    CHECK(parse(packet, len, &num) == OGS_OK && num == 1);
    memcpy(packet, good, len);
    payload_of(packet, AF_INET)[17] = 0xff;
    with_headers(packet, AF_INET, record_len + 8);
    CHECK(parse(packet, len, &num) == OGS_OK && num == 1);

    /* cut anywhere, it is not valid */
    for (i = 0; i < len; i++)
        CHECK(is_refused(good, i));

    memcpy(packet, good, len);
    packet[len - 1] ^= 1;
    CHECK(is_refused(packet, len));                 /* the checksum of the message */
    memcpy(packet, good, len);
    packet[12] ^= 1;
    CHECK(is_refused(packet, len));                 /* that of the header */
    memcpy(packet, good, len);
    packet[8] = 2;
    fix_ipv4_checksum(packet);
    CHECK(is_refused(packet, len));                 /* a TTL of more than a hop */
    memcpy(packet, good, len);
    packet[6] = 0x20;
    fix_ipv4_checksum(packet);
    CHECK(is_refused(packet, len));                 /* a fragment */
    memcpy(packet, good, len);
    packet[0] = 0x4f;
    CHECK(is_refused(packet, 40));                  /* a header longer than the packet */

    /* groups that no router forwards, and one that is not multicast */
    CHECK(is_refused(packet, old_message(packet, 0x16, AF_INET, "224.0.0.251")));
    CHECK(is_refused(packet, old_message(packet, 0x16, AF_INET, "192.0.2.1")));
    CHECK(is_refused(packet, report(packet, AF_INET, 7, "239.1.1.1", "192.0.2.1")));
    /* RFC 4604: in 232.0.0.0/8, neither the reports of IGMPv2 nor the EXCLUDE mode */
    CHECK(is_refused(packet, old_message(packet, 0x16, AF_INET, "232.1.1.1")));
    CHECK(is_refused(packet, old_message(packet, 0x17, AF_INET, "232.1.1.1")));
    CHECK(is_refused(packet, report(packet, AF_INET, UPF_GROUP_IS_EX, "232.1.1.1", "")));
    CHECK(is_refused(packet, report(packet, AF_INET, UPF_GROUP_TO_EX, "232.1.1.1", "")));
    CHECK(!is_refused(packet, report(packet, AF_INET, UPF_GROUP_ALLOW, "232.1.1.1", "192.0.2.1")));

    /* not IGMP */
    len = report(packet, AF_INET, UPF_GROUP_ALLOW, "232.1.1.1", "192.0.2.1");
    packet[9] = IPPROTO_UDP;
    CHECK(!upf_igmp_mld_is(packet, len));
}

static void test_mld_messages(void)
{
    uint8_t packet[2000], good[2000];
    size_t len, i;
    int num;

    len = old_message(packet, 131, AF_INET6, "ff1e::1");
    CHECK(upf_igmp_mld_is(packet, len));
    CHECK(parse(packet, len, &num) == OGS_OK && num == 1);
    len = old_message(packet, 132, AF_INET6, "ff1e::1");
    CHECK(parse(packet, len, &num) == OGS_OK && num == 1);
    CHECK(is_refused(packet, old_message(packet, 130, AF_INET6, "ff1e::1")));

    len = report(good, AF_INET6, UPF_GROUP_IS_IN, "ff3e::1", "2001:db8::1 2001:db8::2");
    CHECK(parse(good, len, &num) == OGS_OK && num == 1);
    for (i = 0; i < len; i++)
        CHECK(is_refused(good, i));

    memcpy(packet, good, len);
    packet[len - 1] ^= 1;
    CHECK(is_refused(packet, len));                 /* the checksum */
    memcpy(packet, good, len);
    packet[7] = 2;
    CHECK(is_refused(packet, len));                 /* the Hop Limit */
    memcpy(packet, good, len);
    memset(packet + 42, 0, 6);                      /* Pad1 options instead of the Router Alert */
    CHECK(is_refused(packet, len));
    memcpy(packet, good, len);
    packet[43] = 200;                               /* an option that is longer than its header */
    CHECK(is_refused(packet, len) && !upf_igmp_mld_is(packet, len));
    memcpy(packet, good, len);
    packet[41] = 200;                               /* a header that is longer than the packet */
    CHECK(is_refused(packet, len) && !upf_igmp_mld_is(packet, len));
    memcpy(packet, good, len);
    put_addr(packet + 8, AF_INET6, "2001:db8::2");  /* not a link-local source */
    put16(packet + 50, 0);
    put16(packet + 50, checksum(packet + 48, len - 48, pseudo_header(packet, len - 48)));
    CHECK(is_refused(packet, len));

    /* the scopes of the node and of the link, and source specific multicast */
    CHECK(is_refused(packet, old_message(packet, 131, AF_INET6, "ff02::fb")));
    CHECK(is_refused(packet, old_message(packet, 131, AF_INET6, "ff01::1")));
    CHECK(is_refused(packet, old_message(packet, 131, AF_INET6, "ff3e::1")));
    CHECK(is_refused(packet, report(packet, AF_INET6, UPF_GROUP_TO_EX, "ff3e::1", "")));

    /* a Router Solicitation is not of MLD */
    len = old_message(packet, 133, AF_INET6, "ff1e::1");
    CHECK(!upf_igmp_mld_is(packet, len));
}

/* === What is sent ===================================================== */

static void test_queries(void)
{
    uint8_t packet[UPF_GROUP_QUERY_MAX_LEN], router[16], group[16], source[32];
    upf_group_query_t query;
    size_t len;

    memset(&query, 0, sizeof(query));
    query.family = AF_INET;
    put_addr(router, AF_INET, "10.45.0.1");
    query.from = router;
    query.robustness = 2;
    query.interval = 125;
    query.max_response = 10000;
    len = upf_igmp_mld_build_query(packet, sizeof(packet), &query);
    CHECK(len == 36);
    CHECK(packet[0] == 0x46 && packet[1] == 0xc0 && packet[3] == 36 && packet[8] == 1 && packet[9] == IPPROTO_IGMP);
    CHECK(!memcmp(packet + 12, "\x0a\x2d\x00\x01\xe0\x00\x00\x01\x94\x04\x00\x00", 12));
    CHECK(checksum(packet, 24, 0) == 0 && checksum(packet + 24, 12, 0) == 0);
    CHECK(packet[24] == 0x11 && packet[25] == 100 && !memcmp(packet + 28, "\0\0\0\0\x02\x7d\0\0", 8));

    /* a Group-and-Source Specific Query with the S flag, and values that need the floating point codes */
    put_addr(group, AF_INET, "239.1.1.1");
    put_addr(source, AF_INET, "192.0.2.1");
    put_addr(source + 4, AF_INET, "192.0.2.2");
    query.group = group;
    query.source = source;
    query.num_of_source = 2;
    query.suppress = true;
    query.interval = 31744;
    query.max_response = 12800;
    len = upf_igmp_mld_build_query(packet, sizeof(packet), &query);
    CHECK(len == 44);
    CHECK(!memcmp(packet + 16, group, 4) && !memcmp(packet + 28, group, 4));
    CHECK(packet[25] == 0x80 && packet[32] == 0x0a && packet[33] == 0xff && packet[35] == 2);
    CHECK(!memcmp(packet + 36, source, 8) && checksum(packet + 24, 20, 0) == 0);

    memset(&query, 0, sizeof(query));
    query.family = AF_INET6;
    put_addr(router, AF_INET6, "fe80::1");
    query.from = router;
    query.robustness = 2;
    query.interval = 125;
    query.max_response = 10000;
    len = upf_igmp_mld_build_query(packet, sizeof(packet), &query);
    CHECK(len == 76);
    CHECK(packet[5] == 36 && packet[6] == IPPROTO_HOPOPTS && packet[7] == 1 && packet[42] == 5 && packet[43] == 2);
    CHECK(packet[24] == 0xff && packet[25] == 0x02 && packet[39] == 1);
    CHECK(packet[48] == 130 && packet[52] == 0x27 && packet[53] == 0x10 && packet[72] == 0x02 && packet[73] == 125);
    CHECK(checksum(packet + 48, 28, pseudo_header(packet, 28)) == 0);
    put_addr(group, AF_INET6, "ff1e::1");
    query.group = group;
    query.max_response = 32768;
    upf_igmp_mld_build_query(packet, sizeof(packet), &query);
    CHECK(!memcmp(packet + 24, group, 16) && !memcmp(packet + 56, group, 16) && packet[52] == 0x80 && packet[53] == 0);
    CHECK(checksum(packet + 48, 28, pseudo_header(packet, 28)) == 0);
}

/* === The router ======================================================= */

static upf_group_router_config_t config;
static upf_group_router_t router;
static ogs_time_t now;
static char events[4000];
static const char *denied_group, *denied_source;    /* what the UE may not have */
static bool any_source_denied;

static void add_event(const char *format, ...)
{
    size_t len = strlen(events);
    va_list ap;

    va_start(ap, format);
    vsnprintf(events + len, sizeof(events) - len, format, ap);
    va_end(ap);
}

static void add_sources(int num, const uint8_t *source)
{
    int i;

    for (i = 0; i < num; i++)       /* the last octet tells them apart */
        add_event("%s%d", i ? "," : "", source[(i + 1) * len_of(router.family) - 1]);
}

static bool is_addr(const uint8_t *addr, const char *text)
{
    uint8_t other[16];

    if (!text)
        return false;
    put_addr(other, router.family, text);
    return !memcmp(addr, other, len_of(router.family));
}

static bool is_allowed(void *data, int family, const uint8_t *group, const uint8_t *source)
{
    CHECK(family == router.family);
    if (is_addr(group, denied_group))
        return false;
    return source ? !is_addr(source, denied_source) : !any_source_denied;
}

/* "+1 *" is a join of the group whose last octet is 1, "-1 7,8" a leave of two of its sources */
static void changed(void *data, upf_group_t *group, bool join, bool any, int num_of_source, const uint8_t *source)
{
    add_event("%s%d ", join ? "+" : "-", group->addr[len_of(router.family) - 1]);
    if (any)
        add_event("*%s", num_of_source ? "," : "");
    add_sources(num_of_source, source);
    add_event("; ");
}

static void removed(void *data, upf_group_t *group)
{
    add_event("x%d; ", group->addr[len_of(router.family) - 1]);
}

/* "?" is a General Query, "?1" one of a group, "?1 7" one of a source; with the S flag, "?S1" */
static void send_query(void *data, upf_group_query_t *query)
{
    add_event("?");
    if (query->group)
        add_event("%s%d%s", query->suppress ? "S" : "", query->group[len_of(router.family) - 1], query->num_of_source ? " " : "");
    add_sources(query->num_of_source, query->source);
    add_event("; ");
}

static const upf_group_router_ops_t ops = { is_allowed, changed, removed, send_query };

/* What happened since the last call is \p expected */
#define EVENTS(expected) do { \
    CHECK(!strcmp(events, expected)); \
    if (strcmp(events, expected)) \
        fprintf(stderr, "     '%s' instead of '%s'\n", events, expected); \
    events[0] = 0; \
} while (0)

static void start(int family)
{
    config.robustness = 2;
    config.query_interval = 125;
    config.query_response_interval = 10000;
    config.last_member_query_interval = 1000;
    config.max_group = 3;
    config.max_source = 4;
    denied_group = denied_source = NULL;
    any_source_denied = false;
    now = ogs_time_from_sec(1000);
    events[0] = 0;
    upf_group_router_init(&router, family, &config, &ops, NULL, now);
    upf_group_router_run(&router, now);
    EVENTS("?; ");
    /* no more General Queries than those that a test waits for */
    router.next_general_query = now + ogs_time_from_sec(100000);
}

/* The time goes on, with the router called when it asks to be */
static void wait_ms(int64_t ms)
{
    ogs_time_t end = now + ogs_time_from_msec(ms), due = upf_group_router_run(&router, now);

    while (due <= end) {
        CHECK(due > now);
        now = due;
        due = upf_group_router_run(&router, now);
    }
    now = end;
}

static void receive(size_t len, const uint8_t *packet)
{
    upf_group_message_t message;

    CHECK(upf_igmp_mld_parse(&message, packet, len) == OGS_OK);
    upf_group_router_receive(&router, &message, now);
}

static void receive_old(uint8_t type, const char *group)
{
    uint8_t packet[2000];

    receive(old_message(packet, type, router.family, group), packet);
}

static void receive_report(uint8_t type, const char *group, const char *sources)
{
    uint8_t packet[2000];

    receive(report(packet, router.family, type, group, sources), packet);
}

static bool wants(const char *group, const char *source)
{
    uint8_t g[16], s[16];
    upf_group_t *found = NULL;

    put_addr(g, router.family, group);
    put_addr(s, router.family, source);
    found = upf_group_router_find(&router, g);
    return found && upf_group_wants(found, s);
}

#define G1 "239.1.1.1"
#define G2 "239.1.1.2"

static void test_igmp_v2(void)
{
    start(AF_INET);
    receive_old(0x16, G1);
    EVENTS("+1 *; ");
    CHECK(wants(G1, "10.0.0.7") && !wants(G2, "10.0.0.7"));
    receive_old(0x16, G1);
    EVENTS("");
    /* the leave is asked about twice, with a second between, and is done after the Last Member Query Time */
    receive_old(0x17, G1);
    EVENTS("?1; ");
    wait_ms(999);
    EVENTS("");
    wait_ms(1);
    EVENTS("?1; ");
    CHECK(wants(G1, "10.0.0.7"));
    wait_ms(999);
    EVENTS("");
    wait_ms(1);
    EVENTS("-1 *; x1; ");
    CHECK(!wants(G1, "10.0.0.7"));
    CHECK(router.num_of_group == 0);

    /* another host behind the UE goes on with the group; the query left has the S flag */
    receive_old(0x16, G1);
    receive_old(0x17, G1);
    receive_old(0x17, G1);
    EVENTS("+1 *; ?1; ");
    receive_old(0x16, G1);
    wait_ms(5000);
    EVENTS("?S1; ");

    /* without an answer the membership ends after the Group Membership Interval: 2 * 125 s + 2 * 10 s */
    wait_ms(265000 - 1);
    EVENTS("");
    wait_ms(1);
    EVENTS("-1 *; x1; ");
    upf_group_router_final(&router);
    EVENTS("");
}

static void test_igmp_v3_include(void)
{
    start(AF_INET);
    receive_report(UPF_GROUP_ALLOW, "232.1.1.1", "10.0.0.7 10.0.0.8");
    EVENTS("+1 7,8; ");
    CHECK(wants("232.1.1.1", "10.0.0.7") && !wants("232.1.1.1", "10.0.0.9"));
    receive_report(UPF_GROUP_IS_IN, "232.1.1.1", "10.0.0.8 10.0.0.9");
    EVENTS("+1 9; ");
    receive_report(UPF_GROUP_BLOCK, "232.1.1.1", "10.0.0.7 10.0.0.6");
    EVENTS("?1 7; ");
    receive_report(UPF_GROUP_BLOCK, "232.1.1.1", "10.0.0.7");
    EVENTS("");
    wait_ms(2000);
    EVENTS("?1 7; -1 7; ");
    /* TO_IN: the sources that it does not have are asked about */
    receive_report(UPF_GROUP_TO_IN, "232.1.1.1", "10.0.0.8");
    EVENTS("?1 9; ");
    /* one of them is still wanted */
    receive_report(UPF_GROUP_IS_IN, "232.1.1.1", "10.0.0.9");
    wait_ms(2000);
    EVENTS("?S1 9; ");
    receive_report(UPF_GROUP_TO_IN, "232.1.1.1", "");
    EVENTS("?1 8,9; ");
    wait_ms(2000);
    EVENTS("?1 8,9; -1 8,9; x1; ");
    /* a source ends with its timer */
    receive_report(UPF_GROUP_IS_IN, "232.1.1.1", "10.0.0.7");
    wait_ms(100000);
    receive_report(UPF_GROUP_IS_IN, "232.1.1.1", "10.0.0.8");
    EVENTS("+1 7; +1 8; ");
    wait_ms(170000);
    EVENTS("-1 7; ");
    upf_group_router_final(&router);
    EVENTS("-1 8; x1; ");
    /* a leave of what was not joined makes nothing */
    receive_report(UPF_GROUP_TO_IN, G1, "");
    receive_report(UPF_GROUP_BLOCK, G1, "10.0.0.7");
    EVENTS("");
    CHECK(router.num_of_group == 0);
}

static void test_igmp_v3_exclude(void)
{
    start(AF_INET);
    receive_report(UPF_GROUP_TO_EX, G1, "10.0.0.3");
    EVENTS("+1 *; ");
    CHECK(wants(G1, "10.0.0.7") && !wants(G1, "10.0.0.3"));
    /* EXCLUDE (X,Y) and BLOCK (A): 4 is asked about, and then is not to be forwarded */
    receive_report(UPF_GROUP_BLOCK, G1, "10.0.0.3 10.0.0.4");
    EVENTS("?1 4; ");
    CHECK(wants(G1, "10.0.0.4"));
    wait_ms(2000);
    EVENTS("?1 4; ");
    CHECK(!wants(G1, "10.0.0.4"));
    receive_report(UPF_GROUP_ALLOW, G1, "10.0.0.4");
    CHECK(wants(G1, "10.0.0.4") && !wants(G1, "10.0.0.3"));
    /* EXCLUDE (X,Y) and IS_EX (A): X-A and Y-A go */
    receive_report(UPF_GROUP_IS_EX, G1, "10.0.0.5");
    CHECK(wants(G1, "10.0.0.3") && wants(G1, "10.0.0.5"));
    EVENTS("");
    /* EXCLUDE to INCLUDE: the group and the sources that are not in the record are asked about, and the sources with a timer stay */
    receive_report(UPF_GROUP_TO_IN, G1, "10.0.0.6");
    EVENTS("?1; ?1 5; ");
    wait_ms(2000);
    EVENTS("?1; ?1 5; +1 6; -1 *; ");
    CHECK(wants(G1, "10.0.0.6") && !wants(G1, "10.0.0.5"));
    /* INCLUDE to EXCLUDE: the new flow is there before the old one goes */
    receive_report(UPF_GROUP_TO_EX, G1, "10.0.0.6 10.0.0.9");
    EVENTS("?1 6; +1 *; -1 6; ");
    CHECK(wants(G1, "10.0.0.6") && !wants(G1, "10.0.0.9"));
    upf_group_router_final(&router);
    EVENTS("-1 *; x1; ");

    /* RFC 9776 clause 7.3.2: with an IGMPv2 host in the group, there are no source specific leaves, until it is no longer present */
    receive_old(0x16, G1);
    receive_report(UPF_GROUP_BLOCK, G1, "10.0.0.4");
    receive_report(UPF_GROUP_TO_EX, G1, "10.0.0.4");
    EVENTS("+1 *; ");
    CHECK(wants(G1, "10.0.0.4"));
    wait_ms(260000);
    receive_report(UPF_GROUP_TO_EX, G1, "10.0.0.4");
    EVENTS("?1 4; ");
    upf_group_router_final(&router);
}

static void test_mld(void)
{
    start(AF_INET6);
    receive_old(131, "ff1e::1");
    receive_report(UPF_GROUP_ALLOW, "ff3e::2", "2001:db8::7");
    EVENTS("+1 *; +2 7; ");
    CHECK(wants("ff1e::1", "2001:db8::9") && wants("ff3e::2", "2001:db8::7") && !wants("ff3e::2", "2001:db8::9"));
    receive_old(132, "ff1e::1");
    wait_ms(2000);
    EVENTS("?1; ?1; -1 *; x1; ");
    /* the Multicast Address Listening Interval of RFC 3810: 2 * 125 s + 10 s */
    wait_ms(258000 - 1);
    EVENTS("");
    wait_ms(1);
    EVENTS("-2 7; x2; ");
}

static void test_general_queries(void)
{
    start(AF_INET);
    upf_group_router_init(&router, AF_INET, &config, &ops, NULL, now);
    wait_ms(0);
    EVENTS("?; ");
    wait_ms(31250 - 1);
    EVENTS("");
    wait_ms(1);
    EVENTS("?; ");
    wait_ms(125000 - 1);
    EVENTS("");
    wait_ms(1);
    EVENTS("?; ");
    wait_ms(125000);
    EVENTS("?; ");
}

static void test_access_control(void)
{
    start(AF_INET);
    denied_group = G2;
    denied_source = "10.0.0.8";
    receive_old(0x16, G2);
    receive_report(UPF_GROUP_ALLOW, G2, "10.0.0.7");
    receive_report(UPF_GROUP_ALLOW, G1, "10.0.0.8");
    EVENTS("");
    CHECK(router.num_of_group == 0);
    receive_report(UPF_GROUP_ALLOW, G1, "10.0.0.7 10.0.0.8");
    EVENTS("+1 7; ");

    /* any source is asked for, and only some are allowed */
    any_source_denied = true;
    receive_old(0x16, G1);
    receive_report(UPF_GROUP_TO_EX, G1, "");
    EVENTS("");

    /* what is no longer allowed goes at once, and the UE is asked for what it wants */
    any_source_denied = false;
    receive_old(0x16, G1);
    receive_report(UPF_GROUP_ALLOW, "239.1.1.3", "10.0.0.7 10.0.0.9");
    EVENTS("+1 *; -1 7; +3 7,9; ");
    denied_group = G1;
    denied_source = "10.0.0.9";
    upf_group_router_policy_changed(&router, now);
    EVENTS("-1 *; x1; -3 9; ");
    wait_ms(0);
    EVENTS("?; ");
    CHECK(!wants(G1, "10.0.0.7") && wants("239.1.1.3", "10.0.0.7"));
    upf_group_router_final(&router);
    EVENTS("-3 7; x3; ");

    /* the EXCLUDE mode is no longer allowed: the sources that were asked for stay */
    start(AF_INET);
    receive_report(UPF_GROUP_TO_EX, G1, "10.0.0.3");
    receive_report(UPF_GROUP_ALLOW, G1, "10.0.0.7");
    EVENTS("+1 *; ");
    any_source_denied = true;
    upf_group_router_policy_changed(&router, now);
    EVENTS("+1 7; -1 *; ");
    CHECK(!wants(G1, "10.0.0.3") && wants(G1, "10.0.0.7") && !wants(G1, "10.0.0.9"));
    upf_group_router_final(&router);
}

static void test_limits(void)
{
    start(AF_INET);
    receive_report(UPF_GROUP_ALLOW, G1, "10.0.0.1 10.0.0.2 10.0.0.3 10.0.0.4 10.0.0.5 10.0.0.6");
    EVENTS("+1 1,2,3,4; ");
    receive_old(0x16, G2);
    receive_old(0x16, "239.1.1.3");
    receive_old(0x16, "239.1.1.4");
    EVENTS("+2 *; +3 *; ");
    CHECK(router.num_of_group == 3);
    /* there is room again */
    receive_old(0x17, G2);
    wait_ms(2000);
    receive_old(0x16, "239.1.1.4");
    EVENTS("?2; ?2; -2 *; x2; +4 *; ");
    upf_group_router_final(&router);
    CHECK(router.num_of_group == 0);
}

int main(void)
{
    ogs_core_initialize();
    ogs_log_install_domain(&__upf_log_domain, "upf", OGS_LOG_FATAL);

    test_igmp_messages();
    test_mld_messages();
    test_queries();
    test_igmp_v2();
    test_igmp_v3_include();
    test_igmp_v3_exclude();
    test_mld();
    test_general_queries();
    test_access_control();
    test_limits();

    ogs_core_terminate();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
