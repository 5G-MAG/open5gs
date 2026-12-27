/*
 * Unit test of the TL-Container codec of lib/pfcp (tl-container.c): the Get and Set Request and Response messages of the protocol between the
 * SMF/CUC and the AN-TL and CN-TL (TS 29.585 V19.0.0), as the TL-Container IE of PFCP carries them. The octets of the Set Request are those that
 * the figures of clauses 7.1.2.2, 8.2.4, 8.2.6, 8.2.9, 8.2.10 and 8.2.13 give.
 *
 * TS 29.585 V19.0.0 clause 7.1.2.2: “Bits 6 to 8 represent the version of the protocol which shall be set to decimal value 1 ("001").”
 * TS 29.585 V19.0.0 clause 8.2.10: “The VLAN ID value field in octets 5 to 6 shall contain the VlanId value (value range is 0 to 4095 inclusive) as defined in clause 46.2.3.4.2 of IEEE Std 802.1Q [4].”
 *
 * Runs on its own with `meson test pfcp-tl-container`.
 */

#include "ogs-core.h"
#include "ogs-pfcp.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

/* A Get Request: the header (version 1, type 1, sequence 0x000102, three spare octets) and the Requested ES Parameters IE (type 2, length 1, ITF ID and ITF CAP) */
static void test_get_request_octets(void)
{
    ogs_pfcp_tl_message_t m;
    uint8_t buf[64];
    const uint8_t expected[] = { 0x20, 0x01, 0x00, 0x01, 0x02, 0, 0, 0,   0x00, 0x02, 0x00, 0x01, 0x03 };
    int len;

    memset(&m, 0, sizeof(m));
    m.type = OGS_PFCP_TL_GET_REQUEST;
    m.sequence = 0x000102;
    m.requested = OGS_PFCP_TL_REQUEST_ITF_ID | OGS_PFCP_TL_REQUEST_ITF_CAP;
    len = ogs_pfcp_tl_encode(&m, buf, sizeof(buf));
    CHECK(len == sizeof(expected));
    CHECK(len == sizeof(expected) && memcmp(buf, expected, len) == 0);
}

/* A Set Request that adds a stream: the Add TN Stream Configuration IE (type 5) with the TN Stream ID (type 10, length 8), the Data Frame
 * Specification (type 8) with an IPv4 tuple (type 15), the Interface ID (type 3: MAC, the length of the name, the name) and the Interface
 * Configuration (type 17) with the Source MAC Address (13), the VLAN Tag Info (14) and the Time Aware Offset (9) */
static void test_set_request_octets(void)
{
    ogs_pfcp_tl_message_t m;
    uint8_t buf[256];
    const uint8_t expected[] = {
        0x20, 0x03, 0x00, 0x00, 0x07, 0, 0, 0,
        0x00, 0x05, 0x00, 0x44,                                            /* Add TN Stream Configuration, 68 octets */
        0x00, 0x0a, 0x00, 0x08, 0x02, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x2a,         /* TN Stream ID */
        0x00, 0x08, 0x00, 0x09, 0x00, 0x0f, 0x00, 0x05, 0x02, 10, 20, 30, 40,           /* Data Frame Specification: IPv4 tuple, DIPA */
        0x00, 0x03, 0x00, 0x0b, 0x02, 0x00, 0x00, 0x00, 0x00, 0x02, 0x04, 'e', 't', 'h', '0',   /* Interface ID */
        0x00, 0x11, 0x00, 0x18,                                            /* Interface Configuration, 24 octets */
        0x00, 0x0d, 0x00, 0x06, 0x02, 0x00, 0x00, 0x00, 0x00, 0x03,                     /* Source MAC Address */
        0x00, 0x0e, 0x00, 0x02, 0xe1, 0x23,                                             /* VLAN Tag Info: PCP 7, DEI 0, VLAN ID 0x123 */
        0x00, 0x09, 0x00, 0x04, 0x00, 0x00, 0x03, 0xe8,                                 /* Time Aware Offset */
    };
    int len;

    memset(&m, 0, sizeof(m));
    m.type = OGS_PFCP_TL_SET_REQUEST;
    m.sequence = 7;
    m.has_add = true;
    memcpy(m.add.stream_mac, "\x02\x00\x00\x00\x00\x01", 6);
    m.add.unique_id = 0x002a;
    m.add.has_dst_ipv4 = true;
    m.add.dst_ipv4 = htobe32(0x0a141e28);
    memcpy(m.add.interface_mac, "\x02\x00\x00\x00\x00\x02", 6);
    strcpy(m.add.interface_name, "eth0");
    m.add.has_config = true;
    m.add.config.has_src_mac = true;
    memcpy(m.add.config.src_mac, "\x02\x00\x00\x00\x00\x03", 6);
    m.add.config.vlan.present = true;
    m.add.config.vlan.pcp = 7;
    m.add.config.vlan.vid = 0x123;
    m.add.config.has_time_aware_offset = true;
    m.add.config.time_aware_offset = 1000;

    len = ogs_pfcp_tl_encode(&m, buf, sizeof(buf));
    CHECK(len == sizeof(expected));
    CHECK(len == sizeof(expected) && memcmp(buf, expected, len) == 0);
    if (len != sizeof(expected) || memcmp(buf, expected, len) != 0) {
        int i;
        for (i = 0; i < len; i++)
            fprintf(stderr, "%02x%s", buf[i], (i % 16 == 15) ? "\n" : " ");
        fprintf(stderr, "\n");
    }
}

/* What is encoded is decoded: a Set Request with every field, a Delete, a Get Response and a Set Response */
static void test_round_trip(void)
{
    ogs_pfcp_tl_message_t m, d;
    uint8_t buf[512];
    int len;

    memset(&m, 0, sizeof(m));
    m.type = OGS_PFCP_TL_SET_REQUEST;
    m.sequence = 0xabcdef;
    m.has_delete = true;
    memcpy(m.delete_stream_mac, "\x02\x11\x22\x33\x44\x55", 6);
    m.delete_unique_id = 9;
    m.has_add = true;
    memcpy(m.add.stream_mac, "\x02\x11\x22\x33\x44\x55", 6);
    m.add.unique_id = 10;
    m.add.has_dst_ipv4 = true;
    m.add.dst_ipv4 = htobe32(0xc0a80001);
    memcpy(m.add.interface_mac, "\x02\xaa\xbb\xcc\xdd\xee", 6);
    m.add.has_config = true;
    m.add.config.has_src_mac = m.add.config.has_dst_mac = true;
    memcpy(m.add.config.src_mac, "\x02\x00\x00\x00\x00\x03", 6);
    memcpy(m.add.config.dst_mac, "\x01\x00\x5e\x00\x00\x07", 6);
    m.add.config.vlan.present = true;
    m.add.config.vlan.pcp = 5;
    m.add.config.vlan.vid = 4095;
    m.add.config.has_time_aware_offset = true;
    m.add.config.time_aware_offset = 0x01020304;
    m.add.has_other = m.add.has_interval = m.add.has_max_frame_size = true;
    m.add.interval_numerator = 1;
    m.add.interval_denominator = 1000;
    m.add.max_frame_size = 1522;

    len = ogs_pfcp_tl_encode(&m, buf, sizeof(buf));
    CHECK(len > 0);
    CHECK(len > 0 && ogs_pfcp_tl_decode(&d, buf, len) == OGS_OK);
    CHECK(d.type == OGS_PFCP_TL_SET_REQUEST && d.sequence == 0xabcdef);
    CHECK(d.has_delete && d.delete_unique_id == 9 && memcmp(d.delete_stream_mac, m.delete_stream_mac, 6) == 0);
    CHECK(d.has_add && d.add.unique_id == 10 && d.add.has_dst_ipv4 && d.add.dst_ipv4 == m.add.dst_ipv4);
    CHECK(memcmp(d.add.interface_mac, m.add.interface_mac, 6) == 0);
    CHECK(d.add.has_config && d.add.config.has_src_mac && d.add.config.has_dst_mac &&
            memcmp(d.add.config.dst_mac, m.add.config.dst_mac, 6) == 0);
    CHECK(d.add.config.vlan.present && d.add.config.vlan.pcp == 5 && d.add.config.vlan.vid == 4095);
    CHECK(d.add.config.has_time_aware_offset && d.add.config.time_aware_offset == 0x01020304);
    CHECK(d.add.has_other && d.add.has_interval && d.add.interval_numerator == 1 && d.add.interval_denominator == 1000);
    CHECK(d.add.has_max_frame_size && d.add.max_frame_size == 1522);

    memset(&m, 0, sizeof(m));
    m.type = OGS_PFCP_TL_GET_RESPONSE;
    m.sequence = 3;
    m.cause = OGS_PFCP_TL_CAUSE_ACCEPTED;
    m.num_of_interface = 2;
    memcpy(m.interface[0].mac, "\x02\x00\x00\x00\x00\x01", 6);
    strcpy(m.interface[0].name, "eth0");
    memcpy(m.interface[1].mac, "\x02\x00\x00\x00\x00\x02", 6);
    m.has_capabilities = true;
    m.vlan_tag_capable = true;
    m.has_buffer_capability = true;
    m.buffer_capability = 12;
    len = ogs_pfcp_tl_encode(&m, buf, sizeof(buf));
    CHECK(len > 0 && ogs_pfcp_tl_decode(&d, buf, len) == OGS_OK);
    CHECK(d.type == OGS_PFCP_TL_GET_RESPONSE && d.cause == 1 && d.num_of_interface == 2 && strcmp(d.interface[0].name, "eth0") == 0);
    CHECK(d.interface[1].name[0] == '\0' && memcmp(d.interface[1].mac, m.interface[1].mac, 6) == 0);
    CHECK(d.has_capabilities && d.vlan_tag_capable && d.has_buffer_capability && d.buffer_capability == 12);

    memset(&m, 0, sizeof(m));
    m.type = OGS_PFCP_TL_SET_RESPONSE;
    m.sequence = 7;
    m.cause = OGS_PFCP_TL_CAUSE_INTERFACE_UNAVAILABLE;
    len = ogs_pfcp_tl_encode(&m, buf, sizeof(buf));
    CHECK(len > 0 && ogs_pfcp_tl_decode(&d, buf, len) == OGS_OK);
    CHECK(d.type == OGS_PFCP_TL_SET_RESPONSE && d.sequence == 7 && d.cause == 72);
}

/* A message of another version, one that is cut short and an IE that is longer than the message are errors */
static void test_errors(void)
{
    ogs_pfcp_tl_message_t d;
    uint8_t bad_version[] = { 0x40, 0x01, 0, 0, 1, 0, 0, 0 };
    uint8_t short_message[] = { 0x20, 0x01, 0, 0 };
    uint8_t long_ie[] = { 0x20, 0x01, 0, 0, 1, 0, 0, 0,   0x00, 0x02, 0x00, 0x09, 0x03 };

    CHECK(ogs_pfcp_tl_decode(&d, bad_version, sizeof(bad_version)) != OGS_OK);
    CHECK(ogs_pfcp_tl_decode(&d, short_message, sizeof(short_message)) != OGS_OK);
    CHECK(ogs_pfcp_tl_decode(&d, long_ie, sizeof(long_ie)) != OGS_OK);
}

int main(void)
{
    test_get_request_octets();
    test_set_request_octets();
    test_round_trip();
    test_errors();

    printf("pfcp-tl-container: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
