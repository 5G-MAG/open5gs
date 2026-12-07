/*
 * Unit test of the NAS bit rate conversion ogs_nas_bitrate_to_uint64(): the unit and value of a GFBR, MFBR or
 * Session-AMBR parameter to bit/s.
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
 * Units outside 1 to 25. TS 24.501 V19.8.0 clause 9.11.4.12 gives unit 0 the interpretation of 1 Kbps and says
 * "Other values shall be interpreted as multiples of 256 Pbps in this version of the protocol."; this function
 * returns 0 for them and ogs_nas_bitrate_unit_is_valid() is false. That differs from the table; the QoS flow
 * descriptions parser of this branch stores the unit 0 as 1 Kbps and a unit above 25 as 256 Pbps
 * (nas-qos-parse-test.c), so a parsed bit rate never reaches this function with such a unit, and this test only
 * pins the current result of this function.
 */
static void test_units_outside_the_table(void)
{
    static const uint8_t units[] = { 0, 26, 27, 100, 255 };
    ogs_nas_bitrate_t br;
    size_t i;

    for (i = 0; i < OGS_ARRAY_SIZE(units); i++) {
        br.unit = units[i];
        br.value = 10;
        CHECK_U64(0, ogs_nas_bitrate_to_uint64(&br));
    }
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

int main(void)
{
    ogs_core_initialize();
    ogs_log_install_domain(&__ogs_nas_domain, "nas", OGS_LOG_FATAL);

    test_value_zero();
    test_units_and_values();
    test_units_outside_the_table();
    test_parsed_description();

    ogs_core_terminate();

    printf("nas-bitrate: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
