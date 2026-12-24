/*
 * Unit test of the bit rates of a UE-requested PDU session modification in the SMF (src/smf): the GFBR and MFBR of a
 * Requested QoS flow descriptions IE, as gsm_check_requested_qos_flow_descriptions() judges them and as
 * gsm_handle_pdu_session_modification_qos_flow_descriptions() applies them. The IE is a real one: it is carried in a
 * PDU SESSION MODIFICATION REQUEST and decoded with ogs_nas_5gsm_decode(), and the session and its QoS flows are made
 * with the functions of the SMF context.
 *
 * TS 24.501 V19.8.0 clause 6.4.2.4.1: "The SMF shall set the 5GSM cause IE of the PDU SESSION MODIFICATION REJECT message to indicate the reason for rejecting the PDU session modification."
 * TS 24.501 V19.8.0 clause B.1: "This 5GSM cause is used by the network if the new 5GS QoS that was indicated in the UE request cannot be accepted."
 * TS 38.413 V19.4.0 clause 9.3.1.4: "INTEGER (0..4,000,000,000,000, …)" (bit/s): the N2 message of the modification
 * carries the rates as a Bit Rate, and ngap_build_pdu_session_resource_modify_request_transfer() asserts the range, so
 * a rate above it that was accepted aborts the SMF.
 *
 * The two entry points of the request are driven as the SMF calls them, gsm_handle_pdu_session_modification_request()
 * (the UE request at the SMF) and smf_nsmf_handle_update_data_in_hsmf() (the UE request relayed to the H-SMF). What
 * they send is caught by wrapping (ld --wrap) the functions that need a peer: smf_sbi_send_sm_context_update_error(),
 * smf_sbi_send_hsmf_update_error() and smf_5gc_pfcp_send_qos_flow_list_modification_request().
 *
 * This file is self-contained (its own main): it runs on its own with `meson test smf-qos-modify`.
 */

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-pfcp.h"
#include "ogs-gtp.h"
#include "ogs-sbi.h"
#include "context.h"
#include "metrics.h"
#include "gsm-build.h"
#include "gsm-handler.h"
#include "nsmf-handler.h"
#include "sbi-path.h"
#include "pfcp-path.h"
#include "ngap-build.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

#define CHECK_U64(expected, actual) do { \
    unsigned long long e_ = (expected), a_ = (actual); \
    checks++; \
    if (e_ != a_) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: expected [%llu] got [%llu]\n", __FILE__, __LINE__, e_, a_); \
    } \
} while (0)

static const char *test_config =
    "logger:\n"
    "  level: fatal\n"
    "global:\n"
    "  max:\n"
    "    ue: 1024\n"
    "smf:\n"
    "  sbi:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "        port: 7777\n"
    "  pfcp:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "    client:\n"
    "      upf:\n"
    "        - address: 127.0.0.7\n"
    "  gtpc:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "  gtpu:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "  session:\n"
    "    - subnet: 10.45.0.0/16\n"
    "      gateway: 10.45.0.1\n"
    "  dns:\n"
    "    - 8.8.8.8\n"
    "  info:\n"
    "    - s_nssai:\n"
    "        - sst: 1\n"
    "          sd: 1\n"
    "          dnn:\n"
    "            - internet\n"
    "      tai:\n"
    "        - plmn_id:\n"
    "            mcc: 001\n"
    "            mnc: 01\n"
    "          tac: 1\n";

static int smf_context_setup(void)
{
    char dir[] = "/tmp/smf-qos-modify-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "smf-qos-modify", "-c", path, NULL };

    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/smf.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs(test_config, fp);
    fclose(fp);

    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    unlink(path);
    rmdir(dir);

    if (ogs_app_parse_local_conf("smf") != OGS_OK) return OGS_ERROR;
    smf_metrics_init();
    ogs_gtp_context_init(ogs_app()->pool.nf * OGS_MAX_NUM_OF_GTPU_RESOURCE);
    ogs_pfcp_context_init();
    ogs_sbi_context_init(OpenAPI_nf_type_SMF);
    smf_context_init();
    if (ogs_gtp_context_parse_config("smf", "upf") != OGS_OK) return OGS_ERROR;
    if (ogs_pfcp_context_parse_config("smf", "upf") != OGS_OK) return OGS_ERROR;
    if (ogs_sbi_context_parse_config("smf", "nrf", "scp") != OGS_OK) return OGS_ERROR;
    if (smf_context_parse_config() != OGS_OK) return OGS_ERROR;

    {
        ogs_socknode_t *node = ogs_list_first(&ogs_pfcp_self()->pfcp_list);
        if (!node) return OGS_ERROR;
        ogs_pfcp_self()->pfcp_addr = node->addr;
    }
    return OGS_OK;
}

/*
 * { unit octet, value, accepted, the rate when accepted }, from tools/gen_smf_qos_expected.py (python integer
 * arithmetic, from the unit table of TS 24.501 clause 9.11.4.12 and the range of TS 38.413 clause 9.3.1.4).
 */
static const struct {
    uint8_t unit;
    uint16_t value;
    int accepted;
    uint64_t rate;
} rows[] = {
    { 1, 1, 1, UINT64_C(1000) },   /* 1 Kbps */
    { 0, 5, 1, UINT64_C(5000) },   /* unit 0 is read as 1 Kbps: 5 Kbps */
    { 0, 0, 1, UINT64_C(0) },   /* unit 0, value 0 */
    { 25, 0, 1, UINT64_C(0) },   /* unit 25, value 0 */
    { 6, 100, 1, UINT64_C(100000000) },   /* 100 Mbps */
    { 11, 3999, 1, UINT64_C(3999000000000) },   /* 3999 Gbps */
    { 11, 4000, 1, UINT64_C(4000000000000) },   /* 4000 Gbps: the end of the range */
    { 16, 4, 1, UINT64_C(4000000000000) },   /* 4 x 1 Tbps: the end of the range */
    { 17, 1, 1, UINT64_C(4000000000000) },   /* 4 Tbps: the end of the range */
    { 11, 4001, 0, UINT64_C(0) },   /* 4001 Gbps: one Gbps above the range */
    { 17, 2, 0, UINT64_C(0) },   /* 8 Tbps */
    { 21, 1, 0, UINT64_C(0) },   /* 1 Pbps */
    { 25, 72, 0, UINT64_C(0) },   /* 72 x 256 Pbps, fits 64 bits, above the range */
    { 25, 73, 0, UINT64_C(0) },   /* 73 x 256 Pbps, does not fit 64 bits */
    { 26, 1, 0, UINT64_C(0) },   /* unit 26 is read as 256 Pbps */
    { 255, 65535, 0, UINT64_C(0) },   /* unit 255 value 65535 */
};

#define NUM_ROWS ((int)OGS_ARRAY_SIZE(rows))

static const uint8_t rate_ids[4] = {
    OGS_NAX_QOS_FLOW_PARAMETER_ID_GFBR_UPLINK, OGS_NAX_QOS_FLOW_PARAMETER_ID_GFBR_DOWNLINK,
    OGS_NAX_QOS_FLOW_PARAMETER_ID_MFBR_UPLINK, OGS_NAX_QOS_FLOW_PARAMETER_ID_MFBR_DOWNLINK
};

/* the rate of the parameters other than the one under test: 1 Mbps (unit 6, value 1) */
#define OTHER_UNIT 6
#define OTHER_VALUE 1
#define OTHER_RATE UINT64_C(1000000)

static int psi_counter;

/* a UE with a PDU session and `n` QoS flows, each with the 5QI and ARP that the N2 message needs */
static smf_sess_t *make_session(int n, smf_bearer_t **flows)
{
    char supi[32];
    smf_ue_t *ue;
    smf_sess_t *sess;
    int i;

    snprintf(supi, sizeof(supi), "imsi-00101%010d", ++psi_counter);
    ue = smf_ue_add_by_supi(supi);
    if (!ue) return NULL;
    sess = smf_sess_add_by_psi(ue, 5);
    if (!sess) return NULL;
    sess->session.name = ogs_strdup("internet");

    for (i = 0; i < n; i++) {
        flows[i] = smf_qos_flow_add(sess);
        if (!flows[i]) return NULL;
        flows[i]->qos.index = 5;
        flows[i]->qos.arp.priority_level = 8;
        flows[i]->qos.arp.pre_emption_capability = OGS_5GC_PRE_EMPTION_DISABLED;
        flows[i]->qos.arp.pre_emption_vulnerability = OGS_5GC_PRE_EMPTION_DISABLED;
    }
    ogs_list_init(&sess->qos_flow_to_modify_list);
    return sess;
}

/*
 * A PDU SESSION MODIFICATION REQUEST decoded as the SMF receives it: `extra` (IEs that come first, may be empty)
 * and the Requested QoS flow descriptions IE with the content `ie`.
 */
static ogs_pkbuf_t *decode_request_ex(const uint8_t *extra, unsigned extra_length,
        const uint8_t *ie, unsigned length, ogs_nas_5gs_message_t *message)
{
    uint8_t hdr[4], iei[3];
    ogs_pkbuf_t *pkbuf;

    hdr[0] = OGS_NAS_EXTENDED_PROTOCOL_DISCRIMINATOR_5GSM;
    hdr[1] = 5;
    hdr[2] = 1;
    hdr[3] = OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST;
    iei[0] = OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_QOS_FLOW_DESCRIPTIONS_TYPE;
    iei[1] = length >> 8;
    iei[2] = length & 0xff;
    pkbuf = ogs_pkbuf_alloc(NULL, sizeof(hdr) + extra_length + sizeof(iei) + length);
    ogs_pkbuf_put_data(pkbuf, hdr, sizeof(hdr));
    if (extra_length)
        ogs_pkbuf_put_data(pkbuf, extra, extra_length);
    ogs_pkbuf_put_data(pkbuf, iei, sizeof(iei));
    ogs_pkbuf_put_data(pkbuf, ie, length);
    memset(message, 0, sizeof(*message));
    if (ogs_nas_5gsm_decode(message, pkbuf) != OGS_OK ||
        !(message->gsm.pdu_session_modification_request.presencemask &
          OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_QOS_FLOW_DESCRIPTIONS_PRESENT)) {
        ogs_pkbuf_free(pkbuf);
        return NULL;
    }
    return pkbuf;
}

static ogs_pkbuf_t *decode_request(const uint8_t *ie, unsigned length, ogs_nas_5gs_message_t *message)
{
    return decode_request_ex(NULL, 0, ie, length, message);
}

static unsigned put_rate_parameter(uint8_t *ie, unsigned n, uint8_t id, uint8_t unit, uint16_t value)
{
    ie[n++] = id;
    ie[n++] = 3;
    ie[n++] = unit;
    ie[n++] = value >> 8;
    ie[n++] = value & 0xff;
    return n;
}

/* one description of the QoS flow `qfi`: "modify existing", the four rate parameters */
static unsigned put_description(uint8_t *ie, unsigned n, uint8_t qfi, int under_test, uint8_t unit, uint16_t value)
{
    int p;

    ie[n++] = qfi;
    ie[n++] = 0x60;
    ie[n++] = 0x44;
    for (p = 0; p < 4; p++) {
        if (p == under_test)
            n = put_rate_parameter(ie, n, rate_ids[p], unit, value);
        else
            n = put_rate_parameter(ie, n, rate_ids[p], OTHER_UNIT, OTHER_VALUE);
    }
    return n;
}

static uint64_t stored_rate(const smf_bearer_t *flow, int p)
{
    switch (p) {
    case 0: return flow->qos.gbr.uplink;
    case 1: return flow->qos.gbr.downlink;
    case 2: return flow->qos.mbr.uplink;
    default: return flow->qos.mbr.downlink;
    }
}

/*
 * One rate parameter of one description at a time, for each of the four parameters and each row: the check accepts
 * or refuses the IE; an accepted IE is applied by the handler, the rate is the stored one and the N2 message of the
 * modification is built; a refused IE leaves the cause #37 and the QoS flow as it was.
 */
static void test_each_rate(void)
{
    int p, r;

    for (p = 0; p < 4; p++) {
        for (r = 0; r < NUM_ROWS; r++) {
            smf_bearer_t *flow[1];
            smf_sess_t *sess = make_session(1, flow);
            ogs_nas_5gs_message_t message;
            ogs_pkbuf_t *pkbuf;
            uint8_t ie[3 + 4 * 5];
            unsigned n;
            uint8_t cause = OGS_5GSM_CAUSE_INVALID_MANDATORY_INFORMATION;
            uint64_t pfcp_flags = 0;
            ogs_nas_qos_flow_descriptions_t *descriptions;

            CHECK(sess != NULL);
            if (!sess) return;

            n = put_description(ie, 0, flow[0]->qfi, p, rows[r].unit, rows[r].value);
            pkbuf = decode_request(ie, n, &message);
            CHECK(pkbuf != NULL);
            if (!pkbuf) continue;
            descriptions = &message.gsm.pdu_session_modification_request.requested_qos_flow_descriptions;

            if (rows[r].accepted) {
                int q;
                ogs_pkbuf_t *n2;

                CHECK_U64(OGS_OK, gsm_check_requested_qos_flow_descriptions(sess, descriptions, &cause));
                CHECK_U64(OGS_5GSM_CAUSE_INVALID_MANDATORY_INFORMATION, cause);

                CHECK_U64(OGS_OK, gsm_handle_pdu_session_modification_qos_flow_descriptions(
                        sess, descriptions, &pfcp_flags));
                CHECK((pfcp_flags & OGS_PFCP_MODIFY_QOS_MODIFY) != 0);
                CHECK_U64(1, ogs_list_count(&sess->qos_flow_to_modify_list));
                for (q = 0; q < 4; q++)
                    CHECK_U64(q == p ? rows[r].rate : OTHER_RATE, stored_rate(flow[0], q));

                /* the N2 message of the modification command (n4-handler.c, UE requested) */
                n2 = ngap_build_pdu_session_resource_modify_request_transfer(sess, true, NULL);
                CHECK(n2 != NULL);
                if (n2) ogs_pkbuf_free(n2);
            } else {
                int q;

                CHECK_U64(OGS_ERROR, gsm_check_requested_qos_flow_descriptions(sess, descriptions, &cause));
                CHECK_U64(OGS_5GSM_CAUSE_5GS_QOS_NOT_ACCEPTED, cause);
                for (q = 0; q < 4; q++)
                    CHECK_U64(0, stored_rate(flow[0], q));
                CHECK_U64(0, ogs_list_count(&sess->qos_flow_to_modify_list));
            }
            ogs_pkbuf_free(pkbuf);
        }
    }
}

/* several descriptions in one IE: one rate that is not accepted anywhere in the IE refuses the IE */
static void test_two_descriptions(void)
{
    smf_bearer_t *flow[2];
    smf_sess_t *sess = make_session(2, flow);
    ogs_nas_5gs_message_t message;
    ogs_pkbuf_t *pkbuf;
    uint8_t ie[2 * (3 + 4 * 5)];
    unsigned n;
    uint8_t cause;
    ogs_nas_qos_flow_descriptions_t *descriptions;

    CHECK(sess != NULL);
    if (!sess) return;
    CHECK(flow[0]->qfi != flow[1]->qfi);

    /* both acceptable: 4 Tbps (the end of the range) and 1 Kbps */
    n = put_description(ie, 0, flow[0]->qfi, 2, 17, 1);
    n = put_description(ie, n, flow[1]->qfi, 3, 1, 1);
    pkbuf = decode_request(ie, n, &message);
    CHECK(pkbuf != NULL);
    if (pkbuf) {
        descriptions = &message.gsm.pdu_session_modification_request.requested_qos_flow_descriptions;
        cause = 0;
        CHECK_U64(OGS_OK, gsm_check_requested_qos_flow_descriptions(sess, descriptions, &cause));
        CHECK_U64(0, cause);
        ogs_pkbuf_free(pkbuf);
    }

    /* the second not acceptable (8 Tbps MFBR downlink) after an acceptable first */
    n = put_description(ie, 0, flow[0]->qfi, 2, 17, 1);
    n = put_description(ie, n, flow[1]->qfi, 3, 17, 2);
    pkbuf = decode_request(ie, n, &message);
    CHECK(pkbuf != NULL);
    if (pkbuf) {
        descriptions = &message.gsm.pdu_session_modification_request.requested_qos_flow_descriptions;
        cause = 0;
        CHECK_U64(OGS_ERROR, gsm_check_requested_qos_flow_descriptions(sess, descriptions, &cause));
        CHECK_U64(OGS_5GSM_CAUSE_5GS_QOS_NOT_ACCEPTED, cause);
        CHECK_U64(0, flow[0]->qos.mbr.uplink);
        ogs_pkbuf_free(pkbuf);
    }

    /* the first not acceptable (unit 25 value 73 does not fit 64 bits) before an acceptable second */
    n = put_description(ie, 0, flow[0]->qfi, 0, 25, 73);
    n = put_description(ie, n, flow[1]->qfi, 3, 1, 1);
    pkbuf = decode_request(ie, n, &message);
    CHECK(pkbuf != NULL);
    if (pkbuf) {
        descriptions = &message.gsm.pdu_session_modification_request.requested_qos_flow_descriptions;
        cause = 0;
        CHECK_U64(OGS_ERROR, gsm_check_requested_qos_flow_descriptions(sess, descriptions, &cause));
        CHECK_U64(OGS_5GSM_CAUSE_5GS_QOS_NOT_ACCEPTED, cause);
        ogs_pkbuf_free(pkbuf);
    }
}

/*
 * The 5QI parameter is not a rate and is not judged, whatever its octet says: the IE is parsed (one description, two
 * parameters) and the check accepts it. An IE that the parser refuses (here a rate parameter of 2 octets, not 3)
 * is not judged by the check, which leaves the cause as it was; the handler that applies the request refuses it.
 */
static void test_other_parameters_and_unparsable_ie(void)
{
    smf_bearer_t *flow[1];
    smf_sess_t *sess = make_session(1, flow);
    ogs_nas_5gs_message_t message;
    ogs_pkbuf_t *pkbuf;
    ogs_nas_qos_flow_descriptions_t *descriptions;
    ogs_nas_qos_flow_description_t parsed[OGS_NAS_MAX_NUM_OF_QOS_FLOW_DESCRIPTION];
    uint8_t ie[16];
    unsigned n = 0;
    uint8_t cause = 0;
    uint64_t pfcp_flags = 0;

    CHECK(sess != NULL);
    if (!sess) return;

    ie[n++] = flow[0]->qfi;
    ie[n++] = 0x60;
    ie[n++] = 0x42;                             /* two parameters */
    ie[n++] = OGS_NAX_QOS_FLOW_PARAMETER_ID_5QI;
    ie[n++] = 1;
    ie[n++] = 0xff;
    n = put_rate_parameter(ie, n, OGS_NAX_QOS_FLOW_PARAMETER_ID_GFBR_UPLINK, 1, 1);
    pkbuf = decode_request(ie, n, &message);
    CHECK(pkbuf != NULL);
    if (pkbuf) {
        descriptions = &message.gsm.pdu_session_modification_request.requested_qos_flow_descriptions;
        CHECK_U64(1, ogs_nas_parse_qos_flow_descriptions(parsed, descriptions));
        CHECK_U64(2, parsed[0].num_of_parameter);
        CHECK_U64(OGS_OK, gsm_check_requested_qos_flow_descriptions(sess, descriptions, &cause));
        CHECK_U64(0, cause);
        ogs_pkbuf_free(pkbuf);
    }

    /* a rate parameter whose length is not 3 octets is refused by the parser, on every branch */
    n = 0;
    ie[n++] = flow[0]->qfi;
    ie[n++] = 0x60;
    ie[n++] = 0x41;
    ie[n++] = OGS_NAX_QOS_FLOW_PARAMETER_ID_GFBR_UPLINK;
    ie[n++] = 2;
    ie[n++] = 0x00;
    ie[n++] = 0x01;
    pkbuf = decode_request(ie, n, &message);
    CHECK(pkbuf != NULL);
    if (pkbuf) {
        descriptions = &message.gsm.pdu_session_modification_request.requested_qos_flow_descriptions;
        CHECK(ogs_nas_parse_qos_flow_descriptions(parsed, descriptions) <= 0);   /* 0 or an error, by branch */
        cause = 0;
        CHECK_U64(OGS_OK, gsm_check_requested_qos_flow_descriptions(sess, descriptions, &cause));
        CHECK_U64(0, cause);
        CHECK_U64(OGS_ERROR, gsm_handle_pdu_session_modification_qos_flow_descriptions(
                sess, descriptions, &pfcp_flags));
        ogs_pkbuf_free(pkbuf);
    }
}

/* what the wrapped senders were given */
static struct {
    int errors;                 /* smf_sbi_send_sm_context_update_error() */
    int status;
    ogs_pkbuf_t *n1smbuf;
    int hsmf_errors;            /* smf_sbi_send_hsmf_update_error() */
    int hsmf_status;
    int hsmf_cause;
    int pfcp_requests;          /* smf_5gc_pfcp_send_qos_flow_list_modification_request() */
    uint64_t pfcp_flags;
} sent;

void __wrap_smf_sbi_send_sm_context_update_error(
        ogs_sbi_stream_t *stream, int status, ogs_sbi_app_errno_e err, const char *title, const char *detail,
        ogs_pkbuf_t *n1smbuf, ogs_pkbuf_t *n2smbuf, OpenAPI_n2_sm_info_type_e n2_sm_info_type,
        OpenAPI_up_cnx_state_e up_cnx_state);
void __wrap_smf_sbi_send_hsmf_update_error(
        ogs_sbi_stream_t *stream, int status, ogs_sbi_app_errno_e err, int n1SmCause, const char *title,
        const char *detail, ogs_pkbuf_t *n1SmBufToUe);
int __wrap_smf_5gc_pfcp_send_qos_flow_list_modification_request(
        smf_sess_t *sess, ogs_sbi_stream_t *stream, uint64_t flags, ogs_time_t duration);

void __wrap_smf_sbi_send_sm_context_update_error(
        ogs_sbi_stream_t *stream, int status, ogs_sbi_app_errno_e err, const char *title, const char *detail,
        ogs_pkbuf_t *n1smbuf, ogs_pkbuf_t *n2smbuf, OpenAPI_n2_sm_info_type_e n2_sm_info_type,
        OpenAPI_up_cnx_state_e up_cnx_state)
{
    sent.errors++;
    sent.status = status;
    if (sent.n1smbuf) ogs_pkbuf_free(sent.n1smbuf);
    sent.n1smbuf = n1smbuf;
    if (n2smbuf) ogs_pkbuf_free(n2smbuf);
}

void __wrap_smf_sbi_send_hsmf_update_error(
        ogs_sbi_stream_t *stream, int status, ogs_sbi_app_errno_e err, int n1SmCause, const char *title,
        const char *detail, ogs_pkbuf_t *n1SmBufToUe)
{
    sent.hsmf_errors++;
    sent.hsmf_status = status;
    sent.hsmf_cause = n1SmCause;
    if (n1SmBufToUe) ogs_pkbuf_free(n1SmBufToUe);
}

int __wrap_smf_5gc_pfcp_send_qos_flow_list_modification_request(
        smf_sess_t *sess, ogs_sbi_stream_t *stream, uint64_t flags, ogs_time_t duration)
{
    sent.pfcp_requests++;
    sent.pfcp_flags = flags;
    return OGS_OK;
}

static void forget_sent(void)
{
    if (sent.n1smbuf) ogs_pkbuf_free(sent.n1smbuf);
    memset(&sent, 0, sizeof(sent));
}

/*
 * The N1 SM information of a PDU SESSION MODIFICATION REQUEST as the H-SMF reads it (gsmue_decode_n1_sm_info() takes
 * the octets from the message type on): the message type and the IE.
 */
static ogs_pkbuf_t *n1_sm_information(const uint8_t *ie, unsigned length)
{
    uint8_t hdr[4];
    ogs_pkbuf_t *pkbuf;

    hdr[0] = OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST;
    hdr[1] = OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_QOS_FLOW_DESCRIPTIONS_TYPE;
    hdr[2] = length >> 8;
    hdr[3] = length & 0xff;
    pkbuf = ogs_pkbuf_alloc(NULL, sizeof(hdr) + length);
    ogs_pkbuf_put_data(pkbuf, hdr, sizeof(hdr));
    ogs_pkbuf_put_data(pkbuf, ie, length);
    return pkbuf;
}

/*
 * The UE request at the SMF. Two QoS flows. The accepted request has one description (a UE request modifies one QoS
 * flow), 4 Tbps as the MFBR uplink: it is applied and the PFCP modification is sent for the UE-requested QoS
 * modification. The refused request has the first description acceptable and the second one with the rate under test;
 * it is answered with the PDU SESSION MODIFICATION REJECT with the
 * 5GSM cause #37, nothing is sent to the UPF, nothing of it is applied (not the acceptable first description either),
 * and the function returns OGS_OK: the state machine of the PDU session then stays where it is (an error return
 * puts it in the exception state, which clears the session).
 */
static void test_ue_request_entry(void)
{
    static const struct { uint8_t unit; uint16_t value; int accepted; } cases[] = {
        { 0, 0, 1 },        /* accepted: one description, 4 Tbps (the end of the range) */
        { 17, 2, 0 },       /* 8 Tbps */
        { 25, 73, 0 },      /* does not fit 64 bits */
        { 26, 1, 0 },       /* unit 26 is read as 256 Pbps */
    };
    int c;

    for (c = 0; c < (int)OGS_ARRAY_SIZE(cases); c++) {
        smf_bearer_t *flow[2];
        smf_sess_t *sess = make_session(2, flow);
        ogs_nas_5gs_message_t message;
        ogs_pkbuf_t *pkbuf;
        uint8_t ie[2 * (3 + 4 * 5)];
        unsigned n;

        CHECK(sess != NULL);
        if (!sess) return;

        /* a UE request modifies one QoS flow: the accepted case has one description, the refused one has two */
        n = put_description(ie, 0, flow[0]->qfi, 2, 17, 1);                       /* acceptable: MFBR uplink 4 Tbps */
        if (!cases[c].accepted)
            n = put_description(ie, n, flow[1]->qfi, 3, cases[c].unit, cases[c].value); /* MFBR downlink under test */
        if (cases[c].accepted) {
            pkbuf = decode_request(ie, n, &message);
        } else {
            /*
             * and, before it, a Requested QoS rules IE with one rule that deletes the QoS rule of the first QoS flow:
             * applied, it would put that flow in the list of flows to modify
             */
            uint8_t rules[3 + 4];

            rules[0] = OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_QOS_RULES_TYPE;
            rules[1] = 0;
            rules[2] = 4;
            rules[3] = flow[0]->qfi;                                    /* QoS rule identifier */
            rules[4] = 0;
            rules[5] = 1;                                               /* length of the QoS rule */
            rules[6] = OGS_NAS_QOS_CODE_DELETE_EXISTING_QOS_RULE << 5;  /* rule operation code, no packet filter */
            pkbuf = decode_request_ex(rules, sizeof(rules), ie, n, &message);
        }
        CHECK(pkbuf != NULL);
        if (!pkbuf) return;

        forget_sent();
        CHECK_U64(OGS_OK, gsm_handle_pdu_session_modification_request(sess, (ogs_sbi_stream_t *)pkbuf,
                &message.gsm.pdu_session_modification_request));

        if (cases[c].accepted) {
            CHECK_U64(0, sent.errors);
            CHECK_U64(1, sent.pfcp_requests);
            CHECK((sent.pfcp_flags & OGS_PFCP_MODIFY_UE_REQUESTED) != 0);
            CHECK((sent.pfcp_flags & OGS_PFCP_MODIFY_QOS_MODIFY) != 0);
            CHECK_U64(UINT64_C(4000000000000), flow[0]->qos.mbr.uplink);
            CHECK_U64(UINT64_C(1000000), flow[0]->qos.mbr.downlink);
            CHECK_U64(0, flow[1]->qos.mbr.downlink);
        } else {
            ogs_nas_5gs_message_t reject;

            CHECK_U64(1, sent.errors);
            CHECK_U64(OGS_SBI_HTTP_STATUS_BAD_REQUEST, sent.status);
            CHECK_U64(0, sent.pfcp_requests);
            CHECK(sent.n1smbuf != NULL);
            if (sent.n1smbuf) {
                CHECK_U64(OGS_OK, ogs_nas_5gsm_decode(&reject, sent.n1smbuf));
                CHECK_U64(OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REJECT, reject.gsm.h.message_type);
                CHECK_U64(OGS_5GSM_CAUSE_5GS_QOS_NOT_ACCEPTED, reject.gsm.pdu_session_modification_reject.gsm_cause);
            }
            /* nothing applied, not the acceptable first description either */
            CHECK_U64(0, flow[0]->qos.mbr.uplink);
            CHECK_U64(0, flow[0]->qos.mbr.downlink);
            CHECK_U64(0, flow[0]->qos.gbr.uplink);
            CHECK_U64(0, flow[1]->qos.mbr.downlink);
            CHECK_U64(0, ogs_list_count(&sess->qos_flow_to_modify_list));
        }
        forget_sent();
        ogs_pkbuf_free(pkbuf);
    }
}

/*
 * A request that the handler cannot apply (here 9 QoS flow descriptions, more than the SMF keeps: not a syntax error,
 * so the IE is not ignored) is answered with the PDU SESSION MODIFICATION REJECT with the 5GSM cause #96, nothing is
 * sent to the UPF, and the function returns OGS_OK: the PDU session stays, as it does at the UE (TS 24.501 V19.8.0
 * clause 6.4.2.4.1); an error return would clear it without a PDU SESSION RELEASE COMMAND.
 */
static void test_ue_request_not_applied(void)
{
    smf_bearer_t *flow[1];
    smf_sess_t *sess = make_session(1, flow);
    ogs_nas_5gs_message_t message, reject;
    ogs_pkbuf_t *pkbuf;
    uint8_t ie[(OGS_NAS_MAX_NUM_OF_QOS_FLOW_DESCRIPTION + 1) * (3 + 4 * 5)];
    unsigned n = 0;
    int i;

    CHECK(sess != NULL);
    if (!sess) return;

    for (i = 0; i < OGS_NAS_MAX_NUM_OF_QOS_FLOW_DESCRIPTION + 1; i++)
        n = put_description(ie, n, flow[0]->qfi, 0, OTHER_UNIT, OTHER_VALUE);
    pkbuf = decode_request(ie, n, &message);
    CHECK(pkbuf != NULL);
    if (!pkbuf) return;

    forget_sent();
    CHECK_U64(OGS_OK, gsm_handle_pdu_session_modification_request(sess, (ogs_sbi_stream_t *)pkbuf,
            &message.gsm.pdu_session_modification_request));
    CHECK_U64(1, sent.errors);
    CHECK_U64(OGS_SBI_HTTP_STATUS_BAD_REQUEST, sent.status);
    CHECK_U64(0, sent.pfcp_requests);
    CHECK(sent.n1smbuf != NULL);
    if (sent.n1smbuf) {
        CHECK_U64(OGS_OK, ogs_nas_5gsm_decode(&reject, sent.n1smbuf));
        CHECK_U64(OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REJECT, reject.gsm.h.message_type);
        CHECK_U64(OGS_5GSM_CAUSE_INVALID_MANDATORY_INFORMATION, reject.gsm.pdu_session_modification_reject.gsm_cause);
    }
    CHECK_U64(0, flow[0]->qos.mbr.uplink);
    forget_sent();
    ogs_pkbuf_free(pkbuf);
}

/*
 * The UE request relayed to the H-SMF (Nsmf_PDUSession update, N1 SM information from the UE): the same rates, the
 * answer to the V-SMF is the error with the 5GSM cause #37 and the function returns false; an accepted request is
 * applied and the function returns true.
 */
static void test_hsmf_entry(void)
{
    static const struct { uint8_t unit; uint16_t value; int accepted; } cases[] = {
        { 17, 1, 1 },
        { 17, 2, 0 },
        { 25, 73, 0 },
    };
    int c;

    for (c = 0; c < (int)OGS_ARRAY_SIZE(cases); c++) {
        smf_bearer_t *flow[1];
        smf_sess_t *sess = make_session(1, flow);
        ogs_sbi_message_t sbi_message;
        OpenAPI_hsmf_update_data_t hsmf_update_data;
        OpenAPI_ref_to_binary_data_t n1_ref;
        ogs_pkbuf_t *n1;
        uint8_t ie[3 + 4 * 5];
        unsigned n;
        bool rc;

        CHECK(sess != NULL);
        if (!sess) return;

        n = put_description(ie, 0, flow[0]->qfi, 3, cases[c].unit, cases[c].value);
        n1 = n1_sm_information(ie, n);

        memset(&sbi_message, 0, sizeof(sbi_message));
        memset(&hsmf_update_data, 0, sizeof(hsmf_update_data));
        memset(&n1_ref, 0, sizeof(n1_ref));
        n1_ref.content_id = (char *)"n1";
        hsmf_update_data.request_indication = OpenAPI_request_indication_UE_REQ_PDU_SES_MOD;
        hsmf_update_data.n1_sm_info_from_ue = &n1_ref;
        sbi_message.HsmfUpdateData = &hsmf_update_data;
        sbi_message.num_of_part = 1;
        sbi_message.part[0].content_id = (char *)"n1";
        sbi_message.part[0].pkbuf = n1;

        forget_sent();
        rc = smf_nsmf_handle_update_data_in_hsmf(sess, (ogs_sbi_stream_t *)n1, &sbi_message);

        if (cases[c].accepted) {
            CHECK(rc == true);
            CHECK_U64(0, sent.hsmf_errors);
            CHECK_U64(cases[c].unit == 17 && cases[c].value == 1 ? UINT64_C(4000000000000) : 0, flow[0]->qos.mbr.downlink);
            CHECK_U64(1, ogs_list_count(&sess->qos_flow_to_modify_list));
        } else {
            CHECK(rc == false);
            CHECK_U64(1, sent.hsmf_errors);
            CHECK_U64(OGS_SBI_HTTP_STATUS_BAD_REQUEST, sent.hsmf_status);
            CHECK_U64(OGS_5GSM_CAUSE_5GS_QOS_NOT_ACCEPTED, sent.hsmf_cause);
            CHECK_U64(0, flow[0]->qos.mbr.downlink);
            CHECK_U64(0, flow[0]->qos.gbr.uplink);
            CHECK_U64(0, ogs_list_count(&sess->qos_flow_to_modify_list));
        }
        forget_sent();
        ogs_pkbuf_free(n1);
    }
}

/*
 * The PDU SESSION MODIFICATION REJECT that the SMF sends for the cause the check gives: decoded as the UE receives it,
 * it is a PDU SESSION MODIFICATION REJECT of the PDU session with the 5GSM cause #37.
 */
static void test_reject_message(void)
{
    smf_bearer_t *flow[1];
    smf_sess_t *sess = make_session(1, flow);
    ogs_nas_5gs_message_t message;
    ogs_pkbuf_t *reject;
    uint8_t cause = 0;
    ogs_nas_5gs_message_t request;
    ogs_pkbuf_t *pkbuf;
    uint8_t ie[3 + 4 * 5];
    unsigned n;

    CHECK(sess != NULL);
    if (!sess) return;

    n = put_description(ie, 0, flow[0]->qfi, 3, 17, 2);
    pkbuf = decode_request(ie, n, &request);
    CHECK(pkbuf != NULL);
    if (!pkbuf) return;
    CHECK_U64(OGS_ERROR, gsm_check_requested_qos_flow_descriptions(sess,
            &request.gsm.pdu_session_modification_request.requested_qos_flow_descriptions, &cause));
    ogs_pkbuf_free(pkbuf);

    reject = gsm_build_pdu_session_modification_reject(sess, cause);
    CHECK(reject != NULL);
    if (reject) {
        CHECK_U64(OGS_OK, ogs_nas_5gsm_decode(&message, reject));
        CHECK_U64(OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REJECT, message.gsm.h.message_type);
        CHECK_U64(sess->psi, message.gsm.h.pdu_session_identity);
        CHECK_U64(37, message.gsm.pdu_session_modification_reject.gsm_cause);
        ogs_pkbuf_free(reject);
    }
}

int main(void)
{
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_each_rate();
    test_two_descriptions();
    test_other_parameters_and_unparsable_ie();
    test_reject_message();
    test_ue_request_entry();
    test_ue_request_not_applied();
    test_hsmf_entry();

    printf("smf-qos-modify: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
