/*
 * Unit test of the NAS bit rate conversions: ogs_nas_bitrate_to_uint64(), the unit and value of a GFBR, MFBR or
 * Session-AMBR parameter to bit/s, and ogs_nas_bitrate_from_uint64(), the other way.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test nas-bitrate`.
 */

#include <inttypes.h>

#include "ogs-core.h"
#include "ogs-nas-5gs.h"

static int checks, failures;

#define CHECK_U64(expected, actual) do { \
    uint64_t e_ = (expected), a_ = (actual); \
    checks++; \
    if (e_ != a_) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: expected [%" PRIu64 "] got [%" PRIu64 "]\n", \
                __FILE__, __LINE__, e_, a_); \
    } \
} while (0)

/*
 * The expected bit rates are literals, computed from the unit table of TS 24.501 V19.8.0 (clause 9.11.4.12 for
 * the QoS flow descriptions, clause 9.11.4.14 for the Session-AMBR; the two tables are identical) as
 * value x multiple x 1000^prefix, with the SI prefixes: unit 1 is 1 Kbps, 2 is 4 Kbps, 3 is 16 Kbps, 4 is 64 Kbps,
 * 5 is 256 Kbps, 6 is 1 Mbps, and so on to unit 25, 256 Pbps. The table gives the multiple of each unit and
 * not the base of the prefix; TS 29.571 V19.8.0 Annex A.2 gives x1000 for the same symbols.
 *
 * UNREPRESENTABLE marks the values whose bit rate does not fit in 64 bits (from 1 Pbps on, 65535 steps are more
 * than 2^64 - 1 bit/s); the conversion reports an error and returns 0 for them. For those units the last two
 * rows are the largest value that fits and the next one.
 */
#define UNREPRESENTABLE 0

static const struct {
    uint8_t unit;
    uint16_t value;
    uint64_t bit_rate;
} rows[] = {
    {  1,     1, UINT64_C(1000) },
    {  1, 32768, UINT64_C(32768000) },
    {  1, 65535, UINT64_C(65535000) },
    {  2,     1, UINT64_C(4000) },
    {  2, 32768, UINT64_C(131072000) },
    {  2, 65535, UINT64_C(262140000) },
    {  3,     1, UINT64_C(16000) },
    {  3, 32768, UINT64_C(524288000) },
    {  3, 65535, UINT64_C(1048560000) },
    {  4,     1, UINT64_C(64000) },
    {  4, 32768, UINT64_C(2097152000) },
    {  4, 65535, UINT64_C(4194240000) },
    {  5,     1, UINT64_C(256000) },
    {  5, 32768, UINT64_C(8388608000) },
    {  5, 65535, UINT64_C(16776960000) },
    {  6,     1, UINT64_C(1000000) },
    {  6, 32768, UINT64_C(32768000000) },
    {  6, 65535, UINT64_C(65535000000) },
    {  7,     1, UINT64_C(4000000) },
    {  7, 32768, UINT64_C(131072000000) },
    {  7, 65535, UINT64_C(262140000000) },
    {  8,     1, UINT64_C(16000000) },
    {  8, 32768, UINT64_C(524288000000) },
    {  8, 65535, UINT64_C(1048560000000) },
    {  9,     1, UINT64_C(64000000) },
    {  9, 32768, UINT64_C(2097152000000) },
    {  9, 65535, UINT64_C(4194240000000) },
    { 10,     1, UINT64_C(256000000) },
    { 10, 32768, UINT64_C(8388608000000) },
    { 10, 65535, UINT64_C(16776960000000) },
    { 11,     1, UINT64_C(1000000000) },
    { 11, 32768, UINT64_C(32768000000000) },
    { 11, 65535, UINT64_C(65535000000000) },
    { 12,     1, UINT64_C(4000000000) },
    { 12, 32768, UINT64_C(131072000000000) },
    { 12, 65535, UINT64_C(262140000000000) },
    { 13,     1, UINT64_C(16000000000) },
    { 13, 32768, UINT64_C(524288000000000) },
    { 13, 65535, UINT64_C(1048560000000000) },
    { 14,     1, UINT64_C(64000000000) },
    { 14, 32768, UINT64_C(2097152000000000) },
    { 14, 65535, UINT64_C(4194240000000000) },
    { 15,     1, UINT64_C(256000000000) },
    { 15, 32768, UINT64_C(8388608000000000) },
    { 15, 65535, UINT64_C(16776960000000000) },
    { 16,     1, UINT64_C(1000000000000) },
    { 16, 32768, UINT64_C(32768000000000000) },
    { 16, 65535, UINT64_C(65535000000000000) },
    { 17,     1, UINT64_C(4000000000000) },
    { 17, 32768, UINT64_C(131072000000000000) },
    { 17, 65535, UINT64_C(262140000000000000) },
    { 18,     1, UINT64_C(16000000000000) },
    { 18, 32768, UINT64_C(524288000000000000) },
    { 18, 65535, UINT64_C(1048560000000000000) },
    { 19,     1, UINT64_C(64000000000000) },
    { 19, 32768, UINT64_C(2097152000000000000) },
    { 19, 65535, UINT64_C(4194240000000000000) },
    { 20,     1, UINT64_C(256000000000000) },
    { 20, 32768, UINT64_C(8388608000000000000) },
    { 20, 65535, UINT64_C(16776960000000000000) },
    { 21,     1, UINT64_C(1000000000000000) },
    { 21, 32768, UNREPRESENTABLE },
    { 21, 65535, UNREPRESENTABLE },
    { 21, 18446, UINT64_C(18446000000000000000) },
    { 21, 18447, UNREPRESENTABLE },
    { 22,     1, UINT64_C(4000000000000000) },
    { 22, 32768, UNREPRESENTABLE },
    { 22, 65535, UNREPRESENTABLE },
    { 22,  4611, UINT64_C(18444000000000000000) },
    { 22,  4612, UNREPRESENTABLE },
    { 23,     1, UINT64_C(16000000000000000) },
    { 23, 32768, UNREPRESENTABLE },
    { 23, 65535, UNREPRESENTABLE },
    { 23,  1152, UINT64_C(18432000000000000000) },
    { 23,  1153, UNREPRESENTABLE },
    { 24,     1, UINT64_C(64000000000000000) },
    { 24, 32768, UNREPRESENTABLE },
    { 24, 65535, UNREPRESENTABLE },
    { 24,   288, UINT64_C(18432000000000000000) },
    { 24,   289, UNREPRESENTABLE },
    { 25,     1, UINT64_C(256000000000000000) },
    { 25, 32768, UNREPRESENTABLE },
    { 25, 65535, UNREPRESENTABLE },
    { 25,    72, UINT64_C(18432000000000000000) },
    { 25,    73, UNREPRESENTABLE },
};

/* the value 0 is a bit rate of 0 in every unit */
static void test_value_zero(void)
{
    ogs_nas_bitrate_t br;
    int unit;

    for (unit = OGS_NAS_BR_UNIT_1K; unit <= OGS_NAS_BR_UNIT_256P; unit++) {
        br.unit = unit;
        br.value = 0;
        CHECK_U64(0, ogs_nas_bitrate_to_uint64(&br));
    }
}

/* every defined unit, with the value 1, a middle value and the largest value of the 16-bit field */
static void test_units_and_values(void)
{
    ogs_nas_bitrate_t br;
    size_t i;

    for (i = 0; i < OGS_ARRAY_SIZE(rows); i++) {
        br.unit = rows[i].unit;
        br.value = rows[i].value;
        CHECK_U64(rows[i].bit_rate, ogs_nas_bitrate_to_uint64(&br));
    }
}

/*
 * The bit rate of value 1 for the units 0 to 26, computed from the unit table by tools/gen_unit_expected.py: unit 0
 * is read as unit 1 and every unit above 25 as unit 25.
 */
static const uint64_t unit_one_rates[] = {
    UINT64_C(1000),   /* unit 0 */
    UINT64_C(1000),   /* unit 1 */
    UINT64_C(4000),   /* unit 2 */
    UINT64_C(16000),   /* unit 3 */
    UINT64_C(64000),   /* unit 4 */
    UINT64_C(256000),   /* unit 5 */
    UINT64_C(1000000),   /* unit 6 */
    UINT64_C(4000000),   /* unit 7 */
    UINT64_C(16000000),   /* unit 8 */
    UINT64_C(64000000),   /* unit 9 */
    UINT64_C(256000000),   /* unit 10 */
    UINT64_C(1000000000),   /* unit 11 */
    UINT64_C(4000000000),   /* unit 12 */
    UINT64_C(16000000000),   /* unit 13 */
    UINT64_C(64000000000),   /* unit 14 */
    UINT64_C(256000000000),   /* unit 15 */
    UINT64_C(1000000000000),   /* unit 16 */
    UINT64_C(4000000000000),   /* unit 17 */
    UINT64_C(16000000000000),   /* unit 18 */
    UINT64_C(64000000000000),   /* unit 19 */
    UINT64_C(256000000000000),   /* unit 20 */
    UINT64_C(1000000000000000),   /* unit 21 */
    UINT64_C(4000000000000000),   /* unit 22 */
    UINT64_C(16000000000000000),   /* unit 23 */
    UINT64_C(64000000000000000),   /* unit 24 */
    UINT64_C(256000000000000000),   /* unit 25 */
    UINT64_C(256000000000000000),   /* unit 26 */
};

static uint64_t unit_one_rate(unsigned unit)
{
    /* the units 27 to 255 are read as 256 Pbps like the unit 26 */
    return unit_one_rates[unit < OGS_ARRAY_SIZE(unit_one_rates) ?
        unit : OGS_ARRAY_SIZE(unit_one_rates) - 1];
}

/*
 * Units outside 1 to 25, the function itself. TS 24.501 V19.8.0 clause 9.11.4.12 gives unit 0 the interpretation of
 * 1 Kbps ("In this release of the specifications if received it shall be interpreted as value is incremented in
 * multiples of 1 Kbps.") and for the units 26 to 255 says "Other values shall be interpreted as multiples of
 * 256 Pbps in this version of the protocol."; clause 9.11.4.14 has the same table for the Session-AMBR. A bit rate
 * that does not fit in 64 bits is reported as an error and 0 is returned, as for the units 1 to 25.
 */
static void test_units_outside_the_table(void)
{
    ogs_nas_bitrate_t br;
    unsigned unit;

    for (unit = 0; unit <= 255; unit++) {
        br.unit = unit;
        br.value = 1;
        CHECK_U64(unit_one_rate(unit), ogs_nas_bitrate_to_uint64(&br));
    }

    /* the largest value that fits in 64 bits at 256 Pbps and the next one, and the largest 16-bit value */
    br.unit = 26; br.value = 72;
    CHECK_U64(UINT64_C(18432000000000000000), ogs_nas_bitrate_to_uint64(&br));
    br.unit = 26; br.value = 73;
    CHECK_U64(0, ogs_nas_bitrate_to_uint64(&br));
    br.unit = 255; br.value = 65535;
    CHECK_U64(0, ogs_nas_bitrate_to_uint64(&br));
    br.unit = 0; br.value = 65535;
    CHECK_U64(UINT64_C(65535000), ogs_nas_bitrate_to_uint64(&br));
    br.unit = 0; br.value = 0;
    CHECK_U64(0, ogs_nas_bitrate_to_uint64(&br));
}

/*
 * The QoS flow description as the SMF receives it in a PDU session modification request: the IE is parsed
 * and the unit and value of each rate are converted. QFI 1, "modify existing", E bit 1, four parameters (GFBR
 * uplink, GFBR downlink, MFBR uplink, MFBR downlink), each a unit octet and a two-octet value.
 */
static void test_parsed_description(void)
{
    static const uint8_t ie[] = {
        0x01, 0x60, 0x44,
        OGS_NAX_QOS_FLOW_PARAMETER_ID_GFBR_UPLINK, 3,
            OGS_NAS_BR_UNIT_256M, 0x00, 0x0a,       /* 10 x 256 Mbps */
        OGS_NAX_QOS_FLOW_PARAMETER_ID_GFBR_DOWNLINK, 3,
            OGS_NAS_BR_UNIT_1G, 0x00, 0x0a,         /* 10 x 1 Gbps */
        OGS_NAX_QOS_FLOW_PARAMETER_ID_MFBR_UPLINK, 3,
            OGS_NAS_BR_UNIT_256T, 0xff, 0xff,       /* 65535 x 256 Tbps */
        OGS_NAX_QOS_FLOW_PARAMETER_ID_MFBR_DOWNLINK, 3,
            OGS_NAS_BR_UNIT_1M, 0x12, 0x34          /* 4660 x 1 Mbps */
    };
    ogs_nas_qos_flow_description_t description[OGS_NAS_MAX_NUM_OF_QOS_FLOW_DESCRIPTION];
    ogs_nas_qos_flow_descriptions_t descriptions;

    descriptions.length = sizeof(ie);
    descriptions.buffer = (void *)ie;

    CHECK_U64(1, ogs_nas_parse_qos_flow_descriptions(description, &descriptions));
    CHECK_U64(4, description[0].num_of_parameter);
    CHECK_U64(UINT64_C(2560000000),
            ogs_nas_bitrate_to_uint64(&description[0].param[0].br));
    CHECK_U64(UINT64_C(10000000000),
            ogs_nas_bitrate_to_uint64(&description[0].param[1].br));
    CHECK_U64(UINT64_C(16776960000000000000),
            ogs_nas_bitrate_to_uint64(&description[0].param[2].br));
    CHECK_U64(UINT64_C(4660000000),
            ogs_nas_bitrate_to_uint64(&description[0].param[3].br));
}

/*
 * Through the IE decode entry points. A 5GSM PDU session modification request carries the requested QoS flow
 * descriptions of the UE: ogs_nas_5gsm_decode() decodes the message and ogs_nas_parse_qos_flow_descriptions() is
 * what the SMF calls on the IE (gsm_handle_pdu_session_modification_qos_flow_descriptions()). A bit rate in a unit
 * that the table gives an interpretation must not make the IE refused.
 *
 * description: QFI 1, "modify existing", E bit 1, four parameters (GFBR uplink, GFBR downlink, MFBR uplink, MFBR
 * downlink), each a unit octet and a two-octet value.
 */
static int parse_through_message(const uint8_t *description, uint16_t length,
        ogs_nas_qos_flow_description_t *parsed)
{
    ogs_nas_5gs_message_t message;
    ogs_nas_qos_flow_descriptions_t *ie;
    ogs_pkbuf_t *pkbuf;
    const uint8_t header[] = {
        OGS_NAS_EXTENDED_PROTOCOL_DISCRIMINATOR_5GSM, 5, 1,
        OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST,
        OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_QOS_FLOW_DESCRIPTIONS_TYPE,
        length >> 8, length & 0xff
    };
    int rv = -1;

    memset(parsed, 0, sizeof(*parsed));

    pkbuf = ogs_pkbuf_alloc(NULL, sizeof(header) + length);
    ogs_pkbuf_put_data(pkbuf, header, sizeof(header));
    ogs_pkbuf_put_data(pkbuf, description, length);

    if (ogs_nas_5gsm_decode(&message, pkbuf) == OGS_OK &&
        (message.gsm.pdu_session_modification_request.presencemask &
         OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_QOS_FLOW_DESCRIPTIONS_PRESENT)) {
        ie = &message.gsm.pdu_session_modification_request.requested_qos_flow_descriptions;
        rv = ogs_nas_parse_qos_flow_descriptions(parsed, ie);
    }

    ogs_pkbuf_free(pkbuf);
    return rv;
}

static void test_message_with_units_outside_the_table(void)
{
    /* GFBR uplink unit 0 value 7, GFBR downlink unit 26 value 3, MFBR uplink unit 255 value 72, MFBR downlink unit 0
     * value 65535 */
    static const uint8_t ie[] = {
        0x01, 0x60, 0x44,
        OGS_NAX_QOS_FLOW_PARAMETER_ID_GFBR_UPLINK, 3, 0, 0x00, 0x07,
        OGS_NAX_QOS_FLOW_PARAMETER_ID_GFBR_DOWNLINK, 3, 26, 0x00, 0x03,
        OGS_NAX_QOS_FLOW_PARAMETER_ID_MFBR_UPLINK, 3, 255, 0x00, 0x48,
        OGS_NAX_QOS_FLOW_PARAMETER_ID_MFBR_DOWNLINK, 3, 0, 0xff, 0xff
    };
    ogs_nas_qos_flow_description_t description[OGS_NAS_MAX_NUM_OF_QOS_FLOW_DESCRIPTION];

    CHECK_U64(1, parse_through_message(ie, sizeof(ie), description));
    CHECK_U64(4, description[0].num_of_parameter);
    CHECK_U64(UINT64_C(7000), ogs_nas_bitrate_to_uint64(&description[0].param[0].br));
    CHECK_U64(UINT64_C(768000000000000000), ogs_nas_bitrate_to_uint64(&description[0].param[1].br));
    CHECK_U64(UINT64_C(18432000000000000000), ogs_nas_bitrate_to_uint64(&description[0].param[2].br));
    CHECK_U64(UINT64_C(65535000), ogs_nas_bitrate_to_uint64(&description[0].param[3].br));
}

/*
 * Every unit octet 0 to 255, value 1, in each of the four rate parameters: the IE is parsed (one description,
 * one parameter) and the rate is the one of the unit table.
 */
static void test_message_every_unit_octet(void)
{
    static const uint8_t parameters[] = {
        OGS_NAX_QOS_FLOW_PARAMETER_ID_GFBR_UPLINK, OGS_NAX_QOS_FLOW_PARAMETER_ID_GFBR_DOWNLINK,
        OGS_NAX_QOS_FLOW_PARAMETER_ID_MFBR_UPLINK, OGS_NAX_QOS_FLOW_PARAMETER_ID_MFBR_DOWNLINK
    };
    ogs_nas_qos_flow_description_t description[OGS_NAS_MAX_NUM_OF_QOS_FLOW_DESCRIPTION];
    uint8_t ie[8];
    unsigned unit, p;

    for (p = 0; p < OGS_ARRAY_SIZE(parameters); p++) {
        for (unit = 0; unit <= 255; unit++) {
            ie[0] = 0x01; ie[1] = 0x60; ie[2] = 0x41;
            ie[3] = parameters[p]; ie[4] = 3; ie[5] = unit; ie[6] = 0x00; ie[7] = 0x01;

            CHECK_U64(1, parse_through_message(ie, sizeof(ie), description));
            CHECK_U64(1, description[0].num_of_parameter);
            CHECK_U64(parameters[p], description[0].param[0].identifier);
            CHECK_U64(unit, description[0].param[0].br.unit);
            CHECK_U64(unit_one_rate(unit), ogs_nas_bitrate_to_uint64(&description[0].param[0].br));
        }
    }
}

/*
 * The QoS flow description is passed on as received (the SMF parses the descriptions of the H-SMF and builds them
 * again for the UE, src/smf/gsm-build.c): parse then build gives back the octets, including a unit 0 and a unit
 * above 25.
 */
static void test_parse_then_build_keeps_the_octets(void)
{
    static const uint8_t ie[] = {
        0x01, 0x60, 0x42,
        OGS_NAX_QOS_FLOW_PARAMETER_ID_GFBR_UPLINK, 3, 0, 0x00, 0x07,
        OGS_NAX_QOS_FLOW_PARAMETER_ID_MFBR_DOWNLINK, 3, 200, 0x12, 0x34
    };
    ogs_nas_qos_flow_description_t description[OGS_NAS_MAX_NUM_OF_QOS_FLOW_DESCRIPTION];
    ogs_nas_qos_flow_descriptions_t built;
    int parsed;

    parsed = parse_through_message(ie, sizeof(ie), description);
    CHECK_U64(1, parsed);
    if (parsed != 1)
        return; /* refused, nothing to build */
    CHECK_U64(2, description[0].num_of_parameter);

    CHECK_U64(OGS_OK, ogs_nas_build_qos_flow_descriptions(&built, description, 1));
    CHECK_U64(sizeof(ie), built.length);
    CHECK_U64(0, built.length == sizeof(ie) ? memcmp(built.buffer, ie, sizeof(ie)) : 1);
    ogs_free(built.buffer);
}

/*
 * The Session-AMBR, both directions, in a 5GSM PDU session modification command (IEI 0x2A, length 6, downlink unit
 * and value, uplink unit and value). Received: ogs_nas_5gsm_decode() keeps the unit and value as coded, whatever the
 * unit, and the rate is read as for the QoS flow descriptions. Sent: ogs_nas_bitrate_from_uint64() and
 * ogs_nas_5gsm_encode() produce the octets of the unit table.
 */
static void test_session_ambr(void)
{
    /* downlink unit 0 value 7, uplink unit 26 value 3 */
    static const uint8_t wire[] = {
        OGS_NAS_EXTENDED_PROTOCOL_DISCRIMINATOR_5GSM, 5, 1, OGS_NAS_5GS_PDU_SESSION_MODIFICATION_COMMAND,
        OGS_NAS_5GS_PDU_SESSION_MODIFICATION_COMMAND_SESSION_AMBR_TYPE, 6, 0, 0x00, 0x07, 26, 0x00, 0x03
    };
    static const uint8_t sent[] = {
        OGS_NAS_EXTENDED_PROTOCOL_DISCRIMINATOR_5GSM, 5, 1, OGS_NAS_5GS_PDU_SESSION_MODIFICATION_COMMAND,
        OGS_NAS_5GS_PDU_SESSION_MODIFICATION_COMMAND_SESSION_AMBR_TYPE, 6,
        7, 0x61, 0xa8,      /* 100 Gbps downlink: unit 7 (4 Mbps), value 25000 */
        6, 0x27, 0x10       /* 10 Gbps uplink: unit 6 (1 Mbps), value 10000 */
    };
    ogs_nas_5gs_message_t message, back;
    ogs_nas_session_ambr_t *ambr;
    ogs_pkbuf_t *pkbuf, *encoded;

    pkbuf = ogs_pkbuf_alloc(NULL, sizeof(wire));
    ogs_pkbuf_put_data(pkbuf, wire, sizeof(wire));
    CHECK_U64(OGS_OK, ogs_nas_5gsm_decode(&message, pkbuf));
    CHECK_U64(OGS_NAS_5GS_PDU_SESSION_MODIFICATION_COMMAND_SESSION_AMBR_PRESENT,
            message.gsm.pdu_session_modification_command.presencemask &
            OGS_NAS_5GS_PDU_SESSION_MODIFICATION_COMMAND_SESSION_AMBR_PRESENT);
    ambr = &message.gsm.pdu_session_modification_command.session_ambr;
    CHECK_U64(0, ambr->downlink.unit);
    CHECK_U64(7, ambr->downlink.value);
    CHECK_U64(26, ambr->uplink.unit);
    CHECK_U64(3, ambr->uplink.value);
    CHECK_U64(UINT64_C(7000), ogs_nas_bitrate_to_uint64(&ambr->downlink));
    CHECK_U64(UINT64_C(768000000000000000), ogs_nas_bitrate_to_uint64(&ambr->uplink));
    ogs_pkbuf_free(pkbuf);

    /* sent: 100 Gbps downlink, 10 Gbps uplink */
    memset(&message, 0, sizeof(message));
    message.gsm.h.extended_protocol_discriminator = OGS_NAS_EXTENDED_PROTOCOL_DISCRIMINATOR_5GSM;
    message.gsm.h.pdu_session_identity = 5;
    message.gsm.h.procedure_transaction_identity = 1;
    message.gsm.h.message_type = OGS_NAS_5GS_PDU_SESSION_MODIFICATION_COMMAND;
    message.gsm.pdu_session_modification_command.presencemask |=
        OGS_NAS_5GS_PDU_SESSION_MODIFICATION_COMMAND_SESSION_AMBR_PRESENT;
    ambr = &message.gsm.pdu_session_modification_command.session_ambr;
    ambr->length = 6;
    ogs_nas_bitrate_from_uint64(&ambr->downlink, UINT64_C(100000000000));
    ogs_nas_bitrate_from_uint64(&ambr->uplink, UINT64_C(10000000000));

    encoded = ogs_nas_5gsm_encode(&message);
    CHECK_U64(1, encoded != NULL);
    if (encoded) {
        CHECK_U64(sizeof(sent), encoded->len);
        CHECK_U64(0, encoded->len == sizeof(sent) ? memcmp(encoded->data, sent, sizeof(sent)) : 1);
        CHECK_U64(OGS_OK, ogs_nas_5gsm_decode(&back, encoded));
        ambr = &back.gsm.pdu_session_modification_command.session_ambr;
        CHECK_U64(UINT64_C(100000000000), ogs_nas_bitrate_to_uint64(&ambr->downlink));
        CHECK_U64(UINT64_C(10000000000), ogs_nas_bitrate_to_uint64(&ambr->uplink));
        ogs_pkbuf_free(encoded);
    }
}

/*
 * ogs_nas_bitrate_from_uint64(): the unit and value that express a bit rate.
 *
 * TS 24.501 V19.8.0 clauses 9.11.4.12 and 9.11.4.14 define what a unit and a 16-bit value mean, so a bit rate that a
 * unit and value express exactly must read back as the same bit rate through ogs_nas_bitrate_to_uint64(); that is
 * what the round trip below checks. The text does not say which unit to use when several express the same rate (the
 * finest one is chosen: 4 Kbps is unit 1 value 4, not unit 2 value 1) nor how to round a rate that no unit expresses
 * exactly (it is rounded down in the finest unit whose value fits in 16 bits, as before); the rows pin both.
 *
 * The rows are { bit rate, unit, value }, computed by tools/gen_from_expected.py from the unit table of the
 * specification and python integer arithmetic. The bit rate 0 is not tested: the function asserts on it.
 */
static const struct {
    uint64_t bit_rate;
    uint8_t unit;
    uint16_t value;
} from_rows[] = {
    { UINT64_C(1000),  1,     1 },   /* unit 1 value 1: exact */
    { UINT64_C(32768000),  1, 32768 },   /* unit 1 value 32768: exact */
    { UINT64_C(65535000),  1, 65535 },   /* unit 1 value 65535: exact */
    { UINT64_C(4000),  1,     4 },   /* unit 2 value 1: exact */
    { UINT64_C(131072000),  2, 32768 },   /* unit 2 value 32768: exact */
    { UINT64_C(262140000),  2, 65535 },   /* unit 2 value 65535: exact */
    { UINT64_C(16000),  1,    16 },   /* unit 3 value 1: exact */
    { UINT64_C(524288000),  3, 32768 },   /* unit 3 value 32768: exact */
    { UINT64_C(1048560000),  3, 65535 },   /* unit 3 value 65535: exact */
    { UINT64_C(64000),  1,    64 },   /* unit 4 value 1: exact */
    { UINT64_C(2097152000),  4, 32768 },   /* unit 4 value 32768: exact */
    { UINT64_C(4194240000),  4, 65535 },   /* unit 4 value 65535: exact */
    { UINT64_C(256000),  1,   256 },   /* unit 5 value 1: exact */
    { UINT64_C(8388608000),  5, 32768 },   /* unit 5 value 32768: exact */
    { UINT64_C(16776960000),  5, 65535 },   /* unit 5 value 65535: exact */
    { UINT64_C(1000000),  1,  1000 },   /* unit 6 value 1: exact */
    { UINT64_C(32768000000),  6, 32768 },   /* unit 6 value 32768: exact */
    { UINT64_C(65535000000),  6, 65535 },   /* unit 6 value 65535: exact */
    { UINT64_C(4000000),  1,  4000 },   /* unit 7 value 1: exact */
    { UINT64_C(131072000000),  7, 32768 },   /* unit 7 value 32768: exact */
    { UINT64_C(262140000000),  7, 65535 },   /* unit 7 value 65535: exact */
    { UINT64_C(16000000),  1, 16000 },   /* unit 8 value 1: exact */
    { UINT64_C(524288000000),  8, 32768 },   /* unit 8 value 32768: exact */
    { UINT64_C(1048560000000),  8, 65535 },   /* unit 8 value 65535: exact */
    { UINT64_C(64000000),  1, 64000 },   /* unit 9 value 1: exact */
    { UINT64_C(2097152000000),  9, 32768 },   /* unit 9 value 32768: exact */
    { UINT64_C(4194240000000),  9, 65535 },   /* unit 9 value 65535: exact */
    { UINT64_C(256000000),  2, 64000 },   /* unit 10 value 1: exact */
    { UINT64_C(8388608000000), 10, 32768 },   /* unit 10 value 32768: exact */
    { UINT64_C(16776960000000), 10, 65535 },   /* unit 10 value 65535: exact */
    { UINT64_C(1000000000),  3, 62500 },   /* unit 11 value 1: exact */
    { UINT64_C(32768000000000), 11, 32768 },   /* unit 11 value 32768: exact */
    { UINT64_C(65535000000000), 11, 65535 },   /* unit 11 value 65535: exact */
    { UINT64_C(4000000000),  4, 62500 },   /* unit 12 value 1: exact */
    { UINT64_C(131072000000000), 12, 32768 },   /* unit 12 value 32768: exact */
    { UINT64_C(262140000000000), 12, 65535 },   /* unit 12 value 65535: exact */
    { UINT64_C(16000000000),  5, 62500 },   /* unit 13 value 1: exact */
    { UINT64_C(524288000000000), 13, 32768 },   /* unit 13 value 32768: exact */
    { UINT64_C(1048560000000000), 13, 65535 },   /* unit 13 value 65535: exact */
    { UINT64_C(64000000000),  6, 64000 },   /* unit 14 value 1: exact */
    { UINT64_C(2097152000000000), 14, 32768 },   /* unit 14 value 32768: exact */
    { UINT64_C(4194240000000000), 14, 65535 },   /* unit 14 value 65535: exact */
    { UINT64_C(256000000000),  7, 64000 },   /* unit 15 value 1: exact */
    { UINT64_C(8388608000000000), 15, 32768 },   /* unit 15 value 32768: exact */
    { UINT64_C(16776960000000000), 15, 65535 },   /* unit 15 value 65535: exact */
    { UINT64_C(1000000000000),  8, 62500 },   /* unit 16 value 1: exact */
    { UINT64_C(32768000000000000), 16, 32768 },   /* unit 16 value 32768: exact */
    { UINT64_C(65535000000000000), 16, 65535 },   /* unit 16 value 65535: exact */
    { UINT64_C(4000000000000),  9, 62500 },   /* unit 17 value 1: exact */
    { UINT64_C(131072000000000000), 17, 32768 },   /* unit 17 value 32768: exact */
    { UINT64_C(262140000000000000), 17, 65535 },   /* unit 17 value 65535: exact */
    { UINT64_C(16000000000000), 10, 62500 },   /* unit 18 value 1: exact */
    { UINT64_C(524288000000000000), 18, 32768 },   /* unit 18 value 32768: exact */
    { UINT64_C(1048560000000000000), 18, 65535 },   /* unit 18 value 65535: exact */
    { UINT64_C(64000000000000), 11, 64000 },   /* unit 19 value 1: exact */
    { UINT64_C(2097152000000000000), 19, 32768 },   /* unit 19 value 32768: exact */
    { UINT64_C(4194240000000000000), 19, 65535 },   /* unit 19 value 65535: exact */
    { UINT64_C(256000000000000), 12, 64000 },   /* unit 20 value 1: exact */
    { UINT64_C(8388608000000000000), 20, 32768 },   /* unit 20 value 32768: exact */
    { UINT64_C(16776960000000000000), 20, 65535 },   /* unit 20 value 65535: exact */
    { UINT64_C(1000000000000000), 13, 62500 },   /* unit 21 value 1: exact */
    { UINT64_C(4000000000000000), 14, 62500 },   /* unit 22 value 1: exact */
    { UINT64_C(16000000000000000), 15, 62500 },   /* unit 23 value 1: exact */
    { UINT64_C(64000000000000000), 16, 64000 },   /* unit 24 value 1: exact */
    { UINT64_C(256000000000000000), 17, 64000 },   /* unit 25 value 1: exact */
    { UINT64_C(65536000),  2, 16384 },   /* 65536 Kbps, no longer fits unit 1: exact */
    { UINT64_C(10000000000),  6, 10000 },   /* 10 Gbps: exact */
    { UINT64_C(100000000000),  7, 25000 },   /* 100 Gbps (register row 91): exact */
    { UINT64_C(1001000000),  6,  1001 },   /* 1001 Mbps, exact in 1 Mbps, only inexact in the finer units: exact */
    { UINT64_C(1001000000000), 11,  1001 },   /* 1001 Gbps: exact */
    { UINT64_C(1000000000000000000), 18, 62500 },   /* 1 Ebps = 1000 Pbps: exact */
    { UINT64_C(18446000000000000000), 21, 18446 },   /* 2^64-1 rounded down to 1 Pbps: exact */
    { UINT64_C(1),  1,     0 },   /* 1 bit/s: rounded down */
    { UINT64_C(999),  1,     0 },   /* 999 bit/s: rounded down */
    { UINT64_C(1500),  1,     1 },   /* 1500 bit/s: rounded down */
    { UINT64_C(65535999),  1, 65535 },   /* 65535999 bit/s: rounded down */
    { UINT64_C(65536001),  2, 16384 },   /* 65536001 bit/s: rounded down */
    { UINT64_C(100000000001),  7, 25000 },   /* 100 Gbps + 1 bit/s: rounded down */
    { UINT64_C(10000001000),  5, 39062 },   /* 10 Gbps + 1 Kbps: rounded down */
    { UINT64_C(1001001000),  3, 62562 },   /* 1001 Mbps + 1 Kbps: rounded down */
    { UINT64_C(18446744073709551615), 21, 18446 },   /* 2^64 - 1 bit/s: rounded down */
};

static void test_from_uint64_rows(void)
{
    ogs_nas_bitrate_t br;
    size_t i;

    for (i = 0; i < OGS_ARRAY_SIZE(from_rows); i++) {
        memset(&br, 0, sizeof(br));
        ogs_nas_bitrate_from_uint64(&br, from_rows[i].bit_rate);
        CHECK_U64(from_rows[i].unit, br.unit);
        CHECK_U64(from_rows[i].value, br.value);
    }
}

/*
 * For every unit 1 to 25 and every 16-bit value whose bit rate fits in 64 bits: the bit rate that the pair expresses
 * is converted with ogs_nas_bitrate_from_uint64() and back with ogs_nas_bitrate_to_uint64(), and must come back
 * equal. 1335269 pairs fit (65535 for each of the units 1 to 20, then 18446, 4611, 1152, 288 and 72, from
 * tools/gen_from_expected.py).
 */
#define ROUND_TRIP_PAIRS 1335269

static void test_from_uint64_round_trip(void)
{
    ogs_nas_bitrate_t br, out;
    uint64_t pairs = 0, differ = 0, bad_unit = 0, rate;
    unsigned unit, value;

    for (unit = OGS_NAS_BR_UNIT_1K; unit <= OGS_NAS_BR_UNIT_256P; unit++) {
        for (value = 1; value <= 0xFFFF; value++) {
            br.unit = unit;
            br.value = value;
            rate = ogs_nas_bitrate_to_uint64(&br);
            if (rate == 0)
                continue; /* does not fit in 64 bits */
            pairs++;

            memset(&out, 0, sizeof(out));
            ogs_nas_bitrate_from_uint64(&out, rate);
            if (out.unit < OGS_NAS_BR_UNIT_1K || out.unit > OGS_NAS_BR_UNIT_256P)
                bad_unit++;
            if (ogs_nas_bitrate_to_uint64(&out) != rate) {
                if (differ++ < 5)
                    fprintf(stderr, "round trip: unit %u value %u is %" PRIu64
                            " bit/s, from_uint64 gives unit %u value %u = %" PRIu64 " bit/s\n",
                            unit, value, rate, out.unit, out.value,
                            ogs_nas_bitrate_to_uint64(&out));
            }
        }
    }

    CHECK_U64(ROUND_TRIP_PAIRS, pairs);
    CHECK_U64(0, differ);
    CHECK_U64(0, bad_unit);
}

int main(void)
{
    ogs_core_initialize();
    ogs_log_install_domain(&__ogs_nas_domain, "nas", OGS_LOG_FATAL);

    test_value_zero();
    test_units_and_values();
    test_units_outside_the_table();
    test_parsed_description();
    test_message_with_units_outside_the_table();
    test_message_every_unit_octet();
    test_parse_then_build_keeps_the_octets();
    test_session_ambr();
    test_from_uint64_rows();
    test_from_uint64_round_trip();

    ogs_core_terminate();

    printf("nas-bitrate: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
