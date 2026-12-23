/*
 * Unit test of the PFCP Maximum Bit Rate (MBR) and Guaranteed Bit Rate (GBR) values written by
 * ogs_pfcp_build_bitrate(), and of the Create QER and Update QER that carry them.
 *
 * TS 29.244 V19.6.0 clause 8.2.8 (MBR) and clause 8.2.9 (GBR): figures 8.2.8-1 and 8.2.9-1 give the UL value in octets 5
 * to 9 and the DL value in octets 10 to 14, and "The UL/DL MBR fields shall be encoded as kilobits per second
 * (1 kbps = 1000 bps) in binary value." (the GBR clause says the same), a fraction rounded upwards.
 *
 * TS 29.244 V19.6.0 clause 8.2.8: "The range of UL/DL MBR is specified in TS 36.413 [10]." (clause 8.2.9 says the same
 * of the GBR). In bit/s, that range is
 * TS 36.413 V19.2.0 clause 9.2.1.19: "INTEGER (0..10,000,000,000)"
 * followed by the Extended Bit Rate,
 * TS 36.413 V19.2.0 clause 9.2.1.126: "INTEGER (10,000,000,001..4,000,000,000,000, ...)"
 * A bit rate whose value in kbps, rounded upwards, is above 4,000,000,000 is out of that range and has no encoding,
 * although the 5 octets could hold it.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test pfcp-bitrate`.
 */

#include <inttypes.h>

#include "ogs-core.h"
#include "ogs-pfcp.h"

static int checks, failures;

#define CHECK_INT(expected, actual) do { \
    long long e_ = (expected), a_ = (actual); \
    checks++; \
    if (e_ != a_) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: expected [%lld] got [%lld]\n", __FILE__, __LINE__, e_, a_); \
    } \
} while (0)

#define CHECK_TRUE(condition) do { \
    checks++; \
    if (!(condition)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
    } \
} while (0)

/*
 * { uplink bit/s, downlink bit/s, in range, uplink read back, downlink read back, the 10 octets }, computed by
 * tools/gen_pfcp_expected.py from the text above and python integer arithmetic.
 */
static const struct {
    uint64_t uplink, downlink;
    int fits;
    uint64_t read_uplink, read_downlink;
    uint8_t octets[OGS_PFCP_BITRATE_LEN];
} rows[] = {
    { UINT64_C(0), UINT64_C(0), 1, UINT64_C(0), UINT64_C(0), { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 } },   /* 0 and 0 */
    { UINT64_C(1), UINT64_C(1), 1, UINT64_C(1000), UINT64_C(1000), { 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x01 } },   /* 1 bit/s rounds up to 1 kbps */
    { UINT64_C(999), UINT64_C(1000), 1, UINT64_C(1000), UINT64_C(1000), { 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x01 } },   /* 999 bit/s rounds up, 1000 bit/s is 1 kbps */
    { UINT64_C(1001), UINT64_C(1999), 1, UINT64_C(2000), UINT64_C(2000), { 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x02 } },   /* 1001 and 1999 bit/s round up to 2 kbps */
    { UINT64_C(5000000000), UINT64_C(100000000000), 1, UINT64_C(5000000000), UINT64_C(100000000000), { 0x00, 0x00, 0x4c, 0x4b, 0x40, 0x00, 0x05, 0xf5, 0xe1, 0x00 } },   /* 5 Gbps and 100 Gbps */
    { UINT64_C(10000000000), UINT64_C(10000000001), 1, UINT64_C(10000000000), UINT64_C(10000001000), { 0x00, 0x00, 0x98, 0x96, 0x80, 0x00, 0x00, 0x98, 0x96, 0x81 } },   /* the end of the Bit Rate range and the first value of the Extended Bit Rate range */
    { UINT64_C(4000000000000), UINT64_C(4000000000000), 1, UINT64_C(4000000000000), UINT64_C(4000000000000), { 0x00, 0xee, 0x6b, 0x28, 0x00, 0x00, 0xee, 0x6b, 0x28, 0x00 } },   /* the largest value of the range, both directions */
    { UINT64_C(4000000000000), UINT64_C(0), 1, UINT64_C(4000000000000), UINT64_C(0), { 0x00, 0xee, 0x6b, 0x28, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 } },   /* the largest value of the range, uplink */
    { UINT64_C(0), UINT64_C(4000000000000), 1, UINT64_C(0), UINT64_C(4000000000000), { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xee, 0x6b, 0x28, 0x00 } },   /* the largest value of the range, downlink */
    { UINT64_C(4000000000001), UINT64_C(0), 0, UINT64_C(0), UINT64_C(0), { 0 } },   /* one bit/s above the range: rounds up to 4,000,000,001 kbps */
    { UINT64_C(0), UINT64_C(4000000000001), 0, UINT64_C(0), UINT64_C(0), { 0 } },   /* the same, downlink */
    { UINT64_C(4000000001000), UINT64_C(1000), 0, UINT64_C(0), UINT64_C(0), { 0 } },   /* 4,000,000,001 kbps uplink, valid downlink */
    { UINT64_C(5000000000), UINT64_C(4000000001000), 0, UINT64_C(0), UINT64_C(0), { 0 } },   /* valid uplink, 4,000,000,001 kbps downlink */
    { UINT64_C(1099511627775000), UINT64_C(1099511627775000), 0, UINT64_C(0), UINT64_C(0), { 0 } },   /* the largest value of the 5 octets, above the range */
    { UINT64_C(18446744073709551615), UINT64_C(18446744073709551615), 0, UINT64_C(0), UINT64_C(0), { 0 } },   /* 2^64 - 1 bit/s */
    { UINT64_C(2000000000000000), UINT64_C(1000), 0, UINT64_C(0), UINT64_C(0), { 0 } },   /* 2 Pbps uplink: above the range */
};

#define NUM_ROWS ((int)OGS_ARRAY_SIZE(rows))

/* ogs_pfcp_build_bitrate(): the octets, or an error that leaves the buffer as it was */
static void test_build_bitrate(void)
{
    uint8_t buf[OGS_PFCP_BITRATE_LEN];
    ogs_tlv_octet_t octet;
    ogs_pfcp_bitrate_t rate, back;
    int i;

    for (i = 0; i < NUM_ROWS; i++) {
        memset(buf, 0xaa, sizeof(buf));
        memset(&octet, 0, sizeof(octet));
        rate.uplink = rows[i].uplink;
        rate.downlink = rows[i].downlink;

        if (rows[i].fits) {
            CHECK_INT(OGS_PFCP_BITRATE_LEN, ogs_pfcp_build_bitrate(&octet, &rate, buf, sizeof(buf)));
            CHECK_INT(OGS_PFCP_BITRATE_LEN, octet.len);
            CHECK_TRUE(octet.data == buf);
            CHECK_TRUE(memcmp(buf, rows[i].octets, sizeof(buf)) == 0);

            /* the receiving side: the parser reads the octets back as the bit rate rounded up to whole kbps */
            CHECK_INT(OGS_PFCP_BITRATE_LEN, ogs_pfcp_parse_bitrate(&back, &octet));
            CHECK_INT(rows[i].read_uplink, back.uplink);
            CHECK_INT(rows[i].read_downlink, back.downlink);
        } else {
            uint8_t untouched[OGS_PFCP_BITRATE_LEN];

            memset(untouched, 0xaa, sizeof(untouched));
            CHECK_INT(OGS_ERROR, ogs_pfcp_build_bitrate(&octet, &rate, buf, sizeof(buf)));
            CHECK_TRUE(memcmp(buf, untouched, sizeof(buf)) == 0);
        }
    }
}

/*
 * Create QER and Update QER, as the SMF and the SGW-C call them: a bit rate that fits is in the IE with the octets of
 * the table; one that is out of range is not sent (the IE is not present), the other IE and the rest of the QER are as
 * they were. The two IEs are independent: MBR over the range with a valid GBR and the other way round.
 */
static void check_ie(const ogs_tlv_octet_t *ie, const uint8_t *expected_octets)
{
    CHECK_INT(1, ie->presence);
    CHECK_INT(OGS_PFCP_BITRATE_LEN, ie->len);
    if (ie->presence && ie->len == OGS_PFCP_BITRATE_LEN)
        CHECK_TRUE(memcmp(ie->data, expected_octets, OGS_PFCP_BITRATE_LEN) == 0);
}

/* 5 Gbps uplink and 100 Gbps downlink, in the octets of tools/gen_pfcp_expected.py */
static const uint8_t other_rate_octets[OGS_PFCP_BITRATE_LEN] = {
    0x00, 0x00, 0x4c, 0x4b, 0x40, 0x00, 0x05, 0xf5, 0xe1, 0x00
};

static void check_qer(const ogs_pfcp_qer_t *qer, int row, bool row_is_mbr)
{
    ogs_pfcp_tlv_create_qer_t create;
    ogs_pfcp_tlv_update_qer_t update;
    const ogs_tlv_octet_t *row_create, *row_update, *other_create, *other_update;

    memset(&create, 0, sizeof(create));
    ogs_pfcp_build_create_qer(&create, 0, (ogs_pfcp_qer_t *)qer);
    memset(&update, 0, sizeof(update));
    ogs_pfcp_build_update_qer(&update, 0, (ogs_pfcp_qer_t *)qer, OGS_PFCP_MODIFY_QOS_MODIFY);

    CHECK_INT(7, create.qer_id.u32);
    CHECK_INT(7, update.qer_id.u32);

    row_create = row_is_mbr ? &create.maximum_bitrate : &create.guaranteed_bitrate;
    row_update = row_is_mbr ? &update.maximum_bitrate : &update.guaranteed_bitrate;
    other_create = row_is_mbr ? &create.guaranteed_bitrate : &create.maximum_bitrate;
    other_update = row_is_mbr ? &update.guaranteed_bitrate : &update.maximum_bitrate;

    if (rows[row].fits) {
        check_ie(row_create, rows[row].octets);
        check_ie(row_update, rows[row].octets);
    } else {
        CHECK_INT(0, row_create->presence);
        CHECK_INT(0, row_update->presence);
    }
    /* the other IE, which fits, is always sent */
    check_ie(other_create, other_rate_octets);
    check_ie(other_update, other_rate_octets);
}

static void test_qer_builders(void)
{
    ogs_pfcp_qer_t qer;
    int row;

    for (row = 0; row < NUM_ROWS; row++) {
        if (rows[row].uplink == 0 && rows[row].downlink == 0)
            continue; /* a bit rate of 0 is not sent */

        /* the row is the Maximum Bit Rate, the Guaranteed Bit Rate is 5 and 100 Gbps */
        memset(&qer, 0, sizeof(qer));
        qer.id = 7;
        qer.mbr.uplink = rows[row].uplink;
        qer.mbr.downlink = rows[row].downlink;
        qer.gbr.uplink = UINT64_C(5000000000);
        qer.gbr.downlink = UINT64_C(100000000000);
        check_qer(&qer, row, true);

        /* the row is the Guaranteed Bit Rate, the Maximum Bit Rate is 5 and 100 Gbps */
        memset(&qer, 0, sizeof(qer));
        qer.id = 7;
        qer.gbr.uplink = rows[row].uplink;
        qer.gbr.downlink = rows[row].downlink;
        qer.mbr.uplink = UINT64_C(5000000000);
        qer.mbr.downlink = UINT64_C(100000000000);
        check_qer(&qer, row, false);
    }
}

/*
 * On the wire: a PFCP Session Establishment Request with a Create QER is encoded with ogs_pfcp_build_msg() and parsed
 * with ogs_pfcp_parse_msg() as the UPF receives it. A bit rate that is out of range is not on the wire, so it is
 * not read back as another bit rate; the Guaranteed Bit Rate in the same Create QER is.
 */
static ogs_pfcp_message_t *wire_round_trip(ogs_pfcp_qer_t *qer, ogs_pkbuf_t **parsed_pkbuf)
{
    ogs_pfcp_message_t *out, *message;
    ogs_pkbuf_t *built, *with_header;
    uint8_t hdr[8];

    out = ogs_calloc(1, sizeof(*out));
    ogs_assert(out);
    ogs_pfcp_build_create_qer(&out->pfcp_session_establishment_request.create_qer[0], 0, qer);
    out->h.type = OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE;
    built = ogs_pfcp_build_msg(out);
    ogs_free(out);
    if (!built)
        return NULL;

    /* the header: version 1, no SEID, type, length, sequence number */
    hdr[0] = 0x20;
    hdr[1] = OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE;
    hdr[2] = (4 + built->len) >> 8;
    hdr[3] = (4 + built->len) & 0xff;
    hdr[4] = hdr[5] = 0;
    hdr[6] = 1;
    hdr[7] = 0;
    with_header = ogs_pkbuf_alloc(NULL, OGS_MAX_SDU_LEN);
    ogs_assert(with_header);
    ogs_pkbuf_put_data(with_header, hdr, sizeof(hdr));
    ogs_pkbuf_put_data(with_header, built->data, built->len);
    ogs_pkbuf_free(built);

    message = ogs_pfcp_parse_msg(with_header);
    *parsed_pkbuf = with_header;
    return message;
}

static void test_wire(void)
{
    ogs_pfcp_qer_t qer;
    ogs_pfcp_message_t *message;
    ogs_pkbuf_t *pkbuf = NULL;
    ogs_pfcp_bitrate_t rate;
    ogs_pfcp_tlv_create_qer_t *tlv;

    /* both fit: 5 Gbps and 100 Gbps maximum, 1 Mbps and 2 Mbps guaranteed */
    memset(&qer, 0, sizeof(qer));
    qer.id = 3;
    qer.mbr.uplink = UINT64_C(5000000000);
    qer.mbr.downlink = UINT64_C(100000000000);
    qer.gbr.uplink = UINT64_C(1000000);
    qer.gbr.downlink = UINT64_C(2000000);
    message = wire_round_trip(&qer, &pkbuf);
    CHECK_TRUE(message != NULL);
    if (message) {
        tlv = &message->pfcp_session_establishment_request.create_qer[0];
        CHECK_INT(1, tlv->maximum_bitrate.presence);
        CHECK_INT(OGS_PFCP_BITRATE_LEN, ogs_pfcp_parse_bitrate(&rate, &tlv->maximum_bitrate));
        CHECK_INT(UINT64_C(5000000000), rate.uplink);
        CHECK_INT(UINT64_C(100000000000), rate.downlink);
        CHECK_INT(1, tlv->guaranteed_bitrate.presence);
        CHECK_INT(OGS_PFCP_BITRATE_LEN, ogs_pfcp_parse_bitrate(&rate, &tlv->guaranteed_bitrate));
        CHECK_INT(1000000, rate.uplink);
        CHECK_INT(2000000, rate.downlink);
        ogs_pfcp_message_free(message);
    }
    if (pkbuf)
        ogs_pkbuf_free(pkbuf);

    /* the Maximum Bit Rate uplink is 2 Pbps (above 4,000,000,000 kbps, out of range): the IE is not sent, the GBR is */
    qer.mbr.uplink = UINT64_C(2000000000000000);
    pkbuf = NULL;
    message = wire_round_trip(&qer, &pkbuf);
    CHECK_TRUE(message != NULL);
    if (message) {
        tlv = &message->pfcp_session_establishment_request.create_qer[0];
        CHECK_INT(3, tlv->qer_id.u32);
        CHECK_INT(0, tlv->maximum_bitrate.presence);
        CHECK_INT(1, tlv->guaranteed_bitrate.presence);
        CHECK_INT(OGS_PFCP_BITRATE_LEN, ogs_pfcp_parse_bitrate(&rate, &tlv->guaranteed_bitrate));
        CHECK_INT(1000000, rate.uplink);
        CHECK_INT(2000000, rate.downlink);
        ogs_pfcp_message_free(message);
    }
    if (pkbuf)
        ogs_pkbuf_free(pkbuf);
}

/*
 * Case 749facc3dbd3: an Update QER takes away a bit rate with an IE of null length, and the request that is built carries
 * that IE as it is parsed by the UP function (the builder refused an IE of length 0 before).
 * TS 29.244 V19.6.0 clause 5.6.3: "updating the Rule including the IEs to be removed with a null length"
 */
static void test_wire_null_length(void)
{
    ogs_pfcp_message_t *out, *message;
    ogs_pkbuf_t *built, *with_header;
    ogs_pfcp_tlv_update_qer_t *tlv;
    uint8_t hdr[8];

    out = ogs_calloc(1, sizeof(*out));
    ogs_assert(out);
    out->pfcp_session_modification_request.update_qer[0].presence = 1;
    out->pfcp_session_modification_request.update_qer[0].qer_id.presence = 1;
    out->pfcp_session_modification_request.update_qer[0].qer_id.u32 = 3;
    out->pfcp_session_modification_request.update_qer[0].maximum_bitrate.presence = 1;
    out->pfcp_session_modification_request.update_qer[0].maximum_bitrate.len = 0;
    out->pfcp_session_modification_request.update_qer[0].guaranteed_bitrate.presence = 1;
    out->pfcp_session_modification_request.update_qer[0].guaranteed_bitrate.len = 0;
    out->h.type = OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE;
    built = ogs_pfcp_build_msg(out);
    ogs_free(out);
    CHECK_TRUE(built != NULL);
    if (!built)
        return;

    hdr[0] = 0x20;
    hdr[1] = OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE;
    hdr[2] = (4 + built->len) >> 8;
    hdr[3] = (4 + built->len) & 0xff;
    hdr[4] = hdr[5] = 0;
    hdr[6] = 1;
    hdr[7] = 0;
    with_header = ogs_pkbuf_alloc(NULL, OGS_MAX_SDU_LEN);
    ogs_assert(with_header);
    ogs_pkbuf_put_data(with_header, hdr, sizeof(hdr));
    ogs_pkbuf_put_data(with_header, built->data, built->len);
    ogs_pkbuf_free(built);

    message = ogs_pfcp_parse_msg(with_header);
    CHECK_TRUE(message != NULL);
    if (message) {
        tlv = &message->pfcp_session_modification_request.update_qer[0];
        CHECK_INT(3, tlv->qer_id.u32);
        CHECK_INT(1, tlv->maximum_bitrate.presence);
        CHECK_INT(0, tlv->maximum_bitrate.len);
        CHECK_INT(1, tlv->guaranteed_bitrate.presence);
        CHECK_INT(0, tlv->guaranteed_bitrate.len);
        ogs_pfcp_message_free(message);
    }
    ogs_pkbuf_free(with_header);
}

int main(void)
{
    ogs_core_initialize();
    ogs_log_install_domain(&__ogs_pfcp_domain, "pfcp", OGS_LOG_FATAL);

    test_build_bitrate();
    test_qer_builders();
    test_wire();
    test_wire_null_length();

    ogs_core_terminate();

    printf("pfcp-bitrate: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
