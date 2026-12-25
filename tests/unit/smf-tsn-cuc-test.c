/*
 * Unit test of case abb3d357014c: the SMF/CUC of the interworking with TSN in the transport network (src/smf/tsn-cuc.c). The Status group that the
 * TN CNC gave for a stream, its InterfaceConfiguration and TimeAwareOffset, goes to the CN-TL of the UPF in the TL-Container of a PFCP Session
 * Modification Request (the Set Request of TS 29.585); the Get Request for the End Station parameters is in the Establishment Request.
 *
 * TS 23.501 V19.9.0 clause M.1: “If the InterfaceConfiguration is included and if the AL-TL/CN-TL acting as Talker End Station support the Stream Transformation as described in IEEE Std 802.1Q [98], the SMF/CUC can instruct the UPF and NG-RAN to assign an individual TSN Transport address by providing the InterfaceConfiguration to the AN-TL/CN-TL via TL-Container.”
 * TS 29.244 V19.6.0 clause 5.26A.1: “one or more TL-Container IE(s) (each encapsulating a Set Request for a TN stream, see TS 29.585 [80]) in the PFCP Session Modification Request or PFCP Session Deletion Request message (for the related PDU session)sent to the UPF/CN-TL.”
 *
 * The function that needs a peer is wrapped (ld --wrap): smf_5gc_pfcp_send_tl_container_request(). Runs on its own with `meson test smf-tsn-cuc`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-pfcp.h"
#include "ogs-gtp.h"
#include "ogs-sbi.h"
#include "context.h"
#include "metrics.h"
#include "n4-build.h"
#include "pfcp-path.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

static struct {
    int requests;
    uint8_t container[512];
    int len;
} sent;

int __wrap_smf_5gc_pfcp_send_tl_container_request(smf_sess_t *sess);

int __wrap_smf_5gc_pfcp_send_tl_container_request(smf_sess_t *sess)
{
    sent.requests++;
    sent.len = sess->tsn.request_len;
    memcpy(sent.container, sess->tsn.request, sent.len);
    return OGS_OK;
}

static const char *test_config =
    "logger:\n"
    "  level: fatal\n"
    "global:\n"
    "  max:\n"
    "    ue: 64\n"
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
    "  tsnCuc: true\n";

static int smf_context_setup(void)
{
    char dir[] = "/tmp/smf-tsn-cuc-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "smf-tsn-cuc", "-c", path, NULL };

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
    if (ogs_pfcp_ue_pool_generate() != OGS_OK) return OGS_ERROR;

    {
        ogs_socknode_t *node = ogs_list_first(&ogs_pfcp_self()->pfcp_list);
        if (!node) return OGS_ERROR;
        ogs_pfcp_self()->pfcp_addr = node->addr;
    }
    return OGS_OK;
}

static ogs_pfcp_node_t upf_node;
static int ue_counter;

static smf_sess_t *make_session(bool cn_tl)
{
    char supi[32];
    smf_ue_t *ue = NULL;
    smf_sess_t *sess = NULL;
    smf_bearer_t *qos_flow = NULL;

    snprintf(supi, sizeof(supi), "imsi-00101%010d", ++ue_counter);
    ue = smf_ue_add_by_supi(supi);
    ogs_assert(ue);
    sess = smf_sess_add_by_psi(ue, 5);
    ogs_assert(sess);
    sess->session.name = ogs_strdup("internet");
    sess->session.session_type = OGS_PDU_SESSION_TYPE_IPV4;
    ogs_assert(smf_sess_set_ue_ip(sess) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    sess->s_nssai.sst = 1;
    sess->upf_n4_seid = 0x1234;
    memset(&upf_node, 0, sizeof(upf_node));
    upf_node.up_function_features.cn_tl = cn_tl;
    sess->pfcp_node = &upf_node;
    qos_flow = smf_qos_flow_add(sess);
    ogs_assert(qos_flow);
    qos_flow->dl_far->apply_action = OGS_PFCP_APPLY_ACTION_FORW;
    return sess;
}

static const uint8_t ITF1[6] = { 0x02, 0, 0, 0, 0, 0x01 };
static const uint8_t ITF2[6] = { 0x02, 0, 0, 0, 0, 0x02 };

/* The Get Response of a CN-TL with two interfaces, VLAN tag capable or not, as the UPF puts it in the PFCP Session Establishment Response */
static void give_get_response(smf_sess_t *sess, bool vlan_capable)
{
    ogs_pfcp_tl_message_t rsp;
    ogs_pfcp_tlv_tl_container_t container;
    uint8_t buf[256];
    int len;

    memset(&rsp, 0, sizeof(rsp));
    rsp.type = OGS_PFCP_TL_GET_RESPONSE;
    rsp.sequence = 1;
    rsp.cause = OGS_PFCP_TL_CAUSE_ACCEPTED;
    rsp.num_of_interface = 2;
    memcpy(rsp.interface[0].mac, ITF1, 6);
    strcpy(rsp.interface[0].name, "eth0");
    memcpy(rsp.interface[1].mac, ITF2, 6);
    rsp.has_capabilities = true;
    rsp.vlan_tag_capable = vlan_capable;
    len = ogs_pfcp_tl_encode(&rsp, buf, sizeof(buf));
    ogs_assert(len > 0);

    memset(&container, 0, sizeof(container));
    container.presence = 1;
    container.data = buf;
    container.len = len;
    smf_tsn_cuc_handle_get_response(sess, &container);
}

static ogs_pfcp_tl_stream_t make_stream(const uint8_t *interface_mac)
{
    ogs_pfcp_tl_stream_t stream;

    memset(&stream, 0, sizeof(stream));
    memcpy(stream.stream_mac, "\x02\x11\x22\x33\x44\x55", 6);
    stream.unique_id = 1;
    stream.has_dst_ipv4 = true;
    stream.dst_ipv4 = htobe32(0x0a2d0002);
    memcpy(stream.interface_mac, interface_mac, 6);
    stream.has_other = stream.has_interval = stream.has_max_frame_size = true;
    stream.interval_numerator = 1;
    stream.interval_denominator = 1000;
    stream.max_frame_size = 1522;
    return stream;
}

static smf_tsn_status_group_t make_status(bool with_offset)
{
    smf_tsn_status_group_t status;

    memset(&status, 0, sizeof(status));
    status.has_interface_configuration = true;
    status.interface_configuration.has_src_mac = status.interface_configuration.has_dst_mac = true;
    memcpy(status.interface_configuration.src_mac, "\x02\x00\x00\x00\x00\x03", 6);
    memcpy(status.interface_configuration.dst_mac, "\x01\x00\x5e\x00\x00\x07", 6);
    status.interface_configuration.vlan.present = true;
    status.interface_configuration.vlan.pcp = 6;
    status.interface_configuration.vlan.vid = 100;
    if (with_offset) {
        status.interface_configuration.has_time_aware_offset = true;
        status.interface_configuration.time_aware_offset = 5000;
    }
    return status;
}

/* The Get Request: for the Interface IDs and the Interface Capabilities, in the Establishment Request, for a UPF with the CN-TL feature only */
static void test_get_request_in_the_establishment(void)
{
    smf_sess_t *sess = make_session(true);
    ogs_pfcp_tl_message_t get;
    ogs_pfcp_xact_t xact;
    ogs_pfcp_header_t h;
    ogs_pkbuf_t *pkbuf = NULL;
    ogs_pfcp_message_t *message = NULL;

    CHECK(smf_tsn_cuc_prepare_establishment(sess));
    CHECK(ogs_pfcp_tl_decode(&get, sess->tsn.request, sess->tsn.request_len) == OGS_OK);
    CHECK(get.type == OGS_PFCP_TL_GET_REQUEST && get.requested == (OGS_PFCP_TL_REQUEST_ITF_ID | OGS_PFCP_TL_REQUEST_ITF_CAP));

    memset(&xact, 0, sizeof(xact));
    pkbuf = smf_n4_build_session_establishment_request(OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE, sess, &xact);
    CHECK(pkbuf != NULL);
    if (pkbuf) {
        memset(&h, 0, sizeof(h));
        h.version = 1;
        h.seid_presence = 1;
        h.type = OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE;
        h.length = htobe16(pkbuf->len + OGS_PFCP_HEADER_LEN - 4);
        ogs_pkbuf_push(pkbuf, OGS_PFCP_HEADER_LEN);
        memcpy(pkbuf->data, &h, OGS_PFCP_HEADER_LEN);
        message = ogs_pfcp_parse_msg(pkbuf);
        CHECK(message != NULL);
        if (message) {
            ogs_pfcp_tlv_tl_container_t *ie = &message->pfcp_session_establishment_request.tl_container;

            CHECK(ie->presence && ie->len == sess->tsn.request_len && memcmp(ie->data, sess->tsn.request, ie->len) == 0);
            ogs_pfcp_message_free(message);
        }
        ogs_pkbuf_free(pkbuf);
    }

    sess = make_session(false);
    CHECK(!smf_tsn_cuc_prepare_establishment(sess));
    CHECK(!sess->tsn.get_requested && sess->tsn.request_len == 0);

    smf_self()->tsn_cuc = false;
    sess = make_session(true);
    CHECK(!smf_tsn_cuc_prepare_establishment(sess));
    smf_self()->tsn_cuc = true;
}

/* The Get Response of the CN-TL is what the SMF/CUC knows of its End Station; a Get Request without a Get Response says that the UPF is no CN-TL */
static void test_get_response(void)
{
    smf_sess_t *sess = make_session(true);
    ogs_pfcp_tlv_tl_container_t none;

    CHECK(smf_tsn_cuc_prepare_establishment(sess));
    give_get_response(sess, true);
    CHECK(sess->tsn.has_es && sess->tsn.es.num_of_interface == 2 && sess->tsn.es.vlan_tag_capable);
    CHECK(!sess->tsn.get_requested);

    sess = make_session(true);
    memset(&none, 0, sizeof(none));
    CHECK(smf_tsn_cuc_prepare_establishment(sess));
    smf_tsn_cuc_handle_get_response(sess, &none);
    CHECK(!sess->tsn.has_es);
}

/* The Set Request with the InterfaceConfiguration of the Status group and its TimeAwareOffset, with the other parameters for the gate control */
static void test_set_request_with_the_status_group(void)
{
    smf_sess_t *sess = make_session(true);
    ogs_pfcp_tl_stream_t stream = make_stream(ITF1);
    smf_tsn_status_group_t status = make_status(true);
    ogs_pfcp_tl_message_t set;

    CHECK(smf_tsn_cuc_prepare_establishment(sess));
    give_get_response(sess, true);

    memset(&sent, 0, sizeof(sent));
    CHECK(smf_tsn_cuc_configure_stream(sess, &stream, &status) == OGS_OK);
    CHECK(sent.requests == 1);
    CHECK(ogs_pfcp_tl_decode(&set, sent.container, sent.len) == OGS_OK);
    CHECK(set.type == OGS_PFCP_TL_SET_REQUEST && set.has_add && !set.has_delete);
    CHECK(set.add.unique_id == 1 && set.add.has_dst_ipv4 && memcmp(set.add.interface_mac, ITF1, 6) == 0);
    CHECK(set.add.has_config && set.add.config.has_src_mac && set.add.config.has_dst_mac);
    CHECK(memcmp(set.add.config.src_mac, status.interface_configuration.src_mac, 6) == 0);
    CHECK(set.add.config.vlan.present && set.add.config.vlan.pcp == 6 && set.add.config.vlan.vid == 100);
    CHECK(set.add.config.has_time_aware_offset && set.add.config.time_aware_offset == 5000);
    CHECK(set.add.has_other && set.add.has_interval && set.add.interval_denominator == 1000 && set.add.max_frame_size == 1522);

    /* the answer of the CN-TL */
    {
        ogs_pfcp_tl_message_t rsp;
        ogs_pfcp_tlv_tl_container_t container;
        uint8_t buf[32];
        int len;

        memset(&rsp, 0, sizeof(rsp));
        rsp.type = OGS_PFCP_TL_SET_RESPONSE;
        rsp.sequence = set.sequence;
        rsp.cause = OGS_PFCP_TL_CAUSE_INTERFACE_UNAVAILABLE;
        len = ogs_pfcp_tl_encode(&rsp, buf, sizeof(buf));
        memset(&container, 0, sizeof(container));
        container.presence = 1;
        container.data = buf;
        container.len = len;
        smf_tsn_cuc_handle_set_response(sess, &container);
        CHECK(sess->tsn.last_set_cause == 72);
    }
}

/* The VLAN of the InterfaceConfiguration only for a VLAN tag capable interface, the TimeAwareOffset and the gate control parameters only with a TimeAwareOffset */
static void test_what_the_status_group_gives_is_what_goes(void)
{
    smf_sess_t *sess = make_session(true);
    ogs_pfcp_tl_stream_t stream = make_stream(ITF2);
    smf_tsn_status_group_t status = make_status(false);
    smf_tsn_status_group_t none;
    ogs_pfcp_tl_message_t set;

    CHECK(smf_tsn_cuc_prepare_establishment(sess));
    give_get_response(sess, false);

    memset(&sent, 0, sizeof(sent));
    CHECK(smf_tsn_cuc_configure_stream(sess, &stream, &status) == OGS_OK);
    CHECK(ogs_pfcp_tl_decode(&set, sent.container, sent.len) == OGS_OK);
    CHECK(set.add.has_config && set.add.config.has_src_mac && !set.add.config.vlan.present);
    CHECK(!set.add.config.has_time_aware_offset && !set.add.has_other);

    /* no Status group: the stream is configured without an InterfaceConfiguration */
    memset(&none, 0, sizeof(none));
    memset(&sent, 0, sizeof(sent));
    CHECK(smf_tsn_cuc_configure_stream(sess, &stream, &none) == OGS_OK);
    CHECK(ogs_pfcp_tl_decode(&set, sent.container, sent.len) == OGS_OK);
    CHECK(set.has_add && !set.add.has_config);
}

/* A stream for an interface that the CN-TL did not give is not configured; nor is one for a UPF without the CN-TL feature or an SMF that is no CUC */
static void test_no_request_where_there_is_no_cn_tl(void)
{
    smf_sess_t *sess = make_session(true);
    ogs_pfcp_tl_stream_t stream = make_stream((const uint8_t *)"\x02\xff\xff\xff\xff\xff");
    smf_tsn_status_group_t status = make_status(true);

    CHECK(smf_tsn_cuc_prepare_establishment(sess));
    give_get_response(sess, true);

    memset(&sent, 0, sizeof(sent));
    CHECK(smf_tsn_cuc_configure_stream(sess, &stream, &status) != OGS_OK);
    CHECK(sent.requests == 0);

    sess = make_session(false);
    stream = make_stream(ITF1);
    CHECK(smf_tsn_cuc_configure_stream(sess, &stream, &status) != OGS_OK);
    CHECK(smf_tsn_cuc_delete_stream(sess, stream.stream_mac, 1) != OGS_OK);
    CHECK(sent.requests == 0);
}

/* The Delete TN Stream Configuration; and the TL-Container of the PFCP Session Modification Request */
static void test_delete_and_the_modification_request(void)
{
    smf_sess_t *sess = make_session(true);
    ogs_pfcp_tl_message_t set;
    ogs_pfcp_xact_t xact;
    ogs_pfcp_header_t h;
    ogs_pkbuf_t *pkbuf = NULL;
    ogs_pfcp_message_t *message = NULL;

    memset(&sent, 0, sizeof(sent));
    CHECK(smf_tsn_cuc_delete_stream(sess, (const uint8_t *)"\x02\x11\x22\x33\x44\x55", 1) == OGS_OK);
    CHECK(ogs_pfcp_tl_decode(&set, sent.container, sent.len) == OGS_OK);
    CHECK(set.type == OGS_PFCP_TL_SET_REQUEST && set.has_delete && !set.has_add && set.delete_unique_id == 1);

    memset(&xact, 0, sizeof(xact));
    pkbuf = smf_n4_build_tl_container_request(OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE, sess, &xact);
    CHECK(pkbuf != NULL);
    if (pkbuf) {
        memset(&h, 0, sizeof(h));
        h.version = 1;
        h.seid_presence = 1;
        h.type = OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE;
        h.length = htobe16(pkbuf->len + OGS_PFCP_HEADER_LEN - 4);
        ogs_pkbuf_push(pkbuf, OGS_PFCP_HEADER_LEN);
        memcpy(pkbuf->data, &h, OGS_PFCP_HEADER_LEN);
        message = ogs_pfcp_parse_msg(pkbuf);
        CHECK(message != NULL);
        if (message) {
            ogs_pfcp_tlv_tl_container_t *ie = &message->pfcp_session_modification_request.tl_container;

            CHECK(ie->presence && ie->len == sent.len && memcmp(ie->data, sent.container, ie->len) == 0);
            CHECK(!message->pfcp_session_modification_request.update_pdr[0].presence);
            ogs_pfcp_message_free(message);
        }
        ogs_pkbuf_free(pkbuf);
    }
}

int main(void)
{
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    CHECK(smf_self()->tsn_cuc);         /* smf.tsnCuc of the configuration */
    test_get_request_in_the_establishment();
    test_get_response();
    test_set_request_with_the_status_group();
    test_what_the_status_group_gives_is_what_goes();
    test_no_request_where_there_is_no_cn_tl();
    test_delete_and_the_modification_request();

    printf("smf-tsn-cuc: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
