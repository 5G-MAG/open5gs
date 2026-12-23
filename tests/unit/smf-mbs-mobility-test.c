/*
 * Unit test of the mobility of a UE that joined a multicast MBS session, at the SMF (src/smf): the Xn handover (Path Switch Request) from
 * an NG-RAN node that does not support MBS, where the 5GC Individual MBS traffic delivery is in use. The handlers are the real ones:
 * ngap_handle_path_switch_request_transfer() reads a Path Switch Request Transfer that is encoded as the NG-RAN node does,
 * smf_5gc_n4_handle_session_modification_response() reads the answer of the UPF, and
 * ngap_handle_pdu_session_resource_modify_response_transfer() reads the answer of the NG-RAN node to the modification of the PDU session.
 * What the SMF sends to the AMF is caught by wrapping (ld --wrap) the functions that need a peer: smf_sbi_send_sm_context_updated_data(),
 * smf_namf_comm_send_n1_n2_message_transfer() and the lookup of a stream. The PFCP requests stay in the transactions of the node.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test smf-mbs-mobility`.
 */

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-pfcp.h"
#include "ogs-gtp.h"
#include "ogs-sbi.h"
#include "context.h"
#include "metrics.h"
#include "sbi-path.h"
#include "pfcp-path.h"
#include "n4-handler.h"
#include "ngap-handler.h"
#include "ngap-build.h"
#include "namf-build.h"
#include "mbs-join.h"
#include "mbs-indiv.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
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
    char dir[] = "/tmp/smf-mbs-mobility-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "smf-mbs-mobility", "-c", path, NULL };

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

/* ------------------------------------------------------------------------------------------------------------------
 * What the SMF sends to the AMF
 */

static int stream_marker;

/* the answers to the Update SM Context of the AMF (smf_sbi_send_sm_context_updated_data()) */
static struct {
    int count;
    OpenAPI_n2_sm_info_type_e n2type;
    ogs_pkbuf_t *n2smbuf;
} answered;

/* the N1N2 message transfers of the SMF on its own initiative */
static struct {
    int count;
    int state;
    ogs_pkbuf_t *n2smbuf;
} pushed;

static int responses_sent;

static void forget_what_was_sent(void)
{
    if (answered.n2smbuf)
        ogs_pkbuf_free(answered.n2smbuf);
    if (pushed.n2smbuf)
        ogs_pkbuf_free(pushed.n2smbuf);
    memset(&answered, 0, sizeof(answered));
    memset(&pushed, 0, sizeof(pushed));
    responses_sent = 0;
}

void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id)
{
    (void)id;
    return &stream_marker;
}

ogs_pool_id_t __wrap_ogs_sbi_id_from_stream(ogs_sbi_stream_t *stream)
{
    (void)stream;
    return OGS_MIN_POOL_ID;
}

bool __wrap_ogs_sbi_send_response(ogs_sbi_stream_t *stream, int status)
{
    (void)stream; (void)status;
    responses_sent++;
    return true;
}

void __wrap_smf_sbi_send_sm_context_updated_data(smf_sess_t *sess, ogs_sbi_stream_t *stream, OpenAPI_up_cnx_state_e up_cnx_state,
        OpenAPI_ho_state_e ho_state, ogs_pkbuf_t *n1smbuf, OpenAPI_n2_sm_info_type_e n2type, ogs_pkbuf_t *n2smbuf)
{
    (void)sess; (void)stream; (void)up_cnx_state; (void)ho_state;

    answered.count++;
    answered.n2type = n2type;
    if (n2smbuf)
        answered.n2smbuf = ogs_pkbuf_copy(n2smbuf);
    if (n1smbuf)
        ogs_pkbuf_free(n1smbuf);
    if (n2smbuf)
        ogs_pkbuf_free(n2smbuf);
}

void __wrap_smf_namf_comm_send_n1_n2_message_transfer(smf_sess_t *sess, ogs_sbi_stream_t *stream,
        smf_n1_n2_message_transfer_param_t *param)
{
    (void)sess; (void)stream;

    pushed.count++;
    pushed.state = param->state;
    if (param->n2smbuf) {
        if (pushed.n2smbuf)
            ogs_pkbuf_free(pushed.n2smbuf);
        pushed.n2smbuf = ogs_pkbuf_copy(param->n2smbuf);
        ogs_pkbuf_free(param->n2smbuf);
    }
    if (param->n1smbuf)
        ogs_pkbuf_free(param->n1smbuf);
}

/* ------------------------------------------------------------------------------------------------------------------
 * The fixture: a PDU session of a UE with a QoS flow, served by a UPF that supports MBSN4, that joined a multicast MBS session
 */

typedef struct fixture_s {
    smf_sess_t *sess;
    smf_ue_t *smf_ue;
    smf_mbs_sess_t *mbs_sess;
    smf_bearer_t *qos_flow;
    ogs_pfcp_node_t node;
    ogs_sockaddr_t addr;
    smf_mbs_qos_flow_t flows[2];
} fixture_t;

static ogs_ip_t ip4_of(const char *text)
{
    ogs_ip_t ip;
    struct in_addr a4;

    memset(&ip, 0, sizeof(ip));
    inet_pton(AF_INET, text, &a4);
    ip.ipv4 = 1;
    ip.addr = a4.s_addr;
    return ip;
}

static void fixture_init(fixture_t *f)
{
    char *expiration = smf_tmgi_gen_expiration_time(60);
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(expiration);
    int i;

    ogs_free(expiration);
    memset(f, 0, sizeof(*f));

    f->smf_ue = smf_ue_add_by_supi((char *)"imsi-001011234567892");
    ogs_assert(f->smf_ue);
    f->sess = smf_sess_add_by_psi(f->smf_ue, 1);
    ogs_assert(f->sess);
    f->sess->sm.state = (ogs_fsm_handler_t)smf_gsm_state_operational;
    f->sess->session.name = ogs_strdup("internet");
    f->sess->s_nssai.sst = 1;
    f->sess->s_nssai.sd.v = 1;
    ogs_plmn_id_build(&f->sess->serving_plmn_id, 1, 1, 2);
    f->qos_flow = smf_qos_flow_add(f->sess);

    memset(&f->addr, 0, sizeof(f->addr));
    f->addr.ogs_sa_family = AF_INET;
    f->addr.sin.sin_addr.s_addr = inet_addr("127.0.0.1");
    f->addr.sin.sin_port = htobe16(8805);
    f->node.addr_list = &f->addr;
    f->node.up_function_features.mbsn4 = 1;
    f->sess->pfcp_node = &f->node;
    f->sess->upf_n4_seid = 1;
    f->sess->smf_n4_seid = 1;
    ogs_assert(OGS_OK == ogs_getaddrinfo(&f->sess->local_ul_addr, AF_INET, "127.0.0.7", 2152, 0));
    f->sess->local_ul_teid = 1;

    ogs_assert(tmgi);
    f->mbs_sess = smf_mbs_sess_create(tmgi, true, NULL, "BROADCAST", NULL, NULL, false, NULL);
    ogs_assert(f->mbs_sess);
    ogs_free(f->mbs_sess->service_type);
    f->mbs_sess->service_type = ogs_strdup("MULTICAST");
    ogs_list_init(&f->mbs_sess->mbs_qos_flow_list);
    for (i = 0; i < 2; i++) {
        f->flows[i].qfi = i + 1;
        f->flows[i].five_qi = 9;
        ogs_list_add(&f->mbs_sess->mbs_qos_flow_list, &f->flows[i]);
    }
    f->mbs_sess->ll_ssm.dest_ip_addr = ip4_of("232.1.2.3");
    f->mbs_sess->ll_ssm.src_ip_addr = ip4_of("10.0.0.1");
    f->mbs_sess->c_teid = 0x77;
    smf_mbs_sess_add_joined_ue(f->mbs_sess, f->sess->id);

    forget_what_was_sent();
}

static void drop_xacts(fixture_t *f)
{
    ogs_pfcp_xact_t *xact, *next;

    ogs_list_for_each_safe(&f->node.local_list, next, xact)
        ogs_pfcp_xact_delete(xact);
}

static void fixture_final(fixture_t *f)
{
    drop_xacts(f);
    forget_what_was_sent();
    ogs_list_init(&f->mbs_sess->mbs_qos_flow_list);
    smf_mbs_sess_release(f->mbs_sess);
    f->sess->pfcp_node = NULL;
    smf_ue_remove(f->smf_ue);
}

/* The number of Session Modification Requests of the transactions of the node that have the flag */
static int xacts_with(fixture_t *f, uint64_t flag)
{
    ogs_pfcp_xact_t *xact = NULL;
    int n = 0;

    ogs_list_for_each(&f->node.local_list, xact)
        if (xact->modify_flags & flag)
            n++;
    return n;
}

static ogs_pfcp_xact_t *xact_with(fixture_t *f, uint64_t flag)
{
    ogs_pfcp_xact_t *xact = NULL;

    ogs_list_for_each(&f->node.local_list, xact)
        if (xact->modify_flags & flag)
            return xact;
    return NULL;
}

/* ------------------------------------------------------------------------------------------------------------------
 * The messages of the NG-RAN node, encoded as it does
 */

/* A Path Switch Request Transfer: the DL tunnel of the target NG-RAN node, the QoS flow accepted, and the MBS Support Indicator when
 * the target NG-RAN node supports MBS */
static ogs_pkbuf_t *path_switch_request_transfer(smf_bearer_t *qos_flow, const char *ip, uint32_t teid, bool mbs_support)
{
    NGAP_PathSwitchRequestTransfer_t message;
    NGAP_GTPTunnel_t *gTPTunnel = NULL;
    NGAP_QosFlowAcceptedItem_t *item = NULL;
    ogs_ip_t addr = ip4_of(ip);

    memset(&message, 0, sizeof(message));

    message.dL_NGU_UP_TNLInformation = CALLOC(1, sizeof(NGAP_UPTransportLayerInformation_t));
    message.dL_NGU_UP_TNLInformation->present = NGAP_UPTransportLayerInformation_PR_gTPTunnel;
    gTPTunnel = CALLOC(1, sizeof(NGAP_GTPTunnel_t));
    message.dL_NGU_UP_TNLInformation->choice.gTPTunnel = gTPTunnel;
    ogs_asn_ip_to_BIT_STRING(&addr, &gTPTunnel->transportLayerAddress);
    ogs_asn_uint32_to_OCTET_STRING(teid, &gTPTunnel->gTP_TEID);

    message.qosFlowAcceptedList = CALLOC(1, sizeof(NGAP_QosFlowAcceptedList_t));
    item = CALLOC(1, sizeof(NGAP_QosFlowAcceptedItem_t));
    item->qosFlowIdentifier = qos_flow->qfi;
    ASN_SEQUENCE_ADD(&message.qosFlowAcceptedList->list, item);

    if (mbs_support) {
        NGAP_ProtocolExtensionContainer_14713P267_t *container = CALLOC(1, sizeof(*container));
        NGAP_PathSwitchRequestTransfer_ExtIEs_t *ext = CALLOC(1, sizeof(*ext));

        ext->id = NGAP_ProtocolIE_ID_id_MBS_SupportIndicator;
        ext->criticality = NGAP_Criticality_ignore;
        ext->extensionValue.present = NGAP_PathSwitchRequestTransfer_ExtIEs__extensionValue_PR_MBS_SupportIndicator;
        ext->extensionValue.choice.MBS_SupportIndicator = CALLOC(1, sizeof(NGAP_MBS_SupportIndicator_t));
        *ext->extensionValue.choice.MBS_SupportIndicator = NGAP_MBS_SupportIndicator_multicast_supported;
        ASN_SEQUENCE_ADD(&container->list, ext);
        message.iE_Extensions = (struct NGAP_ProtocolExtensionContainer *)container;
    }

    return ogs_asn_encode(&asn_DEF_NGAP_PathSwitchRequestTransfer, &message);
}

/* A PDU Session Resource Modify Response Transfer with the MBS Support Indicator, or without */
static ogs_pkbuf_t *modify_response_transfer(bool mbs_support)
{
    NGAP_PDUSessionResourceModifyResponseTransfer_t message;

    memset(&message, 0, sizeof(message));

    if (mbs_support) {
        NGAP_ProtocolExtensionContainer_14713P291_t *container = CALLOC(1, sizeof(*container));
        NGAP_PDUSessionResourceModifyResponseTransfer_ExtIEs_t *ext = CALLOC(1, sizeof(*ext));

        ext->id = NGAP_ProtocolIE_ID_id_MBS_SupportIndicator;
        ext->criticality = NGAP_Criticality_ignore;
        ext->extensionValue.present =
            NGAP_PDUSessionResourceModifyResponseTransfer_ExtIEs__extensionValue_PR_MBS_SupportIndicator;
        ext->extensionValue.choice.MBS_SupportIndicator = CALLOC(1, sizeof(NGAP_MBS_SupportIndicator_t));
        *ext->extensionValue.choice.MBS_SupportIndicator = NGAP_MBS_SupportIndicator_multicast_supported;
        ASN_SEQUENCE_ADD(&container->list, ext);
        message.iE_Extensions = (struct NGAP_ProtocolExtensionContainer *)container;
    }

    return ogs_asn_encode(&asn_DEF_NGAP_PDUSessionResourceModifyResponseTransfer, &message);
}

/* Whether the PDU Session Resource Modify Request Transfer names the MBS session in its MBS Session Setup or Modify Request List */
static bool modify_request_names(ogs_pkbuf_t *pkbuf, const ogs_tmgi_t *tmgi)
{
    NGAP_PDUSessionResourceModifyRequestTransfer_t message;
    bool found = false;
    int i, j;

    if (!pkbuf)
        return false;
    memset(&message, 0, sizeof(message));
    if (ogs_asn_decode(&asn_DEF_NGAP_PDUSessionResourceModifyRequestTransfer, &message, sizeof(message), pkbuf) != OGS_OK)
        return false;

    for (i = 0; i < OGS_ASN_LIST_COUNT(message.protocolIEs); i++) {
        NGAP_PDUSessionResourceModifyRequestTransferIEs_t *ie = OGS_ASN_LIST_GET(message.protocolIEs, i);
        NGAP_MBSSessionSetuporModifyRequestList_t *list = NULL;

        if (ie->id != NGAP_ProtocolIE_ID_id_MBSSessionSetuporModifyRequestList)
            continue;
        list = ie->value.choice.MBSSessionSetuporModifyRequestList;
        for (j = 0; j < list->list.count; j++) {
            ogs_tmgi_t named;

            memset(&named, 0, sizeof(named));
            ogs_ngap_ASN_to_5gs_tmgi(&list->list.array[j]->mBS_SessionID->tMGI, &named);
            if (named.mbs_service_id && strcasecmp(named.mbs_service_id, tmgi->mbs_service_id) == 0)
                found = true;
            ogs_free(named.mbs_service_id);
        }
    }
    ogs_asn_free(&asn_DEF_NGAP_PDUSessionResourceModifyRequestTransfer, &message);
    return found;
}

static smf_mbs_join_t *join_of(fixture_t *f)
{
    return smf_mbs_sess_find_join(f->mbs_sess, f->sess->id);
}

/* The UPF answers the Session Modification Request of the transaction: accepted */
static void upf_accepts(fixture_t *f, ogs_pfcp_xact_t *xact)
{
    ogs_pfcp_session_modification_response_t rsp;

    memset(&rsp, 0, sizeof(rsp));
    rsp.cause.presence = 1;
    rsp.cause.u8 = OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
    smf_5gc_n4_handle_session_modification_response(f->sess, xact, &rsp);
}

/* A PDU session whose NG-RAN node did not support MBS: the data of the multicast MBS session that the UE joined reaches it over the
 * N3 tunnel of the PDU session (the individual delivery) */
static void individual_delivery_in_use(fixture_t *f)
{
    ogs_pfcp_xact_t *xact = NULL;

    smf_mbs_indiv_ngran_support(f->sess, false);
    CHECK(join_of(f) != NULL && join_of(f)->n4_associated);
    CHECK(f->sess->mbs_ngran_support == SMF_MBS_NGRAN_SUPPORT_NO);

    /* the UPF answers the association */
    xact = xact_with(f, OGS_PFCP_MODIFY_MBS_ASSOCIATE);
    CHECK(xact != NULL);
    if (xact)
        upf_accepts(f, xact);
    CHECK(join_of(f) != NULL && !join_of(f)->n4_pending);
    drop_xacts(f);
}

/*
 * TS 23.247 V19.3.0 clause 7.2.3.4: “After successful handover, if the target NG-RAN node supports MBS, the SMF triggers modification of
 * the associated PDU Session at the target NG-RAN node by including the multicast MBS session related information in N2 SM Information as
 * described in step 7 of clause 7.2.1.3, which may trigger the target NG-RAN node to initiate establishment of shared delivery as described
 * in clause 7.2.1.4.”
 * TS 23.247 V19.3.0 clause 7.2.3.4: “Based on the response of PDU session modification procedure, the SMF changes the MBS session data
 * delivery method from 5GC Individual MBS traffic delivery method to 5GC shared MBS traffic delivery method”
 *
 * The Xn handover from a NG-RAN node that does not support MBS to one that does: the delivery stays individual when the Path Switch
 * Request is read, the Path Switch Request Acknowledge goes to the AMF, and then the SMF modifies the PDU session at the target node with
 * the MBS session in the N2 SM information.
 */
static void test_xn_handover_to_an_mbs_node_d6abe61b8b77_modifies_the_pdu_session_after_the_acknowledge(void)
{
    fixture_t f;
    ogs_pkbuf_t *transfer;
    ogs_pfcp_xact_t *xact;
    int rv;

    fixture_init(&f);
    individual_delivery_in_use(&f);

    transfer = path_switch_request_transfer(f.qos_flow, "10.9.9.1", 0x1001, true);
    CHECK(transfer != NULL);
    rv = ngap_handle_path_switch_request_transfer(f.sess, (ogs_sbi_stream_t *)&stream_marker, transfer);
    CHECK(rv == OGS_OK);

    /* the new DL tunnel goes to the UPF (the transaction is the one of the path switch), the delivery is still individual, and the SMF
     * has not asked the NG-RAN node for anything yet */
    xact = xact_with(&f, OGS_PFCP_MODIFY_XN_HANDOVER);
    CHECK(xact != NULL);
    CHECK(f.sess->mbs_ngran_support == SMF_MBS_NGRAN_SUPPORT_NO);
    CHECK(join_of(&f) != NULL && join_of(&f)->n4_associated);
    CHECK(xacts_with(&f, OGS_PFCP_MODIFY_MBS_DISSOCIATE) == 0);
    CHECK(pushed.count == 0);
    CHECK(answered.count == 0);

    /* the UPF answers: the SMF acknowledges the path switch to the AMF, and then triggers the modification of the PDU session */
    if (xact)
        upf_accepts(&f, xact);
    CHECK(answered.count == 1 && answered.n2type == OpenAPI_n2_sm_info_type_PATH_SWITCH_REQ_ACK);
    CHECK(pushed.count == 1);
    CHECK(pushed.state == SMF_MBS_SESSION_ACTIVATION);
    CHECK(modify_request_names(pushed.n2smbuf, f.mbs_sess->tmgi));

    /* still individual until the NG-RAN node answers */
    CHECK(f.sess->mbs_ngran_support == SMF_MBS_NGRAN_SUPPORT_NO);
    CHECK(join_of(&f) != NULL && join_of(&f)->n4_associated);
    CHECK(xacts_with(&f, OGS_PFCP_MODIFY_MBS_DISSOCIATE) == 0);

    fixture_final(&f);
}

/* TS 23.247 V19.3.0 clause 7.2.3.4: “Based on the response of PDU session modification procedure, the SMF changes the MBS session data
 * delivery method from 5GC Individual MBS traffic delivery method to 5GC shared MBS traffic delivery method, and sends N4 Session
 * modification message to UPF to configure UPF to not forward the received multicast MBS session data via the associated PDU Session.” */
static void test_xn_handover_a8dd1738e787_changes_the_delivery_at_the_response_of_the_modification(void)
{
    fixture_t f;
    ogs_pkbuf_t *transfer;
    ogs_pfcp_xact_t *xact;

    fixture_init(&f);
    individual_delivery_in_use(&f);

    transfer = path_switch_request_transfer(f.qos_flow, "10.9.9.2", 0x1002, true);
    ngap_handle_path_switch_request_transfer(f.sess, (ogs_sbi_stream_t *)&stream_marker, transfer);
    xact = xact_with(&f, OGS_PFCP_MODIFY_XN_HANDOVER);
    CHECK(xact != NULL);
    if (xact)
        upf_accepts(&f, xact);
    CHECK(pushed.count == 1);

    /* the NG-RAN node answers the modification with the MBS Support Indicator: the shared delivery from now on, the UPF is told to
     * stop forwarding the data over the PDU session */
    transfer = modify_response_transfer(true);
    CHECK(transfer != NULL);
    CHECK(ngap_handle_pdu_session_resource_modify_response_transfer(f.sess, (ogs_sbi_stream_t *)&stream_marker, transfer) == OGS_OK);
    CHECK(f.sess->mbs_ngran_support == SMF_MBS_NGRAN_SUPPORT_YES);
    CHECK(join_of(&f) != NULL && !join_of(&f)->n4_associated);
    CHECK(xacts_with(&f, OGS_PFCP_MODIFY_MBS_DISSOCIATE) == 1);

    fixture_final(&f);
}

/* TS 23.247 V19.3.0 clause 7.2.3.4: “In the Path Switch Request message, the target NG-RAN node, if MBS-capable, indicates it supports MBS
 * to the SMF in the N2 SM information.” A target node that does not give the indicator does not support MBS: the delivery stays
 * individual and there is no modification of the PDU session to trigger. */
static void test_xn_handover_to_a_node_without_mbs_support_keeps_the_individual_delivery(void)
{
    fixture_t f;
    ogs_pkbuf_t *transfer;
    ogs_pfcp_xact_t *xact;

    fixture_init(&f);
    individual_delivery_in_use(&f);

    transfer = path_switch_request_transfer(f.qos_flow, "10.9.9.3", 0x1003, false);
    CHECK(ngap_handle_path_switch_request_transfer(f.sess, (ogs_sbi_stream_t *)&stream_marker, transfer) == OGS_OK);
    xact = xact_with(&f, OGS_PFCP_MODIFY_XN_HANDOVER);
    CHECK(xact != NULL);
    if (xact)
        upf_accepts(&f, xact);

    CHECK(answered.count == 1 && answered.n2type == OpenAPI_n2_sm_info_type_PATH_SWITCH_REQ_ACK);
    CHECK(pushed.count == 0);
    CHECK(f.sess->mbs_ngran_support == SMF_MBS_NGRAN_SUPPORT_NO);
    CHECK(join_of(&f) != NULL && join_of(&f)->n4_associated);
    CHECK(xacts_with(&f, OGS_PFCP_MODIFY_MBS_DISSOCIATE) == 0);

    fixture_final(&f);
}

/* The source NG-RAN node supports MBS (the shared delivery): the Xn handover to another node that does, which has the MBS session
 * context of the UE from the source node, needs no modification from the SMF. Basis: the modification of clause 7.2.3.4 is for the
 * handover from an NG-RAN node not supporting MBS. */
static void test_xn_handover_from_a_node_with_mbs_support_triggers_no_modification(void)
{
    fixture_t f;
    ogs_pkbuf_t *transfer;
    ogs_pfcp_xact_t *xact;

    fixture_init(&f);
    smf_mbs_indiv_ngran_support(f.sess, true);
    drop_xacts(&f);
    CHECK(f.sess->mbs_ngran_support == SMF_MBS_NGRAN_SUPPORT_YES);

    transfer = path_switch_request_transfer(f.qos_flow, "10.9.9.4", 0x1004, true);
    CHECK(ngap_handle_path_switch_request_transfer(f.sess, (ogs_sbi_stream_t *)&stream_marker, transfer) == OGS_OK);
    xact = xact_with(&f, OGS_PFCP_MODIFY_XN_HANDOVER);
    CHECK(xact != NULL);
    if (xact)
        upf_accepts(&f, xact);

    CHECK(answered.count == 1);
    CHECK(pushed.count == 0);
    CHECK(f.sess->mbs_ngran_support == SMF_MBS_NGRAN_SUPPORT_YES);

    fixture_final(&f);
}

/* The same, when the target NG-RAN node gives the DL tunnel that the UPF has already (nothing to modify at the UPF): the path switch is
 * acknowledged at once, and the modification of the PDU session follows the acknowledge. */
static void test_xn_handover_d6abe61b8b77_modifies_the_pdu_session_when_the_tunnel_is_unchanged(void)
{
    fixture_t f;
    ogs_pkbuf_t *transfer;

    fixture_init(&f);
    individual_delivery_in_use(&f);
    f.sess->remote_dl_ip = ip4_of("10.9.9.5");
    f.sess->remote_dl_ip.len = OGS_IPV4_LEN; /* as the SMF reads it from the transport layer address */
    f.sess->remote_dl_teid = 0x1005;
    f.qos_flow->dl_far->apply_action = OGS_PFCP_APPLY_ACTION_FORW;

    transfer = path_switch_request_transfer(f.qos_flow, "10.9.9.5", 0x1005, true);
    CHECK(ngap_handle_path_switch_request_transfer(f.sess, (ogs_sbi_stream_t *)&stream_marker, transfer) == OGS_OK);
    CHECK(xacts_with(&f, OGS_PFCP_MODIFY_XN_HANDOVER) == 0);
    CHECK(answered.count == 1 && answered.n2type == OpenAPI_n2_sm_info_type_PATH_SWITCH_REQ_ACK);
    CHECK(pushed.count == 1 && pushed.state == SMF_MBS_SESSION_ACTIVATION);
    CHECK(modify_request_names(pushed.n2smbuf, f.mbs_sess->tmgi));
    CHECK(f.sess->mbs_ngran_support == SMF_MBS_NGRAN_SUPPORT_NO);
    CHECK(join_of(&f) != NULL && join_of(&f)->n4_associated);

    fixture_final(&f);
}

int main(void)
{
    /* ogs_app_initialize() initialises the core library itself */
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    CHECK(ogs_pfcp_xact_init() == OGS_OK);

    test_xn_handover_to_an_mbs_node_d6abe61b8b77_modifies_the_pdu_session_after_the_acknowledge();
    test_xn_handover_a8dd1738e787_changes_the_delivery_at_the_response_of_the_modification();
    test_xn_handover_to_a_node_without_mbs_support_keeps_the_individual_delivery();
    test_xn_handover_from_a_node_with_mbs_support_triggers_no_modification();
    test_xn_handover_d6abe61b8b77_modifies_the_pdu_session_when_the_tunnel_is_unchanged();

    printf("smf-mbs-mobility: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
