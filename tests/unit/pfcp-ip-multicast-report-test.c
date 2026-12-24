/*
 * Unit test of the Join IP Multicast Information and Leave IP Multicast Information IEs of a Usage Report: the IP multicast flows
 * that the UP function added to a PDU session or removed from it, as ogs_pfcp_build_session_report_request() builds them and a
 * peer reads them back. A Usage Report carries several of each IE, one for each flow, and each flow has its IP Multicast Address and
 * its source specific IP addresses.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test pfcp-ip-multicast-report`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-pfcp.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

/* IP Multicast Address (clause 8.2.137) and Source IP Address (clause 8.2.138) as they go on the wire: the flags, the addresses */
static const uint8_t group_232_1_2_3[] = { 0x02, 232, 1, 2, 3 };
static const uint8_t group_239_9_9_9[] = { 0x02, 239, 9, 9, 9 };
static const uint8_t group_ff3e_1234[] = { 0x01, 0xff, 0x3e, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x12, 0x34 };
static const uint8_t source_10_0_0_1[] = { 0x02, 10, 0, 0, 1 };
static const uint8_t source_10_0_0_2[] = { 0x02, 10, 0, 0, 2 };
static const uint8_t source_2001_db8_1[] = { 0x01, 0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x01 };

/* a flow as the UP function keeps it: the group, then its sources, each in the wire form above */
static void set_group(ogs_pfcp_ip_multicast_addressing_info_t *flow, const uint8_t *group, size_t len)
{
    memset(flow, 0, sizeof(*flow));
    if (group[0] & 0x02) {
        flow->ip_multicast_address.v4 = 1;
        memcpy(&flow->ip_multicast_address.s_ipv4_addr, group + 1, OGS_IPV4_LEN);
    } else {
        flow->ip_multicast_address.v6 = 1;
        memcpy(flow->ip_multicast_address.s_ipv6_addr, group + 1, OGS_IPV6_LEN);
    }
    flow->ip_multicast_address_len = len;
}

static void add_source(ogs_pfcp_ip_multicast_addressing_info_t *flow, const uint8_t *source, size_t len)
{
    int n = flow->num_of_source_ip_address++;

    if (source[0] & 0x02) {
        flow->source_ip_address[n].addr.v4 = 1;
        memcpy(&flow->source_ip_address[n].addr.ipv4_addr, source + 1, OGS_IPV4_LEN);
    } else {
        flow->source_ip_address[n].addr.v6 = 1;
        memcpy(flow->source_ip_address[n].addr.ipv6_addr, source + 1, OGS_IPV6_LEN);
    }
    flow->source_ip_address[n].len = len;
}

static bool wire_is(const ogs_tlv_octet_t *ie, const uint8_t *want, size_t want_len)
{
    return ie->presence && ie->len == want_len && memcmp(ie->data, want, want_len) == 0;
}

/* The Session Report Request that carries one Usage Report with the flows, as the peer parses it (the header carries the SEID) */
static ogs_pfcp_message_t *report_with(
        const ogs_pfcp_ip_multicast_addressing_info_t *join, int num_of_join,
        const ogs_pfcp_ip_multicast_addressing_info_t *leave, int num_of_leave)
{
    ogs_pfcp_user_plane_report_t report;
    ogs_pfcp_header_t h;
    ogs_pkbuf_t *pkbuf;

    memset(&report, 0, sizeof(report));
    report.type.usage_report = 1;
    report.num_of_usage_report = 1;
    report.usage_report[0].id = 3;
    report.usage_report[0].seqn = 1;
    report.usage_report[0].rep_trigger.ip_multicast_join_leave = 1;
    report.usage_report[0].join = join;
    report.usage_report[0].num_of_join = num_of_join;
    report.usage_report[0].leave = leave;
    report.usage_report[0].num_of_leave = num_of_leave;

    pkbuf = ogs_pfcp_build_session_report_request(OGS_PFCP_SESSION_REPORT_REQUEST_TYPE, &report);
    if (!pkbuf) return NULL;

    memset(&h, 0, sizeof(h));
    h.version = 1;
    h.seid_presence = 1;
    h.type = OGS_PFCP_SESSION_REPORT_REQUEST_TYPE;
    h.length = htobe16(pkbuf->len + OGS_PFCP_HEADER_LEN - 4);
    ogs_pkbuf_push(pkbuf, OGS_PFCP_HEADER_LEN);
    memcpy(pkbuf->data, &h, OGS_PFCP_HEADER_LEN);
    return ogs_pfcp_parse_msg(pkbuf);
}

/* the first usage report of the parsed request */
#define UR(msg) ((msg)->pfcp_session_report_request.usage_report[0])

/*
 * The Usage Report of the UPF that added the PDU session to the DL replication tree of a flow has one Join IP Multicast Information
 * IE for it, and the Usage Report Trigger that says why the report is sent is kept.
 *
 * TS 29.244 V19.6.0 clause 7.5.8.3: “This IE shall be present if the UPF needs to report that it has added the PDU session to the DL replication tree of a new IP multicast flow.”
 */
static void test_6dd5793c6320_a_usage_report_has_the_join_information_of_the_flow_added(void)
{
    ogs_pfcp_ip_multicast_addressing_info_t join[1];
    ogs_pfcp_message_t *msg;
    ogs_pfcp_usage_report_trigger_t trigger;

    set_group(&join[0], group_232_1_2_3, sizeof(group_232_1_2_3));
    msg = report_with(join, 1, NULL, 0);
    CHECK(msg != NULL);
    if (!msg) return;

    CHECK(UR(msg).join_ip_muticast_information[0].presence);
    CHECK(!UR(msg).join_ip_muticast_information[1].presence);
    CHECK(!UR(msg).leave_ip_muticast_information[0].presence);
    CHECK(UR(msg).usage_report_trigger.presence);
    ogs_pfcp_parse_usage_report_trigger(&trigger, &UR(msg).usage_report_trigger);
    CHECK(trigger.ip_multicast_join_leave == 1);
    ogs_pfcp_message_free(msg);
}

/*
 * TS 29.244 V19.6.0 clause 7.5.8.3: “This IE shall contain the IP multicast address of the DL multicast flow added to the PDU session.”
 */
static void test_d07ab6dc3b59_the_join_information_has_the_ip_multicast_address_of_the_flow_added(void)
{
    ogs_pfcp_ip_multicast_addressing_info_t join[2];
    ogs_pfcp_message_t *msg;

    set_group(&join[0], group_232_1_2_3, sizeof(group_232_1_2_3));
    set_group(&join[1], group_ff3e_1234, sizeof(group_ff3e_1234));
    msg = report_with(join, 2, NULL, 0);
    CHECK(msg != NULL);
    if (!msg) return;

    CHECK(wire_is(&UR(msg).join_ip_muticast_information[0].ip_multicast_address, group_232_1_2_3, sizeof(group_232_1_2_3)));
    CHECK(wire_is(&UR(msg).join_ip_muticast_information[1].ip_multicast_address, group_ff3e_1234, sizeof(group_ff3e_1234)));
    ogs_pfcp_message_free(msg);
}

/*
 * TS 29.244 V19.6.0 clause 7.5.8.3: “This IE shall contain the source specific IP address of the DL multicast flow added to the PDU session, if available. Several IEs with the same IE type may be present to represent multiple source specific addresses.”
 */
static void test_ec1b8e3124b9_the_join_information_has_the_source_specific_addresses_when_available(void)
{
    ogs_pfcp_ip_multicast_addressing_info_t join[2];
    ogs_pfcp_message_t *msg;

    set_group(&join[0], group_232_1_2_3, sizeof(group_232_1_2_3));
    add_source(&join[0], source_10_0_0_1, sizeof(source_10_0_0_1));
    add_source(&join[0], source_10_0_0_2, sizeof(source_10_0_0_2));
    set_group(&join[1], group_239_9_9_9, sizeof(group_239_9_9_9));
    msg = report_with(join, 2, NULL, 0);
    CHECK(msg != NULL);
    if (!msg) return;

    CHECK(wire_is(&UR(msg).join_ip_muticast_information[0].source_ip_address[0], source_10_0_0_1, sizeof(source_10_0_0_1)));
    CHECK(wire_is(&UR(msg).join_ip_muticast_information[0].source_ip_address[1], source_10_0_0_2, sizeof(source_10_0_0_2)));
    CHECK(!UR(msg).join_ip_muticast_information[0].source_ip_address[2].presence);
    CHECK(UR(msg).join_ip_muticast_information[1].ip_multicast_address.presence);
    CHECK(!UR(msg).join_ip_muticast_information[1].source_ip_address[0].presence);
    ogs_pfcp_message_free(msg);
}

/*
 * TS 29.244 V19.6.0 clause 7.5.8.3: “Several IEs with the same IE type may be present to report multiple IP multicast flows added to the PDU session.”
 */
static void test_a5b63f7134df_several_join_information_in_a_usage_report_are_all_built(void)
{
    ogs_pfcp_ip_multicast_addressing_info_t join[3];
    ogs_pfcp_message_t *msg;

    set_group(&join[0], group_232_1_2_3, sizeof(group_232_1_2_3));
    add_source(&join[0], source_10_0_0_1, sizeof(source_10_0_0_1));
    set_group(&join[1], group_ff3e_1234, sizeof(group_ff3e_1234));
    add_source(&join[1], source_2001_db8_1, sizeof(source_2001_db8_1));
    set_group(&join[2], group_239_9_9_9, sizeof(group_239_9_9_9));
    msg = report_with(join, 3, NULL, 0);
    CHECK(msg != NULL);
    if (!msg) return;

    CHECK(UR(msg).join_ip_muticast_information[0].presence);
    CHECK(UR(msg).join_ip_muticast_information[1].presence);
    CHECK(UR(msg).join_ip_muticast_information[2].presence);
    CHECK(!UR(msg).join_ip_muticast_information[3].presence);
    CHECK(wire_is(&UR(msg).join_ip_muticast_information[1].ip_multicast_address, group_ff3e_1234, sizeof(group_ff3e_1234)));
    CHECK(wire_is(&UR(msg).join_ip_muticast_information[1].source_ip_address[0], source_2001_db8_1, sizeof(source_2001_db8_1)));
    CHECK(wire_is(&UR(msg).join_ip_muticast_information[2].ip_multicast_address, group_239_9_9_9, sizeof(group_239_9_9_9)));
    ogs_pfcp_message_free(msg);
}

/*
 * TS 29.244 V19.6.0 clause 7.5.8.3: “This IE shall be present if the UPF needs to report that it has removed the PDU session from the DL replication tree of an IP multicast flow.”
 */
static void test_2e747abbaf55_a_usage_report_has_the_leave_information_of_the_flow_removed(void)
{
    ogs_pfcp_ip_multicast_addressing_info_t leave[1];
    ogs_pfcp_message_t *msg;

    set_group(&leave[0], group_232_1_2_3, sizeof(group_232_1_2_3));
    msg = report_with(NULL, 0, leave, 1);
    CHECK(msg != NULL);
    if (!msg) return;

    CHECK(UR(msg).leave_ip_muticast_information[0].presence);
    CHECK(!UR(msg).leave_ip_muticast_information[1].presence);
    CHECK(!UR(msg).join_ip_muticast_information[0].presence);
    ogs_pfcp_message_free(msg);
}

/*
 * TS 29.244 V19.6.0 clause 7.5.8.3: “This IE shall contain the IP multicast address of the DL multicast flow removed from the PDU session.”
 */
static void test_4fddb2f9636d_the_leave_information_has_the_ip_multicast_address_of_the_flow_removed(void)
{
    ogs_pfcp_ip_multicast_addressing_info_t leave[2];
    ogs_pfcp_message_t *msg;

    set_group(&leave[0], group_ff3e_1234, sizeof(group_ff3e_1234));
    set_group(&leave[1], group_232_1_2_3, sizeof(group_232_1_2_3));
    msg = report_with(NULL, 0, leave, 2);
    CHECK(msg != NULL);
    if (!msg) return;

    CHECK(wire_is(&UR(msg).leave_ip_muticast_information[0].ip_multicast_address, group_ff3e_1234, sizeof(group_ff3e_1234)));
    CHECK(wire_is(&UR(msg).leave_ip_muticast_information[1].ip_multicast_address, group_232_1_2_3, sizeof(group_232_1_2_3)));
    ogs_pfcp_message_free(msg);
}

/*
 * TS 29.244 V19.6.0 clause 7.5.8.3: “This IE shall contain the source specific IP address of the DL multicast flow removed from the PDU session, if available. Several IEs with the same IE type may be present to represent multiple source specific addresses.”
 */
static void test_b8925e75a0c6_the_leave_information_has_the_source_specific_addresses_when_available(void)
{
    ogs_pfcp_ip_multicast_addressing_info_t leave[2];
    ogs_pfcp_message_t *msg;

    set_group(&leave[0], group_232_1_2_3, sizeof(group_232_1_2_3));
    add_source(&leave[0], source_10_0_0_1, sizeof(source_10_0_0_1));
    add_source(&leave[0], source_2001_db8_1, sizeof(source_2001_db8_1));
    set_group(&leave[1], group_239_9_9_9, sizeof(group_239_9_9_9));
    msg = report_with(NULL, 0, leave, 2);
    CHECK(msg != NULL);
    if (!msg) return;

    CHECK(wire_is(&UR(msg).leave_ip_muticast_information[0].source_ip_address[0], source_10_0_0_1, sizeof(source_10_0_0_1)));
    CHECK(wire_is(&UR(msg).leave_ip_muticast_information[0].source_ip_address[1], source_2001_db8_1, sizeof(source_2001_db8_1)));
    CHECK(!UR(msg).leave_ip_muticast_information[1].source_ip_address[0].presence);
    ogs_pfcp_message_free(msg);
}

/*
 * TS 29.244 V19.6.0 clause 7.5.8.3: “Several IEs with the same IE type may be present to report multiple IP multicast flows removed from the PDU session.”
 */
static void test_2f1051240efa_several_leave_information_in_a_usage_report_are_all_built(void)
{
    ogs_pfcp_ip_multicast_addressing_info_t join[1], leave[3];
    ogs_pfcp_message_t *msg;

    set_group(&join[0], group_239_9_9_9, sizeof(group_239_9_9_9));
    set_group(&leave[0], group_232_1_2_3, sizeof(group_232_1_2_3));
    add_source(&leave[0], source_10_0_0_1, sizeof(source_10_0_0_1));
    set_group(&leave[1], group_ff3e_1234, sizeof(group_ff3e_1234));
    set_group(&leave[2], group_239_9_9_9, sizeof(group_239_9_9_9));
    /* a join and leaves of other flows in one report */
    msg = report_with(join, 1, leave, 3);
    CHECK(msg != NULL);
    if (!msg) return;

    CHECK(UR(msg).join_ip_muticast_information[0].presence);
    CHECK(UR(msg).leave_ip_muticast_information[0].presence);
    CHECK(UR(msg).leave_ip_muticast_information[1].presence);
    CHECK(UR(msg).leave_ip_muticast_information[2].presence);
    CHECK(!UR(msg).leave_ip_muticast_information[3].presence);
    CHECK(wire_is(&UR(msg).leave_ip_muticast_information[1].ip_multicast_address, group_ff3e_1234, sizeof(group_ff3e_1234)));
    CHECK(wire_is(&UR(msg).leave_ip_muticast_information[2].ip_multicast_address, group_239_9_9_9, sizeof(group_239_9_9_9)));
    ogs_pfcp_message_free(msg);
}

static const char *test_config =
    "logger:\n"
    "  level: error\n"
    "global:\n"
    "  max:\n"
    "    ue: 1024\n";

static int setup(void)
{
    char dir[] = "/tmp/pfcp-ip-multicast-report-test-XXXXXX";
    char path[96];
    FILE *fp;
    const char *argv[] = { "pfcp-ip-multicast-report", "-c", path, NULL };

    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/test.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs(test_config, fp);
    fclose(fp);

    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    unlink(path);
    rmdir(dir);

    /* the log domain of the PFCP library, which the builder logs with */
    ogs_app()->pool.sess = 4;
    ogs_app()->pool.nf = 4;
    ogs_pfcp_context_init();
    return OGS_OK;
}

int main(void)
{
    if (setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the application context\n");
        return 2;
    }

    test_6dd5793c6320_a_usage_report_has_the_join_information_of_the_flow_added();
    test_d07ab6dc3b59_the_join_information_has_the_ip_multicast_address_of_the_flow_added();
    test_ec1b8e3124b9_the_join_information_has_the_source_specific_addresses_when_available();
    test_a5b63f7134df_several_join_information_in_a_usage_report_are_all_built();
    test_2e747abbaf55_a_usage_report_has_the_leave_information_of_the_flow_removed();
    test_4fddb2f9636d_the_leave_information_has_the_ip_multicast_address_of_the_flow_removed();
    test_b8925e75a0c6_the_leave_information_has_the_source_specific_addresses_when_available();
    test_2f1051240efa_several_leave_information_in_a_usage_report_are_all_built();

    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
