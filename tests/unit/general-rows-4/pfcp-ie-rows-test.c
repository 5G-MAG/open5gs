/*
 * Unit tests of the rows of board 84 (open5gs, general chunk 4) that are about the coding of the PFCP information elements of the
 * N4mb interface of the MB-UPF (TS 29.244 clause 8.2): the IP Multicast Address, the MBS Session Identifier, the Multicast Transport
 * Information and the MBS Unicast Parameters ID, and the Apply Action flags of the multicast and the unicast transport. The
 * encoders and the decoders of lib/pfcp are fed the octets of the figures and the octets they write are compared with the figures.
 * Each test carries the 12-hex ids of the rows it proves.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test pfcp-ie-rows`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-gtp.h"
#include "ogs-pfcp.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

static const uint8_t g4_232_1_2_3[4] = { 232, 1, 2, 3 };
static const uint8_t g4_232_1_2_9[4] = { 232, 1, 2, 9 };
static const uint8_t g6_ff3e_1234[16] = { 0xff, 0x3e, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x12, 0x34 };
static const uint8_t g6_ff3e_1299[16] = { 0xff, 0x3e, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x12, 0x99 };
static const uint8_t s4_10_0_0_1[4] = { 10, 0, 0, 1 };
static const uint8_t s6_2001_db8_1[16] = { 0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x01 };

static ogs_tlv_octet_t as_octet(const uint8_t *data, size_t len)
{
    ogs_tlv_octet_t octet;

    memset(&octet, 0, sizeof(octet));
    octet.presence = 1;
    octet.data = (void *)data;
    octet.len = len;
    return octet;
}

/* ---------------------------------------------------------------- IP Multicast Address (clause 8.2.137) */

/* The IE as the encoder writes it from the flags and the addresses given */
static int16_t build_ipma(uint8_t *wire, int v4, int v6, int a, int r, const uint8_t *start, const uint8_t *end)
{
    ogs_pfcp_ip_multicast_address_t address;

    memset(&address, 0, sizeof(address));
    address.v4 = v4;
    address.v6 = v6;
    address.a = a;
    address.r = r;
    if (start && v4)
        memcpy(&address.s_ipv4_addr, start, OGS_IPV4_LEN);
    if (start && v6)
        memcpy(address.s_ipv6_addr, start, OGS_IPV6_LEN);
    if (end && v4)
        memcpy(&address.e_ipv4_addr, end, OGS_IPV4_LEN);
    if (end && v6)
        memcpy(address.e_ipv6_addr, end, OGS_IPV6_LEN);
    return ogs_pfcp_build_ip_multicast_address(wire, &address);
}

static int16_t parse_ipma(ogs_pfcp_decoded_ip_multicast_address_t *decoded, const uint8_t *wire, size_t len)
{
    ogs_tlv_octet_t octet = as_octet(wire, len);

    return ogs_pfcp_parse_ip_multicast_address(decoded, &octet);
}

/*
 * One and only one of the flags V6, V4 and A is set in an IE that is built, and an IE that has none or several is refused by the
 * decoder as well.
 *
 * TS 29.244 V19.6.0 clause 8.2.137: “One and only one of the V6, V4 and A flags shall be set to "1". The R flag may be set if the V6 or the V4 flag is set to "1".”
 */
static void test_1c87b8e2fa50_one_and_only_one_of_the_v6_v4_and_a_flags_is_set(void)
{
    uint8_t wire[OGS_PFCP_IP_MULTICAST_ADDRESS_MAX_LEN];
    uint8_t in[1 + 2 * OGS_IPV6_LEN];
    ogs_pfcp_decoded_ip_multicast_address_t decoded;
    int v6, v4, a;

    for (v6 = 0; v6 <= 1; v6++) {
        for (v4 = 0; v4 <= 1; v4++) {
            for (a = 0; a <= 1; a++) {
                int one = v6 + v4 + a == 1;
                int16_t len = build_ipma(wire, v4, v6, a, 0, g6_ff3e_1234, NULL);
                uint8_t flags = (v6 ? 0x01 : 0) | (v4 ? 0x02 : 0) | (a ? 0x08 : 0);

                /* the encoder writes the IE for exactly one flag, with that flag in octet 5, and refuses the others */
                if (one) {
                    CHECK(len > 0 && wire[0] == flags);
                } else {
                    CHECK(len == -1);
                }

                /* the decoder takes a string of the length that the flags need, and refuses the same combinations */
                memset(in, 0, sizeof(in));
                in[0] = flags;
                CHECK((parse_ipma(&decoded, in, 1 + (v4 ? 4 : 0) + (v6 ? 16 : 0)) > 0) == one);
            }
        }
    }
}

/*
 * The R flag goes with the V4 or the V6 flag, and not with the A flag.
 *
 * TS 29.244 V19.6.0 clause 8.2.137: “One and only one of the V6, V4 and A flags shall be set to "1". The R flag may be set if the V6 or the V4 flag is set to "1".”
 */
static void test_1e88af0ca59d_the_r_flag_is_accepted_with_the_v4_or_the_v6_flag_and_not_with_the_a_flag(void)
{
    uint8_t wire[OGS_PFCP_IP_MULTICAST_ADDRESS_MAX_LEN];
    uint8_t in[1 + 2 * OGS_IPV6_LEN];
    ogs_pfcp_decoded_ip_multicast_address_t decoded;

    /* V4 with R: octet 5 is 0x06, the start and the end address follow */
    CHECK(build_ipma(wire, 1, 0, 0, 1, g4_232_1_2_3, g4_232_1_2_9) == 9);
    CHECK(wire[0] == 0x06);
    memset(in, 0, sizeof(in));
    in[0] = 0x06;
    CHECK(parse_ipma(&decoded, in, 9) == 9 && decoded.range);

    /* V6 with R: octet 5 is 0x05 */
    CHECK(build_ipma(wire, 0, 1, 0, 1, g6_ff3e_1234, g6_ff3e_1299) == 33);
    CHECK(wire[0] == 0x05);
    in[0] = 0x05;
    CHECK(parse_ipma(&decoded, in, 33) == 33 && decoded.range);

    /* A with R is neither built nor read */
    CHECK(build_ipma(wire, 0, 0, 1, 1, NULL, NULL) == -1);
    in[0] = 0x0c;
    CHECK(parse_ipma(&decoded, in, 1) == -1);
}

/*
 * The octets of the address fields are the address values: the start address first, then the end address, each in the order of the
 * network.
 *
 * TS 29.244 V19.6.0 clause 8.2.137: “Octets "m to (m+3)", "p to (p+15)", "q to (q+3)", "r to (r+15)" (IPv4 address / IPv6 address fields), if present, shall contain the address value.”
 */
static void test_3b32d33b07b1_the_address_fields_contain_the_address_values(void)
{
    uint8_t wire[OGS_PFCP_IP_MULTICAST_ADDRESS_MAX_LEN];
    uint8_t in[1 + 2 * OGS_IPV6_LEN];
    ogs_pfcp_decoded_ip_multicast_address_t decoded;

    /* start IPv4 address at octets 6 to 9 */
    CHECK(build_ipma(wire, 1, 0, 0, 0, g4_232_1_2_3, NULL) == 5);
    CHECK(memcmp(wire + 1, g4_232_1_2_3, 4) == 0);

    /* start IPv6 address at octets 6 to 21 */
    CHECK(build_ipma(wire, 0, 1, 0, 0, g6_ff3e_1234, NULL) == 17);
    CHECK(memcmp(wire + 1, g6_ff3e_1234, 16) == 0);

    /* end IPv4 address at octets 10 to 13, after the start address */
    CHECK(build_ipma(wire, 1, 0, 0, 1, g4_232_1_2_3, g4_232_1_2_9) == 9);
    CHECK(memcmp(wire + 1, g4_232_1_2_3, 4) == 0 && memcmp(wire + 5, g4_232_1_2_9, 4) == 0);

    /* end IPv6 address at octets 22 to 37 */
    CHECK(build_ipma(wire, 0, 1, 0, 1, g6_ff3e_1234, g6_ff3e_1299) == 33);
    CHECK(memcmp(wire + 1, g6_ff3e_1234, 16) == 0 && memcmp(wire + 17, g6_ff3e_1299, 16) == 0);

    /* the decoder reads the same values back from the octets of the figure */
    in[0] = 0x06;
    memcpy(in + 1, g4_232_1_2_3, 4);
    memcpy(in + 5, g4_232_1_2_9, 4);
    CHECK(parse_ipma(&decoded, in, 9) == 9);
    CHECK(decoded.start.ipv4 && memcmp(&decoded.start.addr, g4_232_1_2_3, 4) == 0);
    CHECK(decoded.end.ipv4 && memcmp(&decoded.end.addr, g4_232_1_2_9, 4) == 0);
    in[0] = 0x05;
    memcpy(in + 1, g6_ff3e_1234, 16);
    memcpy(in + 17, g6_ff3e_1299, 16);
    CHECK(parse_ipma(&decoded, in, 33) == 33);
    CHECK(decoded.start.ipv6 && memcmp(decoded.start.addr6, g6_ff3e_1234, 16) == 0);
    CHECK(decoded.end.ipv6 && memcmp(decoded.end.addr6, g6_ff3e_1299, 16) == 0);
}

/*
 * The (start) IPv4 address field is in the IE when the V4 bit is set and it is not in it when the bit is clear.
 *
 * TS 29.244 V19.6.0 clause 8.2.137: “- Bit 2 – V4: If this bit is set to "1", then the (start) IPv4 address field shall be present, otherwise the (start) IPv4 address field shall not be present.”
 */
static void test_44dca1d9e901_the_start_ipv4_address_is_present_if_and_only_if_the_v4_bit_is_set(void)
{
    uint8_t wire[OGS_PFCP_IP_MULTICAST_ADDRESS_MAX_LEN];
    uint8_t in[1 + 2 * OGS_IPV6_LEN];
    ogs_pfcp_decoded_ip_multicast_address_t decoded;

    /* bit 2 set: octet 5 has it and the four octets of the address follow it */
    CHECK(build_ipma(wire, 1, 0, 0, 0, g4_232_1_2_3, NULL) == 5);
    CHECK((wire[0] & 0x02) != 0);

    /* bit 2 clear (V6 only, A only): the IE has no IPv4 address field, its length is that of the other field */
    CHECK(build_ipma(wire, 0, 1, 0, 0, g6_ff3e_1234, NULL) == 17 && (wire[0] & 0x02) == 0);
    CHECK(build_ipma(wire, 0, 0, 1, 0, NULL, NULL) == 1 && (wire[0] & 0x02) == 0);

    /* the decoder wants the IPv4 address when the bit is set */
    memset(in, 0, sizeof(in));
    in[0] = 0x02;
    CHECK(parse_ipma(&decoded, in, 1) == -1);
    CHECK(parse_ipma(&decoded, in, 5) == 5 && decoded.start.ipv4 && !decoded.start.ipv6);

    /* and an IPv6 address in an IE that has the bit clear is a field that is not to be there */
    in[0] = 0x08;
    CHECK(parse_ipma(&decoded, in, 5) == -1);
}

/*
 * The (start) IPv6 address field is in the IE when the V6 bit is set and it is not in it when the bit is clear.
 *
 * TS 29.244 V19.6.0 clause 8.2.137: “- Bit 1 – V6: If this bit is set to "1", then the (start) IPv6 address field shall be present, otherwise the (start) IPv6 address field shall not be present.”
 */
static void test_bd2a5777cdfe_the_start_ipv6_address_is_present_if_and_only_if_the_v6_bit_is_set(void)
{
    uint8_t wire[OGS_PFCP_IP_MULTICAST_ADDRESS_MAX_LEN];
    uint8_t in[1 + 2 * OGS_IPV6_LEN];
    ogs_pfcp_decoded_ip_multicast_address_t decoded;

    CHECK(build_ipma(wire, 0, 1, 0, 0, g6_ff3e_1234, NULL) == 17);
    CHECK((wire[0] & 0x01) != 0);
    CHECK(build_ipma(wire, 1, 0, 0, 0, g4_232_1_2_3, NULL) == 5 && (wire[0] & 0x01) == 0);

    memset(in, 0, sizeof(in));
    in[0] = 0x01;
    CHECK(parse_ipma(&decoded, in, 5) == -1);
    CHECK(parse_ipma(&decoded, in, 17) == 17 && decoded.start.ipv6 && !decoded.start.ipv4);

    /* the IPv6 octets after an IPv4 address are a field that is not to be there */
    in[0] = 0x02;
    CHECK(parse_ipma(&decoded, in, 17) == -1);
}

/*
 * With the R bit set to 1 and the V4 bit set to 1, the start and the end IPv4 address are both present.
 *
 * TS 29.244 V19.6.0 clause 8.2.137: “- the (start) IPv4 address and (end) IPv4 address fields shall be present if bit 2 (V4) is set to "1";”
 */
static void test_d771b855c1be_a_range_with_the_v4_bit_has_the_start_and_the_end_ipv4_address(void)
{
    uint8_t wire[OGS_PFCP_IP_MULTICAST_ADDRESS_MAX_LEN];
    uint8_t in[1 + 2 * OGS_IPV6_LEN];
    ogs_pfcp_decoded_ip_multicast_address_t decoded;

    CHECK(build_ipma(wire, 1, 0, 0, 1, g4_232_1_2_3, g4_232_1_2_9) == 1 + 2 * 4);
    CHECK((wire[0] & 0x04) != 0 && (wire[0] & 0x02) != 0);
    CHECK(memcmp(wire + 1, g4_232_1_2_3, 4) == 0 && memcmp(wire + 5, g4_232_1_2_9, 4) == 0);

    memset(in, 0, sizeof(in));
    in[0] = 0x06;
    CHECK(parse_ipma(&decoded, in, 1 + 4) == -1);       /* the end address is missing */
    CHECK(parse_ipma(&decoded, in, 1 + 2 * 4) == 9);
    CHECK(decoded.range && decoded.start.ipv4 && decoded.end.ipv4);
}

/*
 * With the R bit set to 1 and the V6 bit set to 1, the start and the end IPv6 address are both present.
 *
 * TS 29.244 V19.6.0 clause 8.2.137: “- the (start) IPv6 address and (end) IPv6 address fields shall be present if bit 1 (V6) is set to "1",”
 */
static void test_9391084874b6_a_range_with_the_v6_bit_has_the_start_and_the_end_ipv6_address(void)
{
    uint8_t wire[OGS_PFCP_IP_MULTICAST_ADDRESS_MAX_LEN];
    uint8_t in[1 + 2 * OGS_IPV6_LEN];
    ogs_pfcp_decoded_ip_multicast_address_t decoded;

    CHECK(build_ipma(wire, 0, 1, 0, 1, g6_ff3e_1234, g6_ff3e_1299) == 1 + 2 * 16);
    CHECK((wire[0] & 0x04) != 0 && (wire[0] & 0x01) != 0);
    CHECK(memcmp(wire + 1, g6_ff3e_1234, 16) == 0 && memcmp(wire + 17, g6_ff3e_1299, 16) == 0);

    memset(in, 0, sizeof(in));
    in[0] = 0x05;
    CHECK(parse_ipma(&decoded, in, 1 + 16) == -1);      /* the end address is missing */
    CHECK(parse_ipma(&decoded, in, 1 + 2 * 16) == 33);
    CHECK(decoded.range && decoded.start.ipv6 && decoded.end.ipv6);
}

/*
 * Without the R bit the end address fields are not in the IE, whatever the structure that the encoder is given holds in them, and a
 * string that has them is refused by the decoder.
 *
 * TS 29.244 V19.6.0 clause 8.2.137: “otherwise (end) address fields shall not be present.”
 */
static void test_f5a1765b2083_without_the_r_bit_the_end_address_fields_are_not_present(void)
{
    uint8_t wire[OGS_PFCP_IP_MULTICAST_ADDRESS_MAX_LEN];
    uint8_t in[1 + 2 * OGS_IPV6_LEN];
    ogs_pfcp_decoded_ip_multicast_address_t decoded;

    /* the end address is given and not written */
    CHECK(build_ipma(wire, 1, 0, 0, 0, g4_232_1_2_3, g4_232_1_2_9) == 5);
    CHECK(build_ipma(wire, 0, 1, 0, 0, g6_ff3e_1234, g6_ff3e_1299) == 17);
    CHECK((wire[0] & 0x04) == 0);

    memset(in, 0, sizeof(in));
    in[0] = 0x02;
    CHECK(parse_ipma(&decoded, in, 1 + 2 * 4) == -1);
    in[0] = 0x01;
    CHECK(parse_ipma(&decoded, in, 1 + 2 * 16) == -1);
}

/*
 * With the A bit set to 1 the IE is the octet of the flags alone, whatever the structure holds in its address fields, and a string
 * with an address after the flags is refused.
 *
 * TS 29.244 V19.6.0 clause 8.2.137: “- Bit 4 – Any: If this bit is set to "1", this indicates any IP multicast address; in this case, no IP address field shall be included.”
 */
static void test_4f3384472eac_with_the_a_bit_no_ip_address_field_is_included(void)
{
    uint8_t wire[OGS_PFCP_IP_MULTICAST_ADDRESS_MAX_LEN];
    uint8_t in[1 + 2 * OGS_IPV6_LEN];
    ogs_pfcp_decoded_ip_multicast_address_t decoded;

    CHECK(build_ipma(wire, 0, 0, 1, 0, g4_232_1_2_3, g4_232_1_2_9) == 1);
    CHECK(wire[0] == 0x08);

    memset(in, 0, sizeof(in));
    in[0] = 0x08;
    CHECK(parse_ipma(&decoded, in, 1) == 1 && decoded.any);
    CHECK(parse_ipma(&decoded, in, 5) == -1);
}

/*
 * The IE of the type 191 carries the flags octet and the address fields of the figure: in a PFCP message the IP Multicast Address
 * is an IE with the type 191, the length of the flags and the addresses, and its value is what the encoder wrote.
 *
 * TS 29.244 V19.6.0 clause 8.2.137: “The IP Multicast Address IE type shall be encoded as shown in Figure 8.2.137-1. It contains an IP multicast address or a range of IP multicast addresses.”
 */
static void test_aa277a9a8709_the_ip_multicast_address_is_the_ie_of_the_type_191_of_the_figure(void)
{
    uint8_t wire[OGS_PFCP_IP_MULTICAST_ADDRESS_MAX_LEN];
    uint8_t expected_header[4];
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));
    ogs_pkbuf_t *pkbuf;
    int16_t len;
    size_t i;
    bool found = false;

    CHECK(OGS_PFCP_IP_MULTICAST_ADDRESS_TYPE == 191);
    len = build_ipma(wire, 1, 0, 0, 1, g4_232_1_2_3, g4_232_1_2_9);
    CHECK(len == 9);

    message->h.type = OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE;
    message->pfcp_session_establishment_request.create_pdr[0].presence = 1;
    message->pfcp_session_establishment_request.create_pdr[0].pdi.presence = 1;
    message->pfcp_session_establishment_request.create_pdr[0].pdi.ip_multicast_addressing_info[0].presence = 1;
    message->pfcp_session_establishment_request.create_pdr[0].pdi.ip_multicast_addressing_info[0].ip_multicast_address =
            as_octet(wire, len);
    pkbuf = ogs_pfcp_build_msg(message);
    CHECK(pkbuf != NULL);
    if (pkbuf) {
        /* Type = 191 in octets 1 and 2, Length = n in octets 3 and 4, then the octets of the figure */
        expected_header[0] = 0x00;
        expected_header[1] = 191;
        expected_header[2] = 0x00;
        expected_header[3] = (uint8_t)len;
        for (i = 0; i + 4 + len <= pkbuf->len; i++) {
            const uint8_t *p = (const uint8_t *)pkbuf->data + i;

            if (memcmp(p, expected_header, 4) == 0 && memcmp(p + 4, wire, len) == 0)
                found = true;
        }
        CHECK(found);
        ogs_pkbuf_free(pkbuf);
    }
    ogs_free(message);
}

/* ---------------------------------------------------------------- MBS Session Identifier (clause 8.2.206) */

/* The IE as the encoder writes it */
static int16_t build_id(uint8_t *wire, const ogs_pfcp_mbs_session_identifier_t *id)
{
    ogs_pfcp_mbs_session_identifier_t copy = *id;
    ogs_tlv_octet_t octet;

    return ogs_pfcp_build_mbs_session_identifier(&octet, &copy, wire, 64);
}

static int16_t parse_id(ogs_pfcp_mbs_session_identifier_t *id, const uint8_t *wire, size_t len)
{
    ogs_tlv_octet_t octet = as_octet(wire, len);

    return ogs_pfcp_parse_mbs_session_identifier(id, &octet);
}

/* The TMGI of the MBS service 0x00002a of the PLMN 001/01 as the octets 3 to 8 of the figure 10.5.154 of TS 24.008 */
static const uint8_t tmgi_octets[6] = { 0x00, 0x00, 0x2a, 0x00, 0xf1, 0x10 };

static void id_set_tmgi(ogs_pfcp_mbs_session_identifier_t *id)
{
    id->tmgif = 1;
    memcpy(id->tmgi.mbs_service_id, tmgi_octets, 3);
    memcpy(id->tmgi.plmn_id, tmgi_octets + 3, 3);
}

static void id_set_ssm(ogs_pfcp_mbs_session_identifier_t *id)
{
    id->ssmif = 1;
    id->ssm.ip_multicast_distribution_address.address_type = 0;
    id->ssm.ip_multicast_distribution_address.address_length = OGS_IPV4_LEN;
    memcpy(&id->ssm.ip_multicast_distribution_address.ipv4_addr, g4_232_1_2_3, 4);
    id->ssm.ip_source_address.address_type = 0;
    id->ssm.ip_source_address.address_length = OGS_IPV4_LEN;
    memcpy(&id->ssm.ip_source_address.ipv4_addr, s4_10_0_0_1, 4);
}

static const uint8_t nid_octets[6] = { 0x12, 0x34, 0x56, 0x78, 0x90, 0xa0 };

/*
 * The TMGI field is in the IE when the bit 1 of octet 5 is set and it is not in it when the bit is clear.
 *
 * TS 29.244 V19.6.0 clause 8.2.206: “- Bit 1 – TMGI: if this bit is set to "1", it indicates that the TMGI field shall be present, otherwise it shall not be present;”
 */
static void test_060ff72b6a12_the_tmgi_field_is_present_if_and_only_if_the_tmgi_bit_is_set(void)
{
    ogs_pfcp_mbs_session_identifier_t id, got;
    uint8_t wire[64];

    memset(&id, 0, sizeof(id));
    id_set_tmgi(&id);
    CHECK(build_id(wire, &id) == 1 + 6);
    CHECK((wire[0] & 0x01) != 0);
    CHECK(memcmp(wire + 1, tmgi_octets, 6) == 0);

    /* the SSM only: the bit is clear and the six octets of the TMGI are not there */
    memset(&id, 0, sizeof(id));
    id_set_ssm(&id);
    CHECK(build_id(wire, &id) == 1 + 5 + 5);
    CHECK((wire[0] & 0x01) == 0);

    /* the decoder wants the six octets when the bit is set, and reads none when it is clear */
    wire[0] = 0x01;
    memcpy(wire + 1, tmgi_octets, 6);
    CHECK(parse_id(&got, wire, 1 + 5) == -1);
    CHECK(parse_id(&got, wire, 1 + 6) == 7 && got.tmgif && memcmp(got.tmgi.mbs_service_id, tmgi_octets, 3) == 0);
    wire[0] = 0x00;
    CHECK(parse_id(&got, wire, 1 + 6) == -1);
    CHECK(parse_id(&got, wire, 1) == 1 && !got.tmgif);
}

/*
 * The Source Specific IP Multicast Address field is in the IE when the bit 2 of octet 5 is set and it is not in it when the bit is
 * clear.
 *
 * TS 29.244 V19.6.0 clause 8.2.206: “- Bit 2 – SSMI: if this bit is set to "1", it indicates that the Source Specific IP Multicast Address field shall be present, otherwise it shall not be present;”
 */
static void test_70ec9c896147_the_ssm_field_is_present_if_and_only_if_the_ssmi_bit_is_set(void)
{
    ogs_pfcp_mbs_session_identifier_t id, got;
    uint8_t wire[64];

    memset(&id, 0, sizeof(id));
    id_set_ssm(&id);
    CHECK(build_id(wire, &id) == 1 + 5 + 5);
    CHECK((wire[0] & 0x02) != 0);

    memset(&id, 0, sizeof(id));
    id_set_tmgi(&id);
    CHECK(build_id(wire, &id) == 7 && (wire[0] & 0x02) == 0);

    /* an IE with the bit set and no SSM is refused, an SSM after the TMGI of an IE with the bit clear is a field that is not to be there */
    wire[0] = 0x02;
    CHECK(parse_id(&got, wire, 1) == -1);
    wire[0] = 0x01;
    memcpy(wire + 1, tmgi_octets, 6);
    wire[7] = 0x04;
    memcpy(wire + 8, g4_232_1_2_3, 4);
    wire[12] = 0x04;
    memcpy(wire + 13, s4_10_0_0_1, 4);
    CHECK(parse_id(&got, wire, 17) == -1);
    wire[0] = 0x03;
    CHECK(parse_id(&got, wire, 17) == 17 && got.tmgif && got.ssmif);
}

/*
 * The NID field is in the IE when the bit 3 of octet 5 is set and it is not in it when the bit is clear.
 *
 * TS 29.244 V19.6.0 clause 8.2.206: “- Bit 3 – NIDI: if this bit is set to "1", it indicates that the Network Identifier (NID) field shall be present, otherwise it shall not be present;”
 */
static void test_c6643a16b9ab_the_nid_field_is_present_if_and_only_if_the_nidi_bit_is_set(void)
{
    ogs_pfcp_mbs_session_identifier_t id, got;
    uint8_t wire[64];

    memset(&id, 0, sizeof(id));
    id_set_tmgi(&id);
    id.nidif = 1;
    memcpy(id.nid, nid_octets, 6);
    CHECK(build_id(wire, &id) == 1 + 6 + 6);
    CHECK((wire[0] & 0x04) != 0);
    CHECK(memcmp(wire + 7, nid_octets, 6) == 0);

    id.nidif = 0;
    CHECK(build_id(wire, &id) == 7 && (wire[0] & 0x04) == 0);

    wire[0] = 0x04;
    CHECK(parse_id(&got, wire, 1 + 5) == -1);
    memcpy(wire + 1, nid_octets, 6);
    CHECK(parse_id(&got, wire, 1 + 6) == 7 && got.nidif && memcmp(got.nid, nid_octets, 6) == 0);
    wire[0] = 0x00;
    CHECK(parse_id(&got, wire, 1 + 6) == -1);
}

/*
 * The Source Specific IP Multicast Address field of the MBS Session Identifier is coded as the octets 10 to m of the Multicast
 * Transport Information: the Address Type and the Address Length of the IP multicast distribution address, the address, the Address
 * Type and the Address Length of the IP source address and the address.
 *
 * TS 29.244 V19.6.0 clause 8.2.206: "The Source Specific IP Multicast Address field shall be encoded the octets 10 to m of IE Multicast Transport Information as specified in 8.2.207."
 */
static void test_93cd5d67b45c_the_ssm_field_is_coded_as_the_octets_10_to_m_of_the_multicast_transport_information(void)
{
    ogs_pfcp_mbs_session_identifier_t id, got;
    ogs_pfcp_multicast_transport_information_t mti;
    ogs_tlv_octet_t octet;
    uint8_t wire_id[64], wire_mti[64];
    int16_t id_len, mti_len;

    /* an IPv4 distribution address with an IPv6 source address, so that both address types are in the field */
    memset(&id, 0, sizeof(id));
    id.ssmif = 1;
    id.ssm.ip_multicast_distribution_address.address_type = 0;
    id.ssm.ip_multicast_distribution_address.address_length = OGS_IPV4_LEN;
    memcpy(&id.ssm.ip_multicast_distribution_address.ipv4_addr, g4_232_1_2_3, 4);
    id.ssm.ip_source_address.address_type = 1;
    id.ssm.ip_source_address.address_length = OGS_IPV6_LEN;
    memcpy(id.ssm.ip_source_address.ipv6_addr, s6_2001_db8_1, 16);
    id_len = build_id(wire_id, &id);

    memset(&mti, 0, sizeof(mti));
    mti.ip_multicast_distribution_address.flags = id.ssm.ip_multicast_distribution_address.flags;
    memcpy(mti.ip_multicast_distribution_address.ipv6_addr, id.ssm.ip_multicast_distribution_address.ipv6_addr, OGS_IPV6_LEN);
    mti.ip_source_address.flags = id.ssm.ip_source_address.flags;
    memcpy(mti.ip_source_address.ipv6_addr, id.ssm.ip_source_address.ipv6_addr, OGS_IPV6_LEN);
    mti_len = ogs_pfcp_build_multicast_transport_information(&octet, &mti, wire_mti, sizeof(wire_mti));

    /* octets 10 to m of the Multicast Transport Information (the octets 1 to 4 of the figure are the IE header: the octet 10 of the
     * figure is the index 5 of the value) are the octets after the flags octet of the MBS Session Identifier */
    CHECK(id_len == 1 + 5 + 17 && mti_len == 5 + 5 + 17);
    CHECK(id_len - 1 == mti_len - 5 && memcmp(wire_id + 1, wire_mti + 5, mti_len - 5) == 0);

    CHECK(parse_id(&got, wire_id, id_len) == id_len);
    CHECK(got.ssm.ip_multicast_distribution_address.address_type == 0);
    CHECK(memcmp(&got.ssm.ip_multicast_distribution_address.ipv4_addr, g4_232_1_2_3, 4) == 0);
    CHECK(got.ssm.ip_source_address.address_type == 1);
    CHECK(memcmp(got.ssm.ip_source_address.ipv6_addr, s6_2001_db8_1, 16) == 0);
}

/* ---------------------------------------------------------------- Multicast Transport Information (clause 8.2.207) */

static void mti_ipv4(ogs_pfcp_multicast_transport_information_t *mti)
{
    memset(mti, 0, sizeof(*mti));
    mti->c_teid = htobe32(0x00006cfd);
    mti->ip_multicast_distribution_address.address_type = 0;
    mti->ip_multicast_distribution_address.address_length = OGS_IPV4_LEN;
    memcpy(&mti->ip_multicast_distribution_address.ipv4_addr, g4_232_1_2_3, 4);
    mti->ip_source_address.address_type = 0;
    mti->ip_source_address.address_length = OGS_IPV4_LEN;
    memcpy(&mti->ip_source_address.ipv4_addr, s4_10_0_0_1, 4);
}

static int16_t build_mti(uint8_t *wire, const ogs_pfcp_multicast_transport_information_t *in)
{
    ogs_pfcp_multicast_transport_information_t copy = *in;
    ogs_tlv_octet_t octet;

    return ogs_pfcp_build_multicast_transport_information(&octet, &copy, wire, 64);
}

static int16_t parse_mti(ogs_pfcp_multicast_transport_information_t *out, const uint8_t *wire, size_t len)
{
    ogs_tlv_octet_t octet = as_octet(wire, len);

    return ogs_pfcp_parse_multicast_transport_information(out, &octet);
}

/*
 * The IP multicast distribution address and the IP source address each start with an octet that has the Address Type and the
 * Address Length, before the address.
 *
 * TS 29.244 V19.6.0 clause 8.2.207: "The IP Multicast Distribution Address and the IP Source Address fields contain the IPv4 or IPv6 address. The Address Type and Address Length fields shall be included in each field:"
 */
static void test_64a677aded67_the_address_type_and_the_address_length_are_in_each_of_the_two_address_fields(void)
{
    ogs_pfcp_multicast_transport_information_t mti, got;
    uint8_t wire[64];

    mti_ipv4(&mti);
    CHECK(build_mti(wire, &mti) == 5 + 5 + 5);
    /* octet 10 of the figure is the index 5 of the value, octet K+1 is the index 10 */
    CHECK(wire[5] == 0x04 && memcmp(wire + 6, g4_232_1_2_3, 4) == 0);
    CHECK(wire[10] == 0x04 && memcmp(wire + 11, s4_10_0_0_1, 4) == 0);

    /* an address field without its Address Type and Address Length octet is not a field: the octets are read as that octet and the
     * IE has the wrong length */
    CHECK(parse_mti(&got, wire, 5 + 4 + 4) == -1);
    CHECK(parse_mti(&got, wire, 5 + 5 + 5) == 15);
}

/*
 * The IPv4 address has the Address Type 0 and the Address Length 4, and no other length goes with the type 0.
 *
 * TS 29.244 V19.6.0 clause 8.2.207: "Address Type 0 and Address Length 4 shall be used when Address is an IPv4 address."
 */
static void test_caaae4bf7466_an_ipv4_address_has_the_address_type_0_and_the_address_length_4(void)
{
    ogs_pfcp_multicast_transport_information_t mti, got;
    uint8_t wire[64];

    mti_ipv4(&mti);
    CHECK(build_mti(wire, &mti) == 15);
    CHECK((wire[5] >> 6) == 0 && (wire[5] & 0x3f) == 4);
    CHECK((wire[10] >> 6) == 0 && (wire[10] & 0x3f) == 4);

    /* the type 0 with another length is not the IPv4 address of the clause */
    wire[5] = 0x10;
    CHECK(parse_mti(&got, wire, 15) == -1);
    wire[5] = 0x08;
    CHECK(parse_mti(&got, wire, 15) == -1);
}

/*
 * The IPv6 address has the Address Type 1 and the Address Length 16, and no other length goes with the type 1.
 *
 * TS 29.244 V19.6.0 clause 8.2.207: "Address Type 1 and Address Length 16 shall be used when Address is an IPv6 address."
 */
static void test_caec09592fde_an_ipv6_address_has_the_address_type_1_and_the_address_length_16(void)
{
    ogs_pfcp_multicast_transport_information_t mti, got;
    uint8_t wire[64];

    mti_ipv4(&mti);
    mti.ip_multicast_distribution_address.address_type = 1;
    mti.ip_multicast_distribution_address.address_length = OGS_IPV6_LEN;
    memcpy(mti.ip_multicast_distribution_address.ipv6_addr, g6_ff3e_1234, 16);
    mti.ip_source_address.address_type = 1;
    mti.ip_source_address.address_length = OGS_IPV6_LEN;
    memcpy(mti.ip_source_address.ipv6_addr, s6_2001_db8_1, 16);
    CHECK(build_mti(wire, &mti) == 5 + 17 + 17);
    CHECK((wire[5] >> 6) == 1 && (wire[5] & 0x3f) == 16);
    CHECK((wire[5 + 17] >> 6) == 1 && (wire[5 + 17] & 0x3f) == 16);
    CHECK(parse_mti(&got, wire, 5 + 17 + 17) == 5 + 17 + 17);

    /* the type 1 with the length of an IPv4 address is not valid */
    wire[5] = 0x44;
    CHECK(parse_mti(&got, wire, 5 + 17 + 17) == -1);
}

/*
 * The Address Length of each address field is a code of 6 bits, the bits 6 to 1 of the octet, and the Address Type has the bits 8 and
 * 7.
 *
 * TS 29.244 V19.6.0 clause 8.2.207: "- The Address Length, which is a fixed length code (of 6 bits) identifying the length of the Address field."
 */
static void test_d7d7ea3dc7fa_the_address_length_is_a_code_of_6_bits_that_gives_the_length_of_the_address_field(void)
{
    ogs_pfcp_multicast_transport_information_t mti, got;
    uint8_t wire[64];

    mti_ipv4(&mti);
    mti.ip_source_address.address_type = 1;
    mti.ip_source_address.address_length = OGS_IPV6_LEN;
    memcpy(mti.ip_source_address.ipv6_addr, s6_2001_db8_1, 16);
    CHECK(build_mti(wire, &mti) == 5 + 5 + 17);

    /* the length of the field of the destination is 4 and that of the source is 16: in the 6 low bits, the type is not in them */
    CHECK((wire[5] & 0x3f) == 4 && (wire[10] & 0x3f) == 16);
    CHECK(parse_mti(&got, wire, 5 + 5 + 17) == 5 + 5 + 17);
    CHECK(got.ip_multicast_distribution_address.address_length == 4 && got.ip_source_address.address_length == 16);

    /* a length the field does not have: the octets that the code announces are not there */
    CHECK(parse_mti(&got, wire, 5 + 5 + 16) == -1);
    CHECK(parse_mti(&got, wire, 5 + 5 + 17 + 1) == -1);
}

/*
 * The Address field is an IPv4 address or an IPv6 address, and the two address fields of an IE do not have to be of the same family.
 *
 * TS 29.244 V19.6.0 clause 8.2.207: "- The Address, which is a variable length field shall contain either an IPv4 address or an IPv6 address."
 */
static void test_da7a4ee03e8a_the_address_field_is_an_ipv4_address_or_an_ipv6_address(void)
{
    ogs_pfcp_multicast_transport_information_t mti, got;
    uint8_t wire[64];

    mti_ipv4(&mti);
    mti.ip_multicast_distribution_address.address_type = 1;
    mti.ip_multicast_distribution_address.address_length = OGS_IPV6_LEN;
    memcpy(mti.ip_multicast_distribution_address.ipv6_addr, g6_ff3e_1234, 16);
    CHECK(build_mti(wire, &mti) == 5 + 17 + 5);
    CHECK(memcmp(wire + 6, g6_ff3e_1234, 16) == 0 && memcmp(wire + 23, s4_10_0_0_1, 4) == 0);
    CHECK(parse_mti(&got, wire, 5 + 17 + 5) == 5 + 17 + 5);
    CHECK(got.ip_multicast_distribution_address.address_type == 1);
    CHECK(memcmp(got.ip_multicast_distribution_address.ipv6_addr, g6_ff3e_1234, 16) == 0);
    CHECK(got.ip_source_address.address_type == 0);
    CHECK(memcmp(&got.ip_source_address.ipv4_addr, s4_10_0_0_1, 4) == 0);
}


/* ---------------------------------------------------------------- MBS Unicast Parameters ID (clause 8.2.210) */

/* The Add MBS Unicast Parameters IE of a remote GTP-U peer at 127.0.0.41 with the TEID 0x1234, the ID given */
static void add_unicast_tlv(ogs_pfcp_tlv_add_mbs_unicast_parameters_t *tlv, const uint8_t *id, size_t id_len,
        ogs_pfcp_outer_header_creation_t *ohc)
{
    memset(tlv, 0, sizeof(*tlv));
    memset(ohc, 0, sizeof(*ohc));
    ohc->gtpu4 = 1;
    ohc->teid = htobe32(0x1234);
    ohc->addr = htobe32(0x7f000029);
    tlv->presence = 1;
    tlv->destination_interface.presence = 1;
    tlv->destination_interface.u8 = OGS_PFCP_INTERFACE_ACCESS;
    if (id) {
        tlv->mbs_unicast_parameters_id.presence = 1;
        tlv->mbs_unicast_parameters_id.data = (void *)id;
        tlv->mbs_unicast_parameters_id.len = id_len;
    }
    tlv->outer_header_creation.presence = 1;
    tlv->outer_header_creation.data = ohc;
    tlv->outer_header_creation.len = 2 + 4 + OGS_IPV4_LEN;
}

static void setup_far(ogs_pfcp_sess_t *sess, ogs_pfcp_far_t **far)
{
    memset(sess, 0, sizeof(*sess));
    ogs_pfcp_pool_init(sess);
    *far = ogs_pfcp_far_add(sess);
}

static void teardown_far(ogs_pfcp_sess_t *sess)
{
    ogs_pfcp_sess_clear(sess);
    ogs_pfcp_pool_final(sess);
}

/*
 * The value of the MBS Unicast Parameters ID is an Unsigned16 binary integer, most significant octet first: the MB-UPF reads the two
 * octets as one number, and an ID of another number of octets is not an Unsigned16.
 *
 * TS 29.244 V19.6.0 clause 8.2.210: "The MBS Unicast Parameters ID value field shall be encoded as an Unsigned16 binary integer value."
 */
static void test_00aaf92f15c6_the_mbs_unicast_parameters_id_value_is_an_unsigned16_binary_integer(void)
{
    static const uint8_t id_1234[2] = { 0x12, 0x34 };
    static const uint8_t id_0100[2] = { 0x01, 0x00 };
    static const uint8_t id_ffff[2] = { 0xff, 0xff };
    static const uint8_t id_one[1] = { 0x01 };
    static const uint8_t id_three[3] = { 0x00, 0x00, 0x01 };
    ogs_pfcp_sess_t sess;
    ogs_pfcp_far_t *far;
    ogs_pfcp_tlv_add_mbs_unicast_parameters_t tlv;
    ogs_pfcp_outer_header_creation_t ohc;
    ogs_pfcp_mbs_unicast_t *mu;
    uint8_t cause = 0;
    uint16_t offending = 0;

    setup_far(&sess, &far);
    CHECK(far != NULL);
    if (!far)
        goto done;

    /* the two octets 0x12 0x34 are the number 0x1234 and not 0x3412 */
    add_unicast_tlv(&tlv, id_1234, 2, &ohc);
    mu = ogs_pfcp_handle_add_mbs_unicast_parameters(far, &tlv, &cause, &offending);
    CHECK(mu != NULL && mu->id == 0x1234);
    CHECK(ogs_pfcp_mbs_unicast_find(far, 0x1234) == mu && ogs_pfcp_mbs_unicast_find(far, 0x3412) == NULL);

    /* the first octet is the most significant one: 0x01 0x00 is 256, not 1 */
    add_unicast_tlv(&tlv, id_0100, 2, &ohc);
    mu = ogs_pfcp_handle_add_mbs_unicast_parameters(far, &tlv, &cause, &offending);
    CHECK(mu != NULL && mu->id == 256 && ogs_pfcp_mbs_unicast_find(far, 1) == NULL);

    /* the whole range of an Unsigned16 */
    add_unicast_tlv(&tlv, id_ffff, 2, &ohc);
    mu = ogs_pfcp_handle_add_mbs_unicast_parameters(far, &tlv, &cause, &offending);
    CHECK(mu != NULL && mu->id == 65535);

    /* one octet and three octets are not an Unsigned16 */
    cause = 0;
    add_unicast_tlv(&tlv, id_one, 1, &ohc);
    CHECK(ogs_pfcp_handle_add_mbs_unicast_parameters(far, &tlv, &cause, &offending) == NULL);
    CHECK(cause == OGS_PFCP_CAUSE_INVALID_LENGTH && offending == OGS_PFCP_MBS_UNICAST_PARAMETERS_ID_TYPE);
    cause = 0;
    add_unicast_tlv(&tlv, id_three, 3, &ohc);
    CHECK(ogs_pfcp_handle_add_mbs_unicast_parameters(far, &tlv, &cause, &offending) == NULL);
    CHECK(cause == OGS_PFCP_CAUSE_INVALID_LENGTH && offending == OGS_PFCP_MBS_UNICAST_PARAMETERS_ID_TYPE);

done:
    teardown_far(&sess);
}

/*
 * The MBS Unicast Parameters ID IE contains an ID that identifies the remote GTP-U peer: an Add without it is refused naming the IE,
 * the peer is found by the ID, an ID that is in use is not given again, and the Remove names the peer to remove by the ID.
 *
 * TS 29.244 V19.6.0 clause 8.2.210: "The MBS Unicast Parameters ID IE type shall be encoded as shown in Figure 8.2.210-1. It shall contain a MBS Unicast Parameters ID."
 */
static void test_538f9ad5e98f_the_mbs_unicast_parameters_id_ie_contains_the_id_that_identifies_the_peer(void)
{
    static const uint8_t id_1[2] = { 0x00, 0x01 };
    static const uint8_t id_2[2] = { 0x00, 0x02 };
    static const uint8_t id_9[2] = { 0x00, 0x09 };
    ogs_pfcp_sess_t sess;
    ogs_pfcp_far_t *far;
    ogs_pfcp_tlv_add_mbs_unicast_parameters_t tlv;
    ogs_pfcp_tlv_remove_mbs_unicast_parameters_t remove;
    ogs_pfcp_outer_header_creation_t ohc;
    ogs_pfcp_mbs_unicast_t *mu, *first, *second;
    uint8_t cause = 0;
    uint16_t offending = 0;

    setup_far(&sess, &far);
    CHECK(far != NULL);
    if (!far)
        goto done;

    /* an Add without the ID: refused, the IE is named */
    add_unicast_tlv(&tlv, NULL, 0, &ohc);
    CHECK(ogs_pfcp_handle_add_mbs_unicast_parameters(far, &tlv, &cause, &offending) == NULL);
    CHECK(cause == OGS_PFCP_CAUSE_MANDATORY_IE_MISSING && offending == OGS_PFCP_MBS_UNICAST_PARAMETERS_ID_TYPE);

    /* two peers, each found by its ID, and an ID that is in use is refused */
    add_unicast_tlv(&tlv, id_1, 2, &ohc);
    first = ogs_pfcp_handle_add_mbs_unicast_parameters(far, &tlv, &cause, &offending);
    add_unicast_tlv(&tlv, id_2, 2, &ohc);
    second = ogs_pfcp_handle_add_mbs_unicast_parameters(far, &tlv, &cause, &offending);
    CHECK(first != NULL && second != NULL && first != second);
    CHECK(ogs_pfcp_mbs_unicast_find(far, 1) == first && ogs_pfcp_mbs_unicast_find(far, 2) == second);
    cause = 0;
    add_unicast_tlv(&tlv, id_1, 2, &ohc);
    CHECK(ogs_pfcp_handle_add_mbs_unicast_parameters(far, &tlv, &cause, &offending) == NULL);
    CHECK(cause == OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT && offending == OGS_PFCP_MBS_UNICAST_PARAMETERS_ID_TYPE);

    /* the Remove names the peer by the ID: it is the peer with that ID, the other stays, and an ID that is not provisioned or no ID is refused */
    memset(&remove, 0, sizeof(remove));
    remove.presence = 1;
    remove.mbs_unicast_parameters_id.presence = 1;
    remove.mbs_unicast_parameters_id.data = (void *)id_2;
    remove.mbs_unicast_parameters_id.len = 2;
    mu = ogs_pfcp_handle_remove_mbs_unicast_parameters(far, &remove, &cause, &offending);
    CHECK(mu == second);
    if (mu)
        ogs_pfcp_mbs_unicast_remove(mu);
    CHECK(ogs_pfcp_mbs_unicast_find(far, 2) == NULL && ogs_pfcp_mbs_unicast_find(far, 1) == first);

    cause = 0;
    remove.mbs_unicast_parameters_id.data = (void *)id_9;
    CHECK(ogs_pfcp_handle_remove_mbs_unicast_parameters(far, &remove, &cause, &offending) == NULL);
    CHECK(cause == OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT && offending == OGS_PFCP_MBS_UNICAST_PARAMETERS_ID_TYPE);
    cause = 0;
    remove.mbs_unicast_parameters_id.presence = 0;
    CHECK(ogs_pfcp_handle_remove_mbs_unicast_parameters(far, &remove, &cause, &offending) == NULL);
    CHECK(cause == OGS_PFCP_CAUSE_MANDATORY_IE_MISSING && offending == OGS_PFCP_MBS_UNICAST_PARAMETERS_ID_TYPE);

done:
    teardown_far(&sess);
}

/* Whether the octets of a built message hold \p want (\p want_len octets) */
static bool wire_has(const ogs_pkbuf_t *pkbuf, const uint8_t *want, size_t want_len)
{
    size_t i;

    for (i = 0; i + want_len <= pkbuf->len; i++)
        if (memcmp((const uint8_t *)pkbuf->data + i, want, want_len) == 0)
            return true;
    return false;
}

/*
 * The MBS Unicast Parameters ID is the IE of the type 309 with the length 2, and in the octets 5 and 6 the value: in the Add MBS
 * Unicast Parameters of an Update FAR it is on the wire as the figure has it.
 *
 * TS 29.244 V19.6.0 clause 8.2.210: "The MBS Unicast Parameters ID IE type shall be encoded as shown in Figure 8.2.210-1. It shall contain a MBS Unicast Parameters ID."
 */
static void test_8ec41ebf89b5_the_mbs_unicast_parameters_id_ie_is_the_type_309_of_the_figure(void)
{
    static const uint8_t id_1234[2] = { 0x12, 0x34 };
    static const uint8_t ie[6] = { 0x01, 0x35, 0x00, 0x02, 0x12, 0x34 };      /* Type = 309, Length = 2, the value */
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));
    ogs_pfcp_message_t *got = NULL;
    ogs_pfcp_outer_header_creation_t ohc;
    ogs_pkbuf_t *pkbuf, *body;
    ogs_pfcp_header_t h;
    ogs_pfcp_tlv_add_mbs_unicast_parameters_t *add;

    CHECK(OGS_PFCP_MBS_UNICAST_PARAMETERS_ID_TYPE == 309);

    message->h.type = OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE;
    message->pfcp_session_modification_request.update_far[0].presence = 1;
    add_unicast_tlv(&message->pfcp_session_modification_request.update_far[0].add_mbs_unicast_parameters[0], id_1234, 2, &ohc);
    pkbuf = ogs_pfcp_build_msg(message);
    CHECK(pkbuf != NULL);
    if (pkbuf) {
        CHECK(wire_has(pkbuf, ie, sizeof(ie)));

        /* and a receiver finds the IE of the type 309 with the value in it */
        body = ogs_pkbuf_alloc(NULL, OGS_PFCP_HEADER_LEN + pkbuf->len);
        memset(&h, 0, sizeof(h));
        h.version = 1;
        h.seid_presence = 1;
        h.type = OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE;
        h.length = htobe16(pkbuf->len + OGS_PFCP_HEADER_LEN - 4);
        ogs_pkbuf_put_data(body, &h, OGS_PFCP_HEADER_LEN);
        ogs_pkbuf_put_data(body, pkbuf->data, pkbuf->len);
        got = ogs_pfcp_parse_msg(body);
        CHECK(got != NULL);
        if (got) {
            add = &got->pfcp_session_modification_request.update_far[0].add_mbs_unicast_parameters[0];
            CHECK(add->presence && add->mbs_unicast_parameters_id.presence && add->mbs_unicast_parameters_id.len == 2);
            CHECK(add->mbs_unicast_parameters_id.len == 2 && memcmp(add->mbs_unicast_parameters_id.data, id_1234, 2) == 0);
            ogs_pfcp_message_free(got);
        }
        ogs_pkbuf_free(body);
        ogs_pkbuf_free(pkbuf);
    }
    ogs_free(message);
}

/* ---------------------------------------------------------------- Apply Action (clause 8.2.26) */

/* The Create FAR of a Session Establishment Request with the Apply Action given, built: the Apply Action IE (type 44, length 2)
 * and its two value octets as they are on the wire; -1 if the IE is not found */
static int apply_action_octets(uint16_t apply_action, uint8_t *octet5, uint8_t *octet6)
{
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));
    ogs_pkbuf_t *pkbuf;
    size_t i;
    int rv = -1;

    message->h.type = OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE;
    message->pfcp_session_establishment_request.create_far[0].presence = 1;
    message->pfcp_session_establishment_request.create_far[0].far_id.presence = 1;
    message->pfcp_session_establishment_request.create_far[0].far_id.u32 = 1;
    message->pfcp_session_establishment_request.create_far[0].apply_action.presence = 1;
    message->pfcp_session_establishment_request.create_far[0].apply_action.u16 = apply_action;
    pkbuf = ogs_pfcp_build_msg(message);
    if (pkbuf) {
        for (i = 0; i + 6 <= pkbuf->len; i++) {
            const uint8_t *p = (const uint8_t *)pkbuf->data + i;

            /* Type = 44, Length = 2 */
            if (p[0] == 0x00 && p[1] == 44 && p[2] == 0x00 && p[3] == 0x02) {
                *octet5 = p[4];
                *octet6 = p[5];
                rv = 0;
                break;
            }
        }
        ogs_pkbuf_free(pkbuf);
    }
    ogs_free(message);
    return rv;
}

/*
 * The octet 6 of the Apply Action has the bit 5 for MBSU, and the bit 4 for FSSM beside it: the flag of the unicast transport is the
 * bit 5 of the second value octet and no other bit of the two octets.
 *
 * TS 29.244 V19.6.0 clause 8.2.26: "The octet 6 shall be encoded as follows:"
 * TS 29.244 V19.6.0 clause 8.2.26: “- Bit 5 – MBSU (Forward and replicate MBS data using Unicast transport): used for 5MBS; when set to "1", this indicates a request to forward and replicate MBS session data towards multiple remote GTP-U peers using unicast transport(see clause 5.34.2).”
 */
static void test_203aa4e31fcd_the_mbsu_flag_is_the_bit_5_of_the_octet_6_of_the_apply_action(void)
{
    uint8_t octet5 = 0xff, octet6 = 0xff;

    CHECK(OGS_PFCP_APPLY_ACTION_MBSU == 0x0010);
    CHECK(apply_action_octets(OGS_PFCP_APPLY_ACTION_MBSU, &octet5, &octet6) == 0);
    CHECK(octet5 == 0x00 && octet6 == 0x10);

    /* FSSM is the bit 4 and another bit of the octet 6 is not MBSU */
    CHECK(apply_action_octets(OGS_PFCP_APPLY_ACTION_FSSM, &octet5, &octet6) == 0);
    CHECK(octet5 == 0x00 && octet6 == 0x08 && (octet6 & 0x10) == 0);
    CHECK(apply_action_octets(OGS_PFCP_APPLY_ACTION_DROP, &octet5, &octet6) == 0);
    CHECK(octet5 == 0x01 && octet6 == 0x00);
}

/*
 * The MBSU flag and the FSSM flag are set together in the octet 6, and the receiver reads both: the two bits are independent.
 *
 * TS 29.244 V19.6.0 clause 8.2.26: “One and only one of the DROP, FORW, BUFF, IPMA, IPMD and (FSSM and/or MBSU) flags shall be set to "1". Both the MBSU flag and the FSSM flag may be set to "1" (to require the MB-UPF to forward MBS session data using both multicast and unicast transports).”
 */
static void test_b16e97fd4b83_the_mbsu_flag_and_the_fssm_flag_may_both_be_set(void)
{
    uint8_t octet5 = 0xff, octet6 = 0xff;
    ogs_pfcp_sess_t sess;
    ogs_pfcp_far_t *far;
    ogs_pfcp_tlv_create_far_t create;
    uint8_t cause = 0;
    uint16_t offending = 0;

    CHECK(apply_action_octets(OGS_PFCP_APPLY_ACTION_FSSM | OGS_PFCP_APPLY_ACTION_MBSU, &octet5, &octet6) == 0);
    CHECK(octet5 == 0x00 && octet6 == 0x18);

    /* the receiver of a Create FAR with both flags keeps both, and no DROP, FORW or BUFF with them */
    setup_far(&sess, &far);
    memset(&create, 0, sizeof(create));
    create.presence = 1;
    create.far_id.presence = 1;
    create.far_id.u32 = 7;
    create.apply_action.presence = 1;
    create.apply_action.u16 = OGS_PFCP_APPLY_ACTION_FSSM | OGS_PFCP_APPLY_ACTION_MBSU;
    far = ogs_pfcp_handle_create_far(&sess, &create, &cause, &offending);
    CHECK(far != NULL);
    if (far) {
        CHECK((far->apply_action & OGS_PFCP_APPLY_ACTION_FSSM) && (far->apply_action & OGS_PFCP_APPLY_ACTION_MBSU));
        CHECK(!(far->apply_action & (OGS_PFCP_APPLY_ACTION_DROP | OGS_PFCP_APPLY_ACTION_FORW | OGS_PFCP_APPLY_ACTION_BUFF)));
    }
    teardown_far(&sess);
}

/* ---------------------------------------------------------------- setup and main */

static const char *test_config =
    "logger:\n"
    "  level: fatal\n"
    "global:\n"
    "  max:\n"
    "    ue: 1024\n";

static int setup(void)
{
    char dir[] = "/tmp/pfcp-ie-rows-test-XXXXXX";
    char path[96];
    FILE *fp;
    const char *argv[] = { "pfcp-ie-rows", "-c", path, NULL };

    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/test.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs(test_config, fp);
    fclose(fp);

    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    unlink(path);
    rmdir(dir);

    ogs_app()->pool.sess = 4;
    ogs_app()->pool.nf = 4;
    ogs_gtp_context_init(ogs_app()->pool.nf * OGS_MAX_NUM_OF_GTPU_RESOURCE);
    ogs_pfcp_context_init();

    /* the GTP-U socket of the MB-UPF, on which the peers of the MBS Unicast Parameters are reached */
    {
        ogs_sockaddr_t *sa = NULL;

        if (ogs_getaddrinfo(&sa, AF_INET, "127.0.0.1", 0, 0) != OGS_OK) return OGS_ERROR;
        ogs_gtp_self()->gtpu_sock = ogs_udp_server(sa, NULL);
        ogs_freeaddrinfo(sa);
        if (!ogs_gtp_self()->gtpu_sock) return OGS_ERROR;
        ogs_gtp_self()->gtpu_port = OGS_GTPV1_U_UDP_PORT;
    }
    return OGS_OK;
}

int main(void)
{
    if (setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the application context\n");
        return 2;
    }

    test_1c87b8e2fa50_one_and_only_one_of_the_v6_v4_and_a_flags_is_set();
    test_1e88af0ca59d_the_r_flag_is_accepted_with_the_v4_or_the_v6_flag_and_not_with_the_a_flag();
    test_3b32d33b07b1_the_address_fields_contain_the_address_values();
    test_44dca1d9e901_the_start_ipv4_address_is_present_if_and_only_if_the_v4_bit_is_set();
    test_bd2a5777cdfe_the_start_ipv6_address_is_present_if_and_only_if_the_v6_bit_is_set();
    test_d771b855c1be_a_range_with_the_v4_bit_has_the_start_and_the_end_ipv4_address();
    test_9391084874b6_a_range_with_the_v6_bit_has_the_start_and_the_end_ipv6_address();
    test_f5a1765b2083_without_the_r_bit_the_end_address_fields_are_not_present();
    test_4f3384472eac_with_the_a_bit_no_ip_address_field_is_included();
    test_aa277a9a8709_the_ip_multicast_address_is_the_ie_of_the_type_191_of_the_figure();
    test_060ff72b6a12_the_tmgi_field_is_present_if_and_only_if_the_tmgi_bit_is_set();
    test_70ec9c896147_the_ssm_field_is_present_if_and_only_if_the_ssmi_bit_is_set();
    test_c6643a16b9ab_the_nid_field_is_present_if_and_only_if_the_nidi_bit_is_set();
    test_93cd5d67b45c_the_ssm_field_is_coded_as_the_octets_10_to_m_of_the_multicast_transport_information();
    test_64a677aded67_the_address_type_and_the_address_length_are_in_each_of_the_two_address_fields();
    test_caaae4bf7466_an_ipv4_address_has_the_address_type_0_and_the_address_length_4();
    test_caec09592fde_an_ipv6_address_has_the_address_type_1_and_the_address_length_16();
    test_d7d7ea3dc7fa_the_address_length_is_a_code_of_6_bits_that_gives_the_length_of_the_address_field();
    test_da7a4ee03e8a_the_address_field_is_an_ipv4_address_or_an_ipv6_address();

    test_00aaf92f15c6_the_mbs_unicast_parameters_id_value_is_an_unsigned16_binary_integer();
    test_538f9ad5e98f_the_mbs_unicast_parameters_id_ie_contains_the_id_that_identifies_the_peer();
    test_8ec41ebf89b5_the_mbs_unicast_parameters_id_ie_is_the_type_309_of_the_figure();
    test_203aa4e31fcd_the_mbsu_flag_is_the_bit_5_of_the_octet_6_of_the_apply_action();
    test_b16e97fd4b83_the_mbsu_flag_and_the_fssm_flag_may_both_be_set();

    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
