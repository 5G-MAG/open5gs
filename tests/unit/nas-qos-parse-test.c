/*
 * Copyright (C) 2026 by 5G-MAG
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

#include "ogs-nas-5gs.h"
#include "core/abts.h"

/*
 * ogs_nas_parse_qos_rules() and ogs_nas_parse_qos_flow_descriptions() return the
 * number of items parsed or the class of the failure. Every IE below is a real
 * byte sequence inside a 5GSM message and goes through ogs_nas_5gsm_decode(), as
 * in the SMF (smf-sm.c), before its value part is parsed.
 */

#define MSG_PSI 1
#define MSG_PTI 9

typedef enum {
    MSG_MODIFICATION_REQUEST,   /* UE to network: Requested QoS rules, Requested QoS flow descriptions */
    MSG_MODIFICATION_COMMAND,   /* network to UE: Authorized QoS rules, Authorized QoS flow descriptions */
    MSG_ESTABLISHMENT_ACCEPT,   /* network to UE: Authorized QoS rules (mandatory), Authorized QoS flow descriptions */
} msg_kind_e;

/* A well-formed QoS rule: create, one packet filter (match-all), precedence 0x10, QFI 9 */
#define VALID_RULE "010006" "21" "300101" "1009"

static int hex(const char *str, uint8_t *out, int size)
{
    int n = (int)strlen(str) / 2;

    ogs_assert(n <= size);
    ogs_hex_from_string(str, out, size);
    return n;
}

/* Decodes a 5GSM message that carries the QoS rules IE (rules != 0) or the QoS flow descriptions IE with the given value part */
static ogs_pkbuf_t *wire_message(msg_kind_e kind, int rules, const char *ie_hex, ogs_nas_5gs_message_t *message)
{
    uint8_t ie[600], buf[700];
    int ie_length = hex(ie_hex, ie, sizeof(ie)), n = 0;
    ogs_pkbuf_t *pkbuf;
    int rv;

    buf[n++] = OGS_NAS_EXTENDED_PROTOCOL_DISCRIMINATOR_5GSM;
    buf[n++] = MSG_PSI;
    buf[n++] = MSG_PTI;
    switch (kind) {
    case MSG_MODIFICATION_REQUEST: buf[n++] = OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST; break;
    case MSG_MODIFICATION_COMMAND: buf[n++] = OGS_NAS_5GS_PDU_SESSION_MODIFICATION_COMMAND; break;
    case MSG_ESTABLISHMENT_ACCEPT: buf[n++] = OGS_NAS_5GS_PDU_SESSION_ESTABLISHMENT_ACCEPT; break;
    }

    if (kind == MSG_ESTABLISHMENT_ACCEPT) {
        uint8_t valid[16];
        int valid_length = hex(VALID_RULE, valid, sizeof(valid));

        buf[n++] = 0x11;                                    /* selected PDU session type IPv4, SSC mode 1 */
        if (rules) {
            buf[n++] = (uint8_t)(ie_length >> 8); buf[n++] = (uint8_t)ie_length;
            memcpy(buf + n, ie, (size_t)ie_length); n += ie_length;
        } else {
            buf[n++] = (uint8_t)(valid_length >> 8); buf[n++] = (uint8_t)valid_length;
            memcpy(buf + n, valid, (size_t)valid_length); n += valid_length;
        }
        buf[n++] = 6;                                       /* Session-AMBR */
        buf[n++] = 6; buf[n++] = 0; buf[n++] = 100; buf[n++] = 6; buf[n++] = 0; buf[n++] = 100;
        if (!rules) {
            buf[n++] = 0x79;
            buf[n++] = (uint8_t)(ie_length >> 8); buf[n++] = (uint8_t)ie_length;
            memcpy(buf + n, ie, (size_t)ie_length); n += ie_length;
        }
    } else {
        buf[n++] = rules ? 0x7A : 0x79;
        buf[n++] = (uint8_t)(ie_length >> 8); buf[n++] = (uint8_t)ie_length;
        memcpy(buf + n, ie, (size_t)ie_length); n += ie_length;
    }

    pkbuf = ogs_pkbuf_alloc(NULL, OGS_MAX_SDU_LEN);
    ogs_assert(pkbuf);
    ogs_pkbuf_put(pkbuf, OGS_MAX_SDU_LEN);
    ogs_pkbuf_trim(pkbuf, n);
    memcpy(pkbuf->data, buf, (size_t)n);

    rv = ogs_nas_5gsm_decode(message, pkbuf);
    ogs_assert(rv == OGS_OK);
    return pkbuf;
}

static int parse_rules_ie(msg_kind_e kind, const char *ie_hex)
{
    ogs_nas_5gs_message_t message;
    ogs_nas_qos_rule_t rules[OGS_NAS_MAX_NUM_OF_QOS_RULE];
    ogs_nas_qos_rules_t *ie = NULL;
    ogs_pkbuf_t *pkbuf = wire_message(kind, 1, ie_hex, &message);
    int rv;

    switch (kind) {
    case MSG_MODIFICATION_REQUEST: ie = &message.gsm.pdu_session_modification_request.requested_qos_rules; break;
    case MSG_MODIFICATION_COMMAND: ie = &message.gsm.pdu_session_modification_command.authorized_qos_rules; break;
    case MSG_ESTABLISHMENT_ACCEPT: ie = &message.gsm.pdu_session_establishment_accept.authorized_qos_rules; break;
    }
    rv = ogs_nas_parse_qos_rules(rules, ie);
    ogs_pkbuf_free(pkbuf);
    return rv;
}

static int parse_descriptions_ie(msg_kind_e kind, const char *ie_hex)
{
    ogs_nas_5gs_message_t message;
    ogs_nas_qos_flow_description_t descriptions[OGS_NAS_MAX_NUM_OF_QOS_FLOW_DESCRIPTION];
    ogs_nas_qos_flow_descriptions_t *ie = NULL;
    ogs_pkbuf_t *pkbuf = wire_message(kind, 0, ie_hex, &message);
    int rv;

    switch (kind) {
    case MSG_MODIFICATION_REQUEST: ie = &message.gsm.pdu_session_modification_request.requested_qos_flow_descriptions; break;
    case MSG_MODIFICATION_COMMAND: ie = &message.gsm.pdu_session_modification_command.authorized_qos_flow_descriptions; break;
    case MSG_ESTABLISHMENT_ACCEPT: ie = &message.gsm.pdu_session_establishment_accept.authorized_qos_flow_descriptions; break;
    }
    rv = ogs_nas_parse_qos_flow_descriptions(descriptions, ie);
    ogs_pkbuf_free(pkbuf);
    return rv;
}

typedef struct {
    const char *name;
    const char *ie;         /* the value part of the IE, hexadecimal */
    int expected;           /* the number parsed, or OGS_NAS_PARSE_ERROR_* */
} qos_case_t;

/* one rule: create, one packet filter whose contents are an IPv6 address and mask of type 0x20 (reserved in the table, accepted by the parser) */
#define IPV6_0X20_RULE "030026" "21" "3021" "20" "20010DB8000000000000000000000001" "FFFFFFFFFFFFFFFF0000000000000000" "2005"
/* eight QoS flow descriptions, each a "delete" of a QFI */
#define EIGHT_DELETE_DESCRIPTIONS "014000" "024000" "034000" "044000" "054000" "064000" "074000" "084000"

#define NINE_DELETE_RULES \
    "300001" "40" "310001" "40" "320001" "40" "330001" "40" "340001" "40" "350001" "40" "360001" "40" "370001" "40" "380001" "40"
#define EIGHT_DELETE_RULES \
    "300001" "40" "310001" "40" "320001" "40" "330001" "40" "340001" "40" "350001" "40" "360001" "40" "370001" "40"
/* one rule: create, one packet filter whose contents are N protocol identifier components (type 0x30, value 6), precedence, QFI */
#define PROTO_COMPONENTS_16 "3006" "3006" "3006" "3006" "3006" "3006" "3006" "3006" "3006" "3006" "3006" "3006" "3006" "3006" "3006" "3006"

static const qos_case_t rules_cases[] = {
    /* well-formed: the number of rules */
    { "create, match-all", VALID_RULE, 1 },
    { "eight delete rules", EIGHT_DELETE_RULES, 8 },
    { "modify and delete packet filters, two identifiers", "010003" "A2" "0102", 1 },
    { "create, IPv4 remote address and mask", "02000E" "21" "3009" "10" "C0A80001" "FFFFFFFF" "2005", 1 },
    { "create, IPv6 remote address and prefix length", "020017" "21" "3012" "21" "20010DB8000000000000000000000001" "40" "2005", 1 },
    { "create, protocol, single port, port range", "02000F" "21" "300A" "3006" "400050" "41" "0050" "01BB" "2005", 1 },
    { "two rules", VALID_RULE "020006" "21" "300101" "1009", 2 },
    { "IPv6 type 0x20 is accepted as before", IPV6_0X20_RULE, 1 },

    /* syntactically incorrect: a value part that violates the rules of clause 9.11.4.13, or a reserved value */
    { "rule announces 9 octets, none follow", "010009", OGS_NAS_PARSE_ERROR_SYNTAX },
    { "length of the rule is 0", "010000", OGS_NAS_PARSE_ERROR_SYNTAX },
    { "rule operation code 000", "01000100", OGS_NAS_PARSE_ERROR_SYNTAX },
    { "rule operation code 111", "010001E0", OGS_NAS_PARSE_ERROR_SYNTAX },
    { "delete with a packet filter", "01000141", OGS_NAS_PARSE_ERROR_SYNTAX },
    { "modify without packet filters, with a packet filter", "010001C1", OGS_NAS_PARSE_ERROR_SYNTAX },
    { "delete with the precedence", "0100024010", OGS_NAS_PARSE_ERROR_SYNTAX },
    { "delete with the precedence and the QFI", "010003401009", OGS_NAS_PARSE_ERROR_SYNTAX },
    { "create without precedence and QFI", "01000120", OGS_NAS_PARSE_ERROR_SYNTAX },
    { "create without QFI", "0100022010", OGS_NAS_PARSE_ERROR_SYNTAX },
    { "create, one octet more than its contents", "010004" "20" "1001FF", OGS_NAS_PARSE_ERROR_SYNTAX },
    { "packet filter without component", "010005" "21" "3000" "1001", OGS_NAS_PARSE_ERROR_SYNTAX },
    { "reserved packet filter component type 0x77", "010006" "21" "3001" "77" "1001", OGS_NAS_PARSE_ERROR_SYNTAX },
    { "IPv4 component with three octets of value", "010009" "21" "3004" "10010203" "1001", OGS_NAS_PARSE_ERROR_SYNTAX },
    { "delete packet filters, three identifiers, one octet", "010002A300", OGS_NAS_PARSE_ERROR_SYNTAX },
    { "packet filter header does not fit in the rule", "0100022130", OGS_NAS_PARSE_ERROR_SYNTAX },
    { "packet filter contents beyond the rule", "010006" "21" "3009" "10010203", OGS_NAS_PARSE_ERROR_SYNTAX },
    { "three octets after a rule: a header whose length is beyond the IE", VALID_RULE "AABBCC", OGS_NAS_PARSE_ERROR_SYNTAX },

    /* a syntax error after an implementation limit or an unsupported value still makes the IE syntactically incorrect */
    { "nine rules, the ninth announces 9 octets", EIGHT_DELETE_RULES "380009", OGS_NAS_PARSE_ERROR_SYNTAX },
    { "nine rules, the ninth has operation code 000", EIGHT_DELETE_RULES "38000100", OGS_NAS_PARSE_ERROR_SYNTAX },
    { "unsupported component, then a reserved one", "01000B" "21" "3006" "6000000001" "77" "1001", OGS_NAS_PARSE_ERROR_SYNTAX },
    { "unsupported type 0x60, then a short value", "01000C" "21" "3007" "6000000001" "10" "01" "1001", OGS_NAS_PARSE_ERROR_SYNTAX },
    { "IPv6 type 0x20, accepted alone, then two octets after the rule", IPV6_0X20_RULE "AABB", OGS_NAS_PARSE_ERROR_SYNTAX },
    { "seventeen components, the seventeenth reserved", "010026" "21" "3021" PROTO_COMPONENTS_16 "77" "1001", OGS_NAS_PARSE_ERROR_SYNTAX },

    /* implementation limits */
    { "nine rules", NINE_DELETE_RULES, OGS_NAS_PARSE_ERROR_LIMIT },
    { "seventeen components in a packet filter", "010027" "21" "3022" PROTO_COMPONENTS_16 "3006" "1001", OGS_NAS_PARSE_ERROR_LIMIT },

    /* assigned values that are not supported */
    { "security parameter index component", "01000A" "21" "3005" "6000000001" "1001", OGS_NAS_PARSE_ERROR_UNSUPPORTED },
    { "(S)RTP multiplexed media identification information component", "010008" "21" "3003" "91AABB" "1001", OGS_NAS_PARSE_ERROR_UNSUPPORTED },
    { "flow label component", "010009" "21" "3004" "80000001" "1001", OGS_NAS_PARSE_ERROR_UNSUPPORTED },

    /* the class met first */
    { "nine rules, then two octets", NINE_DELETE_RULES "AABB", OGS_NAS_PARSE_ERROR_LIMIT },
    { "unsupported component, then two octets", "01000A" "21" "3005" "6000000001" "1001" "AABB", OGS_NAS_PARSE_ERROR_UNSUPPORTED },

    /* no value part, octets that do not make a rule header */
    { "one octet after a rule", VALID_RULE "AA", OGS_NAS_PARSE_ERROR_LENGTH },
    { "two octets after a rule", "300001" "40" "AABB", OGS_NAS_PARSE_ERROR_LENGTH },
    { "value part of 0 octets", "", OGS_NAS_PARSE_ERROR_LENGTH },
};

static const qos_case_t descriptions_cases[] = {
    /* well-formed */
    { "create, 5QI", "01" "20" "41" "010109", 1 },
    { "create, 5QI, GFBR and MFBR", "02" "20" "43" "010109" "02030100C8" "03030100C8", 1 },
    { "delete", "01" "40" "00", 1 },
    { "two descriptions", "01" "20" "41" "010109" "02" "20" "41" "010108", 2 },
    { "eight descriptions", EIGHT_DELETE_DESCRIPTIONS, 8 },

    /* syntactically incorrect */
    { "5QI whose contents are two octets", "01" "20" "41" "01020909", OGS_NAS_PARSE_ERROR_SYNTAX },
    { "parameter announced, none follows", "01" "20" "41", OGS_NAS_PARSE_ERROR_SYNTAX },
    { "parameter identifier without length", "01" "20" "41" "01", OGS_NAS_PARSE_ERROR_SYNTAX },
    { "GFBR announces three octets, one follows", "01" "20" "41" "020300", OGS_NAS_PARSE_ERROR_SYNTAX },
    { "GFBR whose contents are two octets", "01" "20" "41" "02020105", OGS_NAS_PARSE_ERROR_SYNTAX },
    { "averaging window of three octets", "01" "20" "41" "06030000FF", OGS_NAS_PARSE_ERROR_SYNTAX },
    { "averaging window of one octet", "01" "20" "41" "060100", OGS_NAS_PARSE_ERROR_SYNTAX },
    { "EPS bearer identity of two octets", "01" "20" "41" "07020500", OGS_NAS_PARSE_ERROR_SYNTAX },
    { "unknown parameter whose contents are beyond the IE", "01" "20" "41" "08050102", OGS_NAS_PARSE_ERROR_SYNTAX },

    /* a syntax error after an implementation limit or an unsupported value still makes the IE syntactically incorrect */
    { "nine descriptions, the ninth has a 5QI of two octets", EIGHT_DELETE_DESCRIPTIONS "09" "20" "41" "01020909", OGS_NAS_PARSE_ERROR_SYNTAX },
    { "unsupported bit rate unit, then a short parameter", "01" "20" "42" "0203" "000064" "0103", OGS_NAS_PARSE_ERROR_SYNTAX },
    { "unknown parameter, then a 5QI of two octets", "01" "20" "42" "080105" "01020909", OGS_NAS_PARSE_ERROR_SYNTAX },
    { "nine parameters, the ninth a 5QI of two octets", "01" "20" "49" "080100" "080100" "080100" "080100" "080100" "080100" "080100" "080100" "01020909", OGS_NAS_PARSE_ERROR_SYNTAX },

    /* implementation limits */
    { "nine descriptions", EIGHT_DELETE_DESCRIPTIONS "094000", OGS_NAS_PARSE_ERROR_LIMIT },
    { "nine parameters", "01" "20" "49" "010109" "010109" "010109" "010109" "010109" "010109" "010109" "010109" "010109", OGS_NAS_PARSE_ERROR_LIMIT },

    /* a bit rate unit that the table does not assign is interpreted (qos_bit_rate_unit_test), not refused */
    { "bit rate unit 0", "01" "20" "41" "0203" "00000A", 1 },
    { "bit rate unit 26", "01" "20" "41" "0203" "1A000A", 1 },
    { "bit rate unit 255, MFBR downlink", "01" "20" "41" "0503" "FF000A", 1 },
    { "bit rate unit 0, MFBR uplink, GFBR downlink", "01" "20" "42" "0403" "00000A" "0303" "00000A", 1 },
    { "bit rate unit 25, the last the table assigns", "01" "20" "41" "0203" "19000A", 1 },
    { "bit rate unit 26, then a short parameter", "01" "20" "42" "0203" "1A000A" "0103", OGS_NAS_PARSE_ERROR_SYNTAX },
    { "bit rate unit 0 in the ninth description", EIGHT_DELETE_DESCRIPTIONS "09" "20" "41" "0203" "00000A", OGS_NAS_PARSE_ERROR_LIMIT },
    { "unknown parameter identifier 0x08 is discarded", "01" "20" "41" "080105", 1 },
    { "unknown parameter identifier 0x00, no contents", "01" "20" "41" "0000", 1 },
    { "unknown parameter identifier 0xFF, five octets of contents", "01" "20" "41" "FF050102030405", 1 },
    { "unknown parameters among known ones", "01" "20" "44" "080102" "010109" "0000" "0203" "010064", 1 },
    { "only unknown parameters in two descriptions", "01" "20" "42" "080105" "090200" "02" "02" "20" "41" "0A00", 2 },
    { "nine parameters announced, all unknown: the limit is on the number announced", "01" "20" "49" "0800" "0800" "0800" "0800" "0800" "0800" "0800" "0800" "0800", OGS_NAS_PARSE_ERROR_LIMIT },
    { "averaging window is discarded", "01" "20" "41" "06020000", 1 },
    { "EPS bearer identity is discarded", "01" "20" "41" "070150", 1 },
    { "averaging window and EPS bearer identity among known parameters", "01" "20" "44" "010109" "06020064" "070150" "0203010064", 1 },
    { "averaging window, EPS bearer identity and an unknown parameter, in two descriptions", "01" "20" "43" "06020064" "070150" "080105" "02" "20" "41" "06020064", 2 },

    /* the class met first */
    { "nine descriptions, then two octets", EIGHT_DELETE_DESCRIPTIONS "094000" "AABB", OGS_NAS_PARSE_ERROR_LIMIT },
    { "unknown parameter, then two octets", "01" "20" "41" "080105" "AABB", OGS_NAS_PARSE_ERROR_LENGTH },
    { "averaging window, then an unknown parameter and two octets", "01" "20" "42" "06020000" "080105" "AABB", OGS_NAS_PARSE_ERROR_LENGTH },

    /* no value part, octets that do not make a description header */
    { "one octet after a description", "01" "20" "41" "010109" "AA", OGS_NAS_PARSE_ERROR_LENGTH },
    { "two octets after a description", "014000" "AABB", OGS_NAS_PARSE_ERROR_LENGTH },
    { "value part of 0 octets", "", OGS_NAS_PARSE_ERROR_LENGTH },
};

static void check_class(abts_case *tc, const char *what, const char *name, int expected, int actual)
{
    if (expected != actual)
        fprintf(stderr, "%s: %s: expected %d, got %d\n", what, name, expected, actual);
    ABTS_INT_EQUAL(tc, expected, actual);
}

static void qos_rules_class_test(abts_case *tc, void *data)
{
    size_t i;

    for (i = 0; i < sizeof(rules_cases) / sizeof(rules_cases[0]); i++) {
        const qos_case_t *c = &rules_cases[i];

        /* the IE of a PDU SESSION MODIFICATION REQUEST, as the SMF receives it from the UE */
        check_class(tc, "PDU SESSION MODIFICATION REQUEST, Requested QoS rules", c->name, c->expected,
                parse_rules_ie(MSG_MODIFICATION_REQUEST, c->ie));
    }
}

static void qos_flow_descriptions_class_test(abts_case *tc, void *data)
{
    size_t i;

    for (i = 0; i < sizeof(descriptions_cases) / sizeof(descriptions_cases[0]); i++) {
        const qos_case_t *c = &descriptions_cases[i];

        check_class(tc, "PDU SESSION MODIFICATION REQUEST, Requested QoS flow descriptions", c->name, c->expected,
                parse_descriptions_ie(MSG_MODIFICATION_REQUEST, c->ie));
    }
}

/* What the V-SMF of a home-routed session does after the parse (gsm-build.c): the descriptions are built again and the IE is what the UE gets */
static void check_rebuilt(abts_case *tc, const char *name, ogs_nas_qos_flow_description_t *descriptions, int n, const char *expected_hex)
{
    ogs_nas_qos_flow_descriptions_t rebuilt;
    char hexbuf[256];

    ABTS_INT_EQUAL(tc, OGS_OK, ogs_nas_build_qos_flow_descriptions(&rebuilt, descriptions, n));
    ogs_hex_to_ascii(rebuilt.buffer, rebuilt.length, hexbuf, sizeof(hexbuf));
    if (strcasecmp(hexbuf, expected_hex))
        fprintf(stderr, "rebuilt: %s: expected %s, got %s\n", name, expected_hex, hexbuf);
    ABTS_TRUE(tc, !strcasecmp(hexbuf, expected_hex));
    ogs_free(rebuilt.buffer);
}

/* The bit rate unit is kept as clause 9.11.4.12 of TS 24.501 V19.8.0 interprets it: 0 as multiples of 1 kbps, above 25 as multiples of 256 Pbps */
static void qos_bit_rate_unit_test(abts_case *tc, void *data)
{
    static const struct { uint8_t unit; uint8_t stored; uint64_t bps_of_10; } units[] = {
        { 0, OGS_NAS_BR_UNIT_1K, 10ULL * 1000 },
        { 1, OGS_NAS_BR_UNIT_1K, 10ULL * 1000 },
        { 2, OGS_NAS_BR_UNIT_4K, 10ULL * 4 * 1000 },
        /* ogs_nas_bitrate_to_uint64() computes in 32 bits from the unit 256 Mbps on (not part of this change): not checked */
        { 25, OGS_NAS_BR_UNIT_256P, 0 },
        { 26, OGS_NAS_BR_UNIT_256P, 0 },
        { 255, OGS_NAS_BR_UNIT_256P, 0 },
    };
    static const uint8_t ids[] = { OGS_NAX_QOS_FLOW_PARAMETER_ID_GFBR_UPLINK, OGS_NAX_QOS_FLOW_PARAMETER_ID_GFBR_DOWNLINK,
        OGS_NAX_QOS_FLOW_PARAMETER_ID_MFBR_UPLINK, OGS_NAX_QOS_FLOW_PARAMETER_ID_MFBR_DOWNLINK };
    size_t u, k;

    for (u = 0; u < sizeof(units) / sizeof(units[0]); u++) {
        for (k = 0; k < sizeof(ids) / sizeof(ids[0]); k++) {
            char ie[64];
            ogs_nas_5gs_message_t message;
            ogs_nas_qos_flow_description_t descriptions[OGS_NAS_MAX_NUM_OF_QOS_FLOW_DESCRIPTION];
            ogs_pkbuf_t *pkbuf;
            int rv;

            /* QFI 1, create, one parameter: the identifier, 3 octets of contents, the unit and the value 10 */
            snprintf(ie, sizeof(ie), "012041%02X03%02X000A", ids[k], units[u].unit);
            pkbuf = wire_message(MSG_MODIFICATION_REQUEST, 0, ie, &message);
            rv = ogs_nas_parse_qos_flow_descriptions(descriptions,
                    &message.gsm.pdu_session_modification_request.requested_qos_flow_descriptions);
            ogs_pkbuf_free(pkbuf);

            check_class(tc, "bit rate unit", ie, 1, rv);
            if (rv != 1)
                continue;
            ABTS_INT_EQUAL(tc, 1, descriptions[0].num_of_parameter);
            ABTS_INT_EQUAL(tc, ids[k], descriptions[0].param[0].identifier);
            ABTS_INT_EQUAL(tc, units[u].stored, descriptions[0].param[0].br.unit);
            ABTS_INT_EQUAL(tc, 10, descriptions[0].param[0].br.value);
            if (units[u].bps_of_10)
                ABTS_TRUE(tc, ogs_nas_bitrate_to_uint64(&descriptions[0].param[0].br) == units[u].bps_of_10);
            {
                char rebuilt[32];

                snprintf(rebuilt, sizeof(rebuilt), "012041%02X03%02X000A", ids[k], units[u].stored);
                check_rebuilt(tc, ie, descriptions, 1, rebuilt);
            }
        }
    }
}

/* A parameter whose identifier is not specified is discarded: the others are kept, in order, and num_of_parameter counts them */
static void qos_unknown_parameter_is_discarded_test(abts_case *tc, void *data)
{
    /* QFI 1, create, four parameters: unknown 08H with one octet of contents, 5QI 9, unknown 00H without contents, GFBR uplink (unit 1, value 100) */
    const char *ie = "01" "20" "44" "080102" "010109" "0000" "0203" "010064";
    ogs_nas_5gs_message_t message;
    ogs_nas_qos_flow_description_t descriptions[OGS_NAS_MAX_NUM_OF_QOS_FLOW_DESCRIPTION];
    ogs_pkbuf_t *pkbuf;
    int rv;

    pkbuf = wire_message(MSG_MODIFICATION_REQUEST, 0, ie, &message);
    rv = ogs_nas_parse_qos_flow_descriptions(descriptions,
            &message.gsm.pdu_session_modification_request.requested_qos_flow_descriptions);
    ogs_pkbuf_free(pkbuf);

    ABTS_INT_EQUAL(tc, 1, rv);
    ABTS_INT_EQUAL(tc, 1, descriptions[0].identifier);
    ABTS_INT_EQUAL(tc, 2, descriptions[0].num_of_parameter);
    ABTS_INT_EQUAL(tc, OGS_NAX_QOS_FLOW_PARAMETER_ID_5QI, descriptions[0].param[0].identifier);
    ABTS_INT_EQUAL(tc, 9, descriptions[0].param[0].qos_index);
    ABTS_INT_EQUAL(tc, OGS_NAX_QOS_FLOW_PARAMETER_ID_GFBR_UPLINK, descriptions[0].param[1].identifier);
    ABTS_INT_EQUAL(tc, 100, descriptions[0].param[1].br.value);
    ABTS_INT_EQUAL(tc, OGS_NAS_BR_UNIT_1K, descriptions[0].param[1].br.unit);
    /* built again, the IE announces the two parameters that it holds */
    check_rebuilt(tc, ie, descriptions, 1, "012042" "010109" "0203010064");
}

/* The averaging window (06H, two octets) and the EPS bearer identity (07H, one octet) are not supported: discarded after their length is checked */
static void qos_averaging_window_and_eps_bearer_identity_test(abts_case *tc, void *data)
{
    /* QFI 1, create, four parameters: 5QI 9, averaging window 100 ms, EPS bearer identity 5, GFBR downlink (unit 1, value 100) */
    const char *ie = "01" "20" "44" "010109" "06020064" "070150" "0303010064";
    ogs_nas_5gs_message_t message;
    ogs_nas_qos_flow_description_t descriptions[OGS_NAS_MAX_NUM_OF_QOS_FLOW_DESCRIPTION];
    ogs_pkbuf_t *pkbuf;
    int rv;

    pkbuf = wire_message(MSG_MODIFICATION_REQUEST, 0, ie, &message);
    rv = ogs_nas_parse_qos_flow_descriptions(descriptions,
            &message.gsm.pdu_session_modification_request.requested_qos_flow_descriptions);
    ogs_pkbuf_free(pkbuf);

    ABTS_INT_EQUAL(tc, 1, rv);
    ABTS_INT_EQUAL(tc, 2, descriptions[0].num_of_parameter);
    ABTS_INT_EQUAL(tc, OGS_NAX_QOS_FLOW_PARAMETER_ID_5QI, descriptions[0].param[0].identifier);
    ABTS_INT_EQUAL(tc, OGS_NAX_QOS_FLOW_PARAMETER_ID_GFBR_DOWNLINK, descriptions[0].param[1].identifier);
    ABTS_INT_EQUAL(tc, 100, descriptions[0].param[1].br.value);
    check_rebuilt(tc, ie, descriptions, 1, "012042" "010109" "0303010064");
}

/* The IEs of the messages that the network sends to the UE decode and parse as those of the request */
static void qos_ies_of_every_message_test(abts_case *tc, void *data)
{
    static const msg_kind_e network_to_ue[] = { MSG_MODIFICATION_COMMAND, MSG_ESTABLISHMENT_ACCEPT };
    size_t i, k;

    for (k = 0; k < sizeof(network_to_ue) / sizeof(network_to_ue[0]); k++) {
        const char *what = network_to_ue[k] == MSG_MODIFICATION_COMMAND ?
            "PDU SESSION MODIFICATION COMMAND" : "PDU SESSION ESTABLISHMENT ACCEPT";

        for (i = 0; i < sizeof(rules_cases) / sizeof(rules_cases[0]); i++) {
            const qos_case_t *c = &rules_cases[i];

            /* the QoS rules IE of the establishment accept is mandatory: an IE of 0 octets is a length the decoder takes as it is */
            check_class(tc, what, c->name, c->expected, parse_rules_ie(network_to_ue[k], c->ie));
        }
        for (i = 0; i < sizeof(descriptions_cases) / sizeof(descriptions_cases[0]); i++) {
            const qos_case_t *c = &descriptions_cases[i];

            check_class(tc, what, c->name, c->expected, parse_descriptions_ie(network_to_ue[k], c->ie));
        }
    }
}

abts_suite *test_nas_qos_parse(abts_suite *suite)
{
    suite = ADD_SUITE(suite)

    abts_run_test(suite, qos_rules_class_test, NULL);
    abts_run_test(suite, qos_flow_descriptions_class_test, NULL);
    abts_run_test(suite, qos_bit_rate_unit_test, NULL);
    abts_run_test(suite, qos_unknown_parameter_is_discarded_test, NULL);
    abts_run_test(suite, qos_averaging_window_and_eps_bearer_identity_test, NULL);
    abts_run_test(suite, qos_ies_of_every_message_test, NULL);

    return suite;
}
