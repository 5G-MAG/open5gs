/*
 * Unit test of the mobility of a UE that joined a multicast MBS session, at the SMF (src/smf): the Xn handover (Path Switch Request) from
 * an NG-RAN node that does not support MBS, where the 5GC Individual MBS traffic delivery is in use, and the MBS assistance information
 * that the SMF gives to the NG-RAN node for the multicast MBS sessions that the UE joined. The handlers are the real ones:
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
#include "mbs-assistance.h"
#include "mbs-ctxcons.h"
#include "mbs-join.h"
#include "mbs-mobility.h"
#include "mbs-indiv.h"
#include "mbs-n19mb.h"
#include "mbs-nas.h"
#include "mbs-qosflow.h"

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
static ogs_pkbuf_t *path_switch_request_transfer_level(smf_bearer_t *qos_flow, const char *ip, uint32_t teid, int level)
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

    if (level > 0) {
        NGAP_ProtocolExtensionContainer_14713P267_t *container = CALLOC(1, sizeof(*container));
        NGAP_PathSwitchRequestTransfer_ExtIEs_t *ext = CALLOC(1, sizeof(*ext));

        ext->id = NGAP_ProtocolIE_ID_id_MBS_SupportIndicator;
        ext->criticality = NGAP_Criticality_ignore;
        ext->extensionValue.present = NGAP_PathSwitchRequestTransfer_ExtIEs__extensionValue_PR_MBS_SupportIndicator;
        ext->extensionValue.choice.MBS_SupportIndicator = CALLOC(1, sizeof(NGAP_MBS_SupportIndicator_t));
        *ext->extensionValue.choice.MBS_SupportIndicator = level >= 2 ?
            NGAP_MBS_SupportIndicator_multicast_supported_with_reception_in_RRC_inactive :
            NGAP_MBS_SupportIndicator_multicast_supported;
        ASN_SEQUENCE_ADD(&container->list, ext);
        message.iE_Extensions = (struct NGAP_ProtocolExtensionContainer *)container;
    }

    return ogs_asn_encode(&asn_DEF_NGAP_PathSwitchRequestTransfer, &message);
}

static ogs_pkbuf_t *path_switch_request_transfer(smf_bearer_t *qos_flow, const char *ip, uint32_t teid, bool mbs_support)
{
    return path_switch_request_transfer_level(qos_flow, ip, teid, mbs_support ? 1 : 0);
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

/* The Area Session ID that the PDU Session Resource Modify Request Transfer gives for the MBS session \p tmgi, in its MBS Session Setup or
 * Modify Request List: -1 for an item without one, -2 for no item of the session */
static int modify_request_area_session_id(ogs_pkbuf_t *pkbuf, const ogs_tmgi_t *tmgi)
{
    NGAP_PDUSessionResourceModifyRequestTransfer_t message;
    int found = -2;
    int i, j;

    if (!pkbuf)
        return -2;
    memset(&message, 0, sizeof(message));
    if (ogs_asn_decode(&asn_DEF_NGAP_PDUSessionResourceModifyRequestTransfer, &message, sizeof(message), pkbuf) != OGS_OK)
        return -2;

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
                found = list->list.array[j]->mBS_AreaSessionID ? (int)*list->list.array[j]->mBS_AreaSessionID : -1;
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

/* The UE has MBS subscription data that allows the multicast MBS session, and MBS assistance information for it when \p assistance is set */
static void ue_subscription(fixture_t *f, bool assistance, const ogs_tmgi_t *other)
{
    const ogs_tmgi_t *tmgi = f->mbs_sess->tmgi;
    char *mcc = ogs_plmn_id_mcc_string(&tmgi->plmn_id);
    char *mnc = ogs_plmn_id_mnc_string(&tmgi->plmn_id);
    char *id = ogs_msprintf("{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"%s\",\"mnc\":\"%s\"}}}",
            tmgi->mbs_service_id, mcc, mnc);
    char *other_id = NULL;
    char *text = NULL;
    cJSON *json = NULL;

    if (other)
        other_id = ogs_msprintf("{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"%s\",\"mnc\":\"%s\"}}}",
                other->mbs_service_id, mcc, mnc);
    text = ogs_msprintf("{\"mbsAllowed\":true,\"mbsSessionIdList\":[%s]%s%s%s}", id,
            assistance || other ? ",\"ueMbsAssistanceInfo\":[" : "", assistance ? id : (other ? other_id : ""),
            assistance || other ? "]" : "");
    json = cJSON_Parse(text);
    ogs_assert(json);
    f->smf_ue->mbs_subscription_data = OpenAPI_mbs_subscription_data_parseFromJSON(json);
    ogs_assert(f->smf_ue->mbs_subscription_data);
    f->smf_ue->mbs_subscription_data_valid = true;
    cJSON_Delete(json);
    ogs_free(text);
    ogs_free(id);
    if (other_id)
        ogs_free(other_id);
    ogs_free(mcc);
    ogs_free(mnc);
}

/* -1: the transfer has no item for the MBS session, 0: it has one without MBS Assistance Information, 1: with it */
static int assistance_in_modify_request(ogs_pkbuf_t *pkbuf, const ogs_tmgi_t *tmgi)
{
    NGAP_PDUSessionResourceModifyRequestTransfer_t message;
    int result = -1, i, j;

    memset(&message, 0, sizeof(message));
    if (!pkbuf || ogs_asn_decode(&asn_DEF_NGAP_PDUSessionResourceModifyRequestTransfer, &message, sizeof(message), pkbuf) != OGS_OK)
        return -1;

    for (i = 0; i < OGS_ASN_LIST_COUNT(message.protocolIEs); i++) {
        NGAP_PDUSessionResourceModifyRequestTransferIEs_t *ie = OGS_ASN_LIST_GET(message.protocolIEs, i);
        NGAP_MBSSessionSetuporModifyRequestList_t *list = NULL;

        if (ie->id != NGAP_ProtocolIE_ID_id_MBSSessionSetuporModifyRequestList)
            continue;
        list = ie->value.choice.MBSSessionSetuporModifyRequestList;
        for (j = 0; j < list->list.count; j++) {
            NGAP_MBSSessionSetuporModifyRequestItem_t *item = list->list.array[j];
            ogs_tmgi_t named;

            memset(&named, 0, sizeof(named));
            ogs_ngap_ASN_to_5gs_tmgi(&item->mBS_SessionID->tMGI, &named);
            if (named.mbs_service_id && strcasecmp(named.mbs_service_id, tmgi->mbs_service_id) == 0) {
                NGAP_ProtocolExtensionContainer_14713P218_t *container =
                    (NGAP_ProtocolExtensionContainer_14713P218_t *)item->iE_Extensions;

                result = 0;
                if (container && container->list.count == 1) {
                    NGAP_MBSSessionSetuporModifyRequestItem_ExtIEs_t *ext = container->list.array[0];

                    if (ext->id == NGAP_ProtocolIE_ID_id_MBS_AssistanceInformation && ext->criticality == NGAP_Criticality_ignore &&
                            ext->extensionValue.choice.MBS_AssistanceInformation &&
                            *ext->extensionValue.choice.MBS_AssistanceInformation == NGAP_MBS_AssistanceInformation_true)
                        result = 1;
                }
            }
            ogs_free(named.mbs_service_id);
        }
    }
    ogs_asn_free(&asn_DEF_NGAP_PDUSessionResourceModifyRequestTransfer, &message);
    return result;
}

/* The same for the MBS Session Setup Request List of a PDU Session Resource Setup Request Transfer */
static int assistance_in_setup_request(ogs_pkbuf_t *pkbuf, const ogs_tmgi_t *tmgi)
{
    NGAP_PDUSessionResourceSetupRequestTransfer_t message;
    int result = -1, i, j;

    memset(&message, 0, sizeof(message));
    if (!pkbuf || ogs_asn_decode(&asn_DEF_NGAP_PDUSessionResourceSetupRequestTransfer, &message, sizeof(message), pkbuf) != OGS_OK)
        return -1;

    for (i = 0; i < OGS_ASN_LIST_COUNT(message.protocolIEs); i++) {
        NGAP_PDUSessionResourceSetupRequestTransferIEs_t *ie = OGS_ASN_LIST_GET(message.protocolIEs, i);
        NGAP_MBSSessionSetupRequestList_t *list = NULL;

        if (ie->id != NGAP_ProtocolIE_ID_id_MBSSessionSetupRequestList)
            continue;
        list = ie->value.choice.MBSSessionSetupRequestList;
        for (j = 0; j < list->list.count; j++) {
            NGAP_MBSSessionSetupRequestItem_t *item = list->list.array[j];
            ogs_tmgi_t named;

            memset(&named, 0, sizeof(named));
            ogs_ngap_ASN_to_5gs_tmgi(&item->mBS_SessionID->tMGI, &named);
            if (named.mbs_service_id && strcasecmp(named.mbs_service_id, tmgi->mbs_service_id) == 0) {
                NGAP_ProtocolExtensionContainer_14713P217_t *container =
                    (NGAP_ProtocolExtensionContainer_14713P217_t *)item->iE_Extensions;

                result = 0;
                if (container && container->list.count == 1) {
                    NGAP_MBSSessionSetupRequestItem_ExtIEs_t *ext = container->list.array[0];

                    if (ext->id == NGAP_ProtocolIE_ID_id_MBS_AssistanceInformation && ext->criticality == NGAP_Criticality_ignore &&
                            ext->extensionValue.choice.MBS_AssistanceInformation &&
                            *ext->extensionValue.choice.MBS_AssistanceInformation == NGAP_MBS_AssistanceInformation_true)
                        result = 1;
                }
            }
            ogs_free(named.mbs_service_id);
        }
    }
    ogs_asn_free(&asn_DEF_NGAP_PDUSessionResourceSetupRequestTransfer, &message);
    return result;
}

/* How many items of the MBS Session Setup Request List name the session of this TMGI */
static int items_in_setup_request(ogs_pkbuf_t *pkbuf, const ogs_tmgi_t *tmgi)
{
    NGAP_PDUSessionResourceSetupRequestTransfer_t message;
    int count = 0, i, j;

    memset(&message, 0, sizeof(message));
    if (!pkbuf || ogs_asn_decode(&asn_DEF_NGAP_PDUSessionResourceSetupRequestTransfer, &message, sizeof(message), pkbuf) != OGS_OK)
        return -1;

    for (i = 0; i < OGS_ASN_LIST_COUNT(message.protocolIEs); i++) {
        NGAP_PDUSessionResourceSetupRequestTransferIEs_t *ie = OGS_ASN_LIST_GET(message.protocolIEs, i);
        NGAP_MBSSessionSetupRequestList_t *list = NULL;

        if (ie->id != NGAP_ProtocolIE_ID_id_MBSSessionSetupRequestList)
            continue;
        list = ie->value.choice.MBSSessionSetupRequestList;
        for (j = 0; j < list->list.count; j++) {
            NGAP_MBSSessionSetupRequestItem_t *item = list->list.array[j];
            ogs_tmgi_t named;

            memset(&named, 0, sizeof(named));
            ogs_ngap_ASN_to_5gs_tmgi(&item->mBS_SessionID->tMGI, &named);
            if (named.mbs_service_id && strcasecmp(named.mbs_service_id, tmgi->mbs_service_id) == 0)
                count++;
            ogs_free(named.mbs_service_id);
        }
    }
    ogs_asn_free(&asn_DEF_NGAP_PDUSessionResourceSetupRequestTransfer, &message);
    return count;
}

/* The N2 SM information of the join of the UE to the multicast MBS session (the entry that the SMF builds from the PDU SESSION
 * MODIFICATION REQUEST of the UE) */
static ogs_pkbuf_t *join_transfer(fixture_t *f)
{
    smf_mbs_nas_session_info_t info;
    ogs_list_t list;

    memset(&info, 0, sizeof(info));
    info.recognized = true;
    info.operation = SMF_MBS_NAS_OPERATION_JOIN;
    info.mbs_sess_found = true;
    info.accepted = true;
    info.tmgi = *f->mbs_sess->tmgi;
    ogs_list_init(&list);
    ogs_list_add(&list, &info.lnode);

    return ngap_build_pdu_session_resource_modify_request_transfer(f->sess, false, &list);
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
static void test_xn_handover_a8dd1738e787_24a22f5d98b0_changes_the_delivery_at_the_response_of_the_modification(void)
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
static void test_dc2c9c1d6ba9_xn_handover_to_a_node_without_mbs_support_keeps_the_individual_delivery(void)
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

/*
 * TS 23.247 V19.3.0 clause 7.2.1.3: “The SMF may also include the MBS assistance information for the MBS session in N2 SM Information, if
 * the MBS subscription data from the UDM contains the MBS assistance information which includes the ID of the MBS session that the UE
 * requests to join.”
 * TS 38.413 V19.4.0 clause 9.3.1.263: “This IE provides MBS Assistance Information as specified in TS 38.300 [8] and TS 23.247 [44].”
 */
static void test_join_a570585c0609_gives_the_mbs_assistance_information_of_the_ue(void)
{
    fixture_t f;
    ogs_pkbuf_t *pkbuf;
    ogs_tmgi_t other;

    fixture_init(&f);
    memset(&other, 0, sizeof(other));
    other.mbs_service_id = (char *)"0A0B0C";

    /* the subscription data of the UE has assistance information that includes the session: the item has the IE */
    ue_subscription(&f, true, NULL);
    pkbuf = join_transfer(&f);
    CHECK(assistance_in_modify_request(pkbuf, f.mbs_sess->tmgi) == 1);
    ogs_pkbuf_free(pkbuf);
    OpenAPI_mbs_subscription_data_free(f.smf_ue->mbs_subscription_data);
    f.smf_ue->mbs_subscription_data = NULL;

    /* assistance information for another MBS session only: the item names the session and has no IE */
    ue_subscription(&f, false, &other);
    pkbuf = join_transfer(&f);
    CHECK(assistance_in_modify_request(pkbuf, f.mbs_sess->tmgi) == 0);
    ogs_pkbuf_free(pkbuf);
    OpenAPI_mbs_subscription_data_free(f.smf_ue->mbs_subscription_data);
    f.smf_ue->mbs_subscription_data = NULL;

    /* none at all */
    ue_subscription(&f, false, NULL);
    pkbuf = join_transfer(&f);
    CHECK(assistance_in_modify_request(pkbuf, f.mbs_sess->tmgi) == 0);
    ogs_pkbuf_free(pkbuf);

    /* the data of the UE is not there (not fetched, or not valid): no IE */
    f.smf_ue->mbs_subscription_data_valid = false;
    pkbuf = join_transfer(&f);
    CHECK(assistance_in_modify_request(pkbuf, f.mbs_sess->tmgi) == 0);
    ogs_pkbuf_free(pkbuf);

    fixture_final(&f);
}

/* The MBS subscription data of the UE has this one entry of ueMbsAssistanceInfo */
static void ue_subscription_entry(fixture_t *f, const char *entry)
{
    const ogs_tmgi_t *tmgi = f->mbs_sess->tmgi;
    char *mcc = ogs_plmn_id_mcc_string(&tmgi->plmn_id);
    char *mnc = ogs_plmn_id_mnc_string(&tmgi->plmn_id);
    char *text = ogs_msprintf("{\"mbsAllowed\":true,\"mbsSessionIdList\":[{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"%s\","
            "\"mnc\":\"%s\"}}}],\"ueMbsAssistanceInfo\":[%s]}", tmgi->mbs_service_id, mcc, mnc, entry);
    cJSON *json = cJSON_Parse(text);

    ogs_assert(json);
    if (f->smf_ue->mbs_subscription_data)
        OpenAPI_mbs_subscription_data_free(f->smf_ue->mbs_subscription_data);
    f->smf_ue->mbs_subscription_data = OpenAPI_mbs_subscription_data_parseFromJSON(json);
    ogs_assert(f->smf_ue->mbs_subscription_data);
    f->smf_ue->mbs_subscription_data_valid = true;
    cJSON_Delete(json);
    ogs_free(text);
    ogs_free(mcc);
    ogs_free(mnc);
}

/* TS 29.571 V19.8.0 clause 5.9.4.1: “At least one of the tmgi IE and ssm IE shall be present.” An entry of the MBS assistance information
 * of the UE that names the multicast MBS session by its SSM only is the session of that SSM. */
static void test_assistance_information_a570585c0609_names_the_session_by_its_ssm(void)
{
    fixture_t f;
    ogs_pkbuf_t *pkbuf;

    fixture_init(&f);
    f.mbs_sess->ssm = ogs_calloc(1, sizeof(*f.mbs_sess->ssm));
    ogs_assert(f.mbs_sess->ssm);
    f.mbs_sess->ssm->src_ip_addr = ip4_of("10.0.0.9");
    f.mbs_sess->ssm->dest_ip_addr = ip4_of("232.9.9.9");

    ue_subscription_entry(&f, "{\"ssm\":{\"sourceIpAddr\":{\"ipv4Addr\":\"10.0.0.9\"},\"destIpAddr\":{\"ipv4Addr\":\"232.9.9.9\"}}}");
    CHECK(smf_ue_mbs_assistance_info(f.smf_ue, f.mbs_sess->tmgi));
    pkbuf = join_transfer(&f);
    CHECK(assistance_in_modify_request(pkbuf, f.mbs_sess->tmgi) == 1);
    ogs_pkbuf_free(pkbuf);

    /* the session of another TMGI is not named by it */
    {
        ogs_tmgi_t other = *f.mbs_sess->tmgi;

        other.mbs_service_id = (char *)"0A0B0C";
        CHECK(!smf_ue_mbs_assistance_info(f.smf_ue, &other));
    }

    /* another SSM, another source: not the session */
    ue_subscription_entry(&f, "{\"ssm\":{\"sourceIpAddr\":{\"ipv4Addr\":\"10.0.0.9\"},\"destIpAddr\":{\"ipv4Addr\":\"232.9.9.10\"}}}");
    CHECK(!smf_ue_mbs_assistance_info(f.smf_ue, f.mbs_sess->tmgi));
    ue_subscription_entry(&f, "{\"ssm\":{\"sourceIpAddr\":{\"ipv4Addr\":\"10.0.0.8\"},\"destIpAddr\":{\"ipv4Addr\":\"232.9.9.9\"}}}");
    CHECK(!smf_ue_mbs_assistance_info(f.smf_ue, f.mbs_sess->tmgi));

    /* a session without an SSM is named by its TMGI only */
    ogs_free(f.mbs_sess->ssm);
    f.mbs_sess->ssm = NULL;
    ue_subscription_entry(&f, "{\"ssm\":{\"sourceIpAddr\":{\"ipv4Addr\":\"10.0.0.9\"},\"destIpAddr\":{\"ipv4Addr\":\"232.9.9.9\"}}}");
    CHECK(!smf_ue_mbs_assistance_info(f.smf_ue, f.mbs_sess->tmgi));

    fixture_final(&f);
}

/* TS 23.247 V19.3.0 clause 6.17: “The SMF provides the "MBS assistance information for the MBS session" to the NG-RAN as part of the
 * associated PDU session information within the N2 SM information in the procedures where the associated PDU session information need
 * be sent to NG-RAN node, e.g. PDU Session modification for UE joining, handover procedure as detailed in clause 7.2.1.3 and clause
 * 7.2.3.8.1, respectively.” The PDU Session Resource Setup Request Transfer (service request, Handover Request) names the multicast MBS
 * sessions that the PDU session joined. */
static void test_setup_request_a570585c0609_f71cb9a0cf7e_gives_the_mbs_assistance_information_of_the_ue(void)
{
    fixture_t f;
    ogs_pkbuf_t *pkbuf;

    fixture_init(&f);
    f.sess->session.session_type = OGS_PDU_SESSION_TYPE_IPV4;
    f.qos_flow->qos.index = 9;
    f.qos_flow->qos.arp.priority_level = 8;

    ue_subscription(&f, true, NULL);
    pkbuf = ngap_build_pdu_session_resource_setup_request_transfer(f.sess);
    CHECK(assistance_in_setup_request(pkbuf, f.mbs_sess->tmgi) == 1);
    ogs_pkbuf_free(pkbuf);
    OpenAPI_mbs_subscription_data_free(f.smf_ue->mbs_subscription_data);
    f.smf_ue->mbs_subscription_data = NULL;

    ue_subscription(&f, false, NULL);
    pkbuf = ngap_build_pdu_session_resource_setup_request_transfer(f.sess);
    CHECK(assistance_in_setup_request(pkbuf, f.mbs_sess->tmgi) == 0);
    ogs_pkbuf_free(pkbuf);

    fixture_final(&f);
}

/* The multicast MBS session of another MB-SMF, which this SMF holds no context of and names by the QoS flows that the PDU session has for
 * it (the HANDOVER REQUEST and the service request name it so): its item has the MBS Assistance Information when the UE has some for it. */
static void test_setup_request_a570585c0609_gives_the_mbs_assistance_information_of_a_session_of_another_mb_smf(void)
{
    fixture_t f;
    ogs_tmgi_t other;
    smf_mbs_cons_flow_t flow;
    ogs_list_t flows;
    ogs_pkbuf_t *pkbuf;

    fixture_init(&f);
    f.sess->session.session_type = OGS_PDU_SESSION_TYPE_IPV4;
    f.qos_flow->qos.index = 9;
    f.qos_flow->qos.arp.priority_level = 8;
    memset(&other, 0, sizeof(other));
    other.mbs_service_id = (char *)"0A0B0C";
    other.plmn_id = f.mbs_sess->tmgi->plmn_id;
    memset(&flow, 0, sizeof(flow));
    flow.qfi = 5;
    flow.five_qi = 9;
    flow.has_arp = true;
    flow.arp_priority_level = 5;
    ogs_list_init(&flows);
    ogs_list_add(&flows, &flow.lnode);
    CHECK(smf_mbs_assoc_flows_join_cons(f.sess, &other, &flows) == 1);

    /* the UE has assistance information for that session only */
    ue_subscription(&f, false, &other);
    pkbuf = ngap_build_pdu_session_resource_setup_request_transfer(f.sess);
    CHECK(assistance_in_setup_request(pkbuf, &other) == 1);
    CHECK(assistance_in_setup_request(pkbuf, f.mbs_sess->tmgi) == 0);
    ogs_pkbuf_free(pkbuf);
    OpenAPI_mbs_subscription_data_free(f.smf_ue->mbs_subscription_data);
    f.smf_ue->mbs_subscription_data = NULL;

    /* for the session of this SMF only: the item of the other session is named without it */
    ue_subscription(&f, true, NULL);
    pkbuf = ngap_build_pdu_session_resource_setup_request_transfer(f.sess);
    CHECK(assistance_in_setup_request(pkbuf, &other) == 0);
    CHECK(assistance_in_setup_request(pkbuf, f.mbs_sess->tmgi) == 1);
    ogs_pkbuf_free(pkbuf);

    fixture_final(&f);
}

/* the ContextUpdate request of the SMF to the MB-SMF of a context that it consumes goes nowhere here */
static bool update_goes_nowhere(smf_mbs_ctx_cons_t *cons, ogs_sbi_request_t *request, bool start)
{
    return true;
}

/* The PDU session of the fixture joined only the multicast MBS session of another MB-SMF, whose context this SMF consumes (READY) */
static smf_mbs_ctx_cons_t *remote_session_only(fixture_t *f, ogs_tmgi_t *other)
{
    smf_mbs_ctx_cons_t *cons = NULL;

    CHECK(smf_mbs_sess_remove_joined_ue(f->mbs_sess, f->sess->id));
    CHECK(smf_mbs_n19mb_transport_configure("unicast"));
    smf_mbs_ctx_cons_set_update_sender(update_goes_nowhere);
    memset(other, 0, sizeof(*other));
    other->mbs_service_id = (char *)"0A0B0C";
    other->plmn_id = f->mbs_sess->tmgi->plmn_id;
    cons = smf_mbs_ctx_cons_add(other);
    ogs_assert(cons);
    cons->state = SMF_MBS_CONS_READY;
    CHECK(smf_mbs_ctx_cons_add_joined_ue(cons, f->sess->id));
    return cons;
}

static void remote_session_gone(smf_mbs_ctx_cons_t *cons)
{
    smf_mbs_ctx_cons_remove(cons);
    smf_mbs_ctx_cons_set_update_sender(NULL);
    CHECK(smf_mbs_n19mb_transport_configure("multicast"));
}

/* TS 23.247 V19.3.0 clause 7.2.8: “When the service request procedure is executed, the SMF provides the MBS session information
 * indicating that the UE joined the MBS session to the NG-RAN within N2 SM container for the associated PDU Session.” The multicast MBS
 * session of another MB-SMF that the PDU session joined, and that has no QoS flow dedicated for multicast of the PDU session yet, is named
 * all the same. */
static void test_setup_request_17f7ab63e387_names_a_session_of_another_mb_smf_that_has_no_qos_flow_yet(void)
{
    fixture_t f;
    ogs_tmgi_t other;
    smf_mbs_ctx_cons_t *cons;
    ogs_pkbuf_t *pkbuf;

    fixture_init(&f);
    f.sess->session.session_type = OGS_PDU_SESSION_TYPE_IPV4;
    f.qos_flow->qos.index = 9;
    f.qos_flow->qos.arp.priority_level = 8;
    cons = remote_session_only(&f, &other);

    pkbuf = ngap_build_pdu_session_resource_setup_request_transfer(f.sess);
    CHECK(assistance_in_setup_request(pkbuf, &other) == 0);
    ogs_pkbuf_free(pkbuf);

    /* the UE has MBS assistance information for it */
    ue_subscription(&f, false, &other);
    pkbuf = ngap_build_pdu_session_resource_setup_request_transfer(f.sess);
    CHECK(assistance_in_setup_request(pkbuf, &other) == 1);
    ogs_pkbuf_free(pkbuf);

    /* a context that is not the subscribed one (not READY) is not named */
    cons->state = SMF_MBS_CONS_FAILED;
    pkbuf = ngap_build_pdu_session_resource_setup_request_transfer(f.sess);
    CHECK(assistance_in_setup_request(pkbuf, &other) == -1);
    ogs_pkbuf_free(pkbuf);

    /* the context has the QoS flow for the PDU session: the session is named once, with the flow, not again without one */
    {
        smf_mbs_cons_flow_t flow;
        ogs_list_t flows;

        cons->state = SMF_MBS_CONS_READY;
        pkbuf = ngap_build_pdu_session_resource_setup_request_transfer(f.sess);
        CHECK(items_in_setup_request(pkbuf, &other) == 1);
        ogs_pkbuf_free(pkbuf);

        memset(&flow, 0, sizeof(flow));
        flow.qfi = 5;
        flow.five_qi = 9;
        flow.has_arp = true;
        flow.arp_priority_level = 5;
        ogs_list_init(&flows);
        ogs_list_add(&flows, &flow.lnode);
        CHECK(smf_mbs_assoc_flows_join_cons(f.sess, &other, &flows) == 1);
        pkbuf = ngap_build_pdu_session_resource_setup_request_transfer(f.sess);
        CHECK(items_in_setup_request(pkbuf, &other) == 1);
        ogs_pkbuf_free(pkbuf);
    }

    remote_session_gone(cons);
    fixture_final(&f);
}

/*
 * TS 23.247 V19.3.0 clause 7.2.3.4: “After successful handover, if the target NG-RAN node supports MBS, the SMF triggers modification of
 * the associated PDU Session at the target NG-RAN node by including the multicast MBS session related information in N2 SM Information as
 * described in step 7 of clause 7.2.1.3, which may trigger the target NG-RAN node to initiate establishment of shared delivery as described
 * in clause 7.2.1.4.” The multicast MBS session of another MB-SMF that the PDU session joined is among them.
 */
static void test_xn_handover_d6abe61b8b77_modifies_the_pdu_session_for_a_session_of_another_mb_smf(void)
{
    fixture_t f;
    ogs_tmgi_t other;
    smf_mbs_ctx_cons_t *cons;
    ogs_pkbuf_t *transfer;
    ogs_pfcp_xact_t *xact;

    fixture_init(&f);
    cons = remote_session_only(&f, &other);

    /* the NG-RAN node does not support MBS: the PDU session is associated with the context at the UPF */
    smf_mbs_indiv_ngran_support(f.sess, false);
    xact = xact_with(&f, OGS_PFCP_MODIFY_MBS_ASSOCIATE);
    CHECK(xact != NULL);
    if (xact)
        upf_accepts(&f, xact);
    drop_xacts(&f);

    transfer = path_switch_request_transfer(f.qos_flow, "10.9.9.1", 0x1001, true);
    CHECK(transfer != NULL);
    CHECK(ngap_handle_path_switch_request_transfer(f.sess, (ogs_sbi_stream_t *)&stream_marker, transfer) == OGS_OK);
    xact = xact_with(&f, OGS_PFCP_MODIFY_XN_HANDOVER);
    CHECK(xact != NULL);
    CHECK(pushed.count == 0);
    if (xact)
        upf_accepts(&f, xact);
    CHECK(answered.count == 1 && answered.n2type == OpenAPI_n2_sm_info_type_PATH_SWITCH_REQ_ACK);
    CHECK(pushed.count == 1 && pushed.state == SMF_MBS_SESSION_ACTIVATION);
    CHECK(modify_request_names(pushed.n2smbuf, &other));

    remote_session_gone(cons);
    fixture_final(&f);
}

/*
 * TS 23.247 V19.3.0 clause 7.2.3.8.1: “For Xn-based handover or Connection Resume towards an target RAN node that supports MBS multicast
 * with reception in RRC_INACTIVE state, if the source RAN does not support MBS multicast with reception in RRC_INACTIVE state, after
 * successful handover the SMF triggers a modification of the associated PDU Session and provides the MBS Assistance Information in N2 SM
 * Information.”
 * The source NG-RAN node supports MBS but not reception in RRC_INACTIVE state (the shared delivery is in use): the Xn handover to a node
 * that does, for a UE that has MBS assistance information for a session it joined.
 */
static void test_xn_handover_a570585c0609_to_a_node_with_rrc_inactive_reception_modifies_the_pdu_session(void)
{
    fixture_t f;
    ogs_pfcp_xact_t *xact;

    fixture_init(&f);
    ue_subscription(&f, true, NULL);
    smf_mbs_indiv_ngran_support_level(f.sess, 1);
    drop_xacts(&f);
    CHECK(f.sess->mbs_ngran_support == SMF_MBS_NGRAN_SUPPORT_YES && !f.sess->mbs_ngran_rrc_inactive);

    CHECK(ngap_handle_path_switch_request_transfer(f.sess, (ogs_sbi_stream_t *)&stream_marker,
                path_switch_request_transfer_level(f.qos_flow, "10.9.9.6", 0x1006, 2)) == OGS_OK);
    CHECK(f.sess->mbs_ngran_rrc_inactive);
    xact = xact_with(&f, OGS_PFCP_MODIFY_XN_HANDOVER);
    CHECK(xact != NULL);
    if (xact)
        upf_accepts(&f, xact);
    CHECK(answered.count == 1 && answered.n2type == OpenAPI_n2_sm_info_type_PATH_SWITCH_REQ_ACK);
    CHECK(pushed.count == 1 && pushed.state == SMF_MBS_SESSION_ACTIVATION);
    CHECK(assistance_in_modify_request(pushed.n2smbuf, f.mbs_sess->tmgi) == 1);
    CHECK(f.sess->mbs_ngran_support == SMF_MBS_NGRAN_SUPPORT_YES);

    /* the source node supported it already: nothing to give again */
    forget_what_was_sent();
    drop_xacts(&f);
    CHECK(ngap_handle_path_switch_request_transfer(f.sess, (ogs_sbi_stream_t *)&stream_marker,
                path_switch_request_transfer_level(f.qos_flow, "10.9.9.7", 0x1007, 2)) == OGS_OK);
    xact = xact_with(&f, OGS_PFCP_MODIFY_XN_HANDOVER);
    CHECK(xact != NULL);
    if (xact)
        upf_accepts(&f, xact);
    CHECK(answered.count == 1);
    CHECK(pushed.count == 0);

    fixture_final(&f);
}

/* The same Xn handover for a UE that has no MBS assistance information for its sessions, and to a target node that supports MBS without
 * reception in RRC_INACTIVE state: nothing to give. */
static void test_xn_handover_a570585c0609_without_assistance_information_or_rrc_inactive_reception_triggers_no_modification(void)
{
    fixture_t f;
    ogs_pfcp_xact_t *xact;

    /* no assistance information */
    fixture_init(&f);
    ue_subscription(&f, false, NULL);
    smf_mbs_indiv_ngran_support_level(f.sess, 1);
    drop_xacts(&f);
    CHECK(ngap_handle_path_switch_request_transfer(f.sess, (ogs_sbi_stream_t *)&stream_marker,
                path_switch_request_transfer_level(f.qos_flow, "10.9.9.8", 0x1008, 2)) == OGS_OK);
    xact = xact_with(&f, OGS_PFCP_MODIFY_XN_HANDOVER);
    if (xact)
        upf_accepts(&f, xact);
    CHECK(answered.count == 1 && pushed.count == 0);
    fixture_final(&f);

    /* the target node supports MBS, not reception in RRC_INACTIVE state */
    fixture_init(&f);
    ue_subscription(&f, true, NULL);
    smf_mbs_indiv_ngran_support_level(f.sess, 1);
    drop_xacts(&f);
    CHECK(ngap_handle_path_switch_request_transfer(f.sess, (ogs_sbi_stream_t *)&stream_marker,
                path_switch_request_transfer_level(f.qos_flow, "10.9.9.9", 0x1009, 1)) == OGS_OK);
    xact = xact_with(&f, OGS_PFCP_MODIFY_XN_HANDOVER);
    if (xact)
        upf_accepts(&f, xact);
    CHECK(answered.count == 1 && pushed.count == 0);
    CHECK(!f.sess->mbs_ngran_rrc_inactive);
    fixture_final(&f);
}

/* An extension container of one of the four transfers, with one MBS Support Indicator extension IE of the value (NULL: no value) */
#define LEVEL_EXT_CHECK(list_t, ie_t, field, transfer) do { \
    list_t list; \
    ie_t ie; \
    ie_t *array[1] = { &ie }; \
    NGAP_MBS_SupportIndicator_t value; \
    memset(&list, 0, sizeof(list)); \
    memset(&ie, 0, sizeof(ie)); \
    list.list.array = (void *)array; \
    list.list.count = 1; \
    ie.id = NGAP_ProtocolIE_ID_id_MBS_SupportIndicator; \
    value = NGAP_MBS_SupportIndicator_multicast_supported; \
    ie.extensionValue.choice.field = &value; \
    CHECK(smf_mbs_ngran_support_level_in_extensions((struct NGAP_ProtocolExtensionContainer *)&list, (transfer)) == 1); \
    value = NGAP_MBS_SupportIndicator_multicast_supported_with_reception_in_RRC_inactive; \
    CHECK(smf_mbs_ngran_support_level_in_extensions((struct NGAP_ProtocolExtensionContainer *)&list, (transfer)) == 2); \
    ie.id = NGAP_ProtocolIE_ID_id_PDUSetbasedHandlingIndicator; \
    CHECK(smf_mbs_ngran_support_level_in_extensions((struct NGAP_ProtocolExtensionContainer *)&list, (transfer)) == 0); \
} while (0)

/*
 * TS 23.247 V19.3.0 clause 7.2.3.8.1: “During N2 handover, if the target NG-RAN node support MBS multicast with reception in RRC_INACTIVE
 * state, it indicates to the SMF in the N2 SM information in the Handover Request Ack message that it supports MBS multicast with
 * reception in RRC_INACTIVE state.”
 * TS 38.413 V19.4.0 clause 9.3.1.210: the MBS Support Indicator IE says multicast supported, or multicast supported with reception in
 * RRC_INACTIVE state. The level that the SMF takes from the IE in each of the four transfers where the NG-RAN node gives it.
 */
static void test_mbs_support_indicator_a570585c0609_gives_the_reception_in_rrc_inactive(void)
{
    LEVEL_EXT_CHECK(NGAP_ProtocolExtensionContainer_14713P315_t, NGAP_PDUSessionResourceSetupResponseTransfer_ExtIEs_t,
            MBS_SupportIndicator, SMF_MBS_SUPPORT_SETUP_RESPONSE);
    LEVEL_EXT_CHECK(NGAP_ProtocolExtensionContainer_14713P291_t, NGAP_PDUSessionResourceModifyResponseTransfer_ExtIEs_t,
            MBS_SupportIndicator, SMF_MBS_SUPPORT_MODIFY_RESPONSE);
    LEVEL_EXT_CHECK(NGAP_ProtocolExtensionContainer_14713P267_t, NGAP_PathSwitchRequestTransfer_ExtIEs_t,
            MBS_SupportIndicator, SMF_MBS_SUPPORT_PATH_SWITCH_REQUEST);
    LEVEL_EXT_CHECK(NGAP_ProtocolExtensionContainer_14713P144_t, NGAP_HandoverRequestAcknowledgeTransfer_ExtIEs_t,
            MBS_SupportIndicator, SMF_MBS_SUPPORT_HANDOVER_REQUEST_ACK);
    CHECK(smf_mbs_ngran_support_level_in_extensions(NULL, SMF_MBS_SUPPORT_SETUP_RESPONSE) == 0);
}

/* Stand-ins for the charging of the PDU session (src/smf/pdu-chf.c): the SMF refers to these functions as weak symbols, and the link of this
 * test wraps them (--wrap in tests/unit/meson.build), so these definitions are what it calls here, whether or not the charging is linked in.
 * They record the order of the calls. */
static struct {
    int seq, joined, left, observed;
    int joined_at, observed_at, left_at;
    bool individual;
    smf_sess_t *sess;
    smf_mbs_sess_t *mbs_sess;
} charging;

void __wrap_smf_pdu_chf_joined(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess)
{
    charging.joined++;
    charging.joined_at = ++charging.seq;
    charging.sess = sess;
    charging.mbs_sess = mbs_sess;
}

void __wrap_smf_pdu_chf_left(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess)
{
    charging.left++;
    charging.left_at = ++charging.seq;
    charging.sess = sess;
    charging.mbs_sess = mbs_sess;
}

void __wrap_smf_pdu_chf_delivery_observer(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess, bool individual)
{
    charging.observed++;
    charging.observed_at = ++charging.seq;
    charging.individual = individual;
    charging.sess = sess;
    charging.mbs_sess = mbs_sess;
}

/* Case 1d23616b361e, where the two branches meet: the join is known to the charging of the PDU session before the delivery method of it is
 * told, the method goes to the charging by the observer that is set (the SMF does not set smf_pdu_chf_delivery_observer() itself: the
 * charging is told of the method when the UPF has answered, with the usage settled, smf_mbs_indiv_handle_response(), case 030dc5898d3e),
 * and the leave is told to it.
 * TS 32.255 V19.7.0 clause 5.2.2.24.3: “After joining the multicast session, the UE may move from an NG-RAN supporting MBS to an NG-RAN not supporting MBS and vice versa, which requires the handover procedure to provide the appropriate delivery method and collect the corresponding charging information.” */
static void test_1d23616b361e_the_charging_knows_the_join_before_the_delivery_method(void)
{
    fixture_t f;

    fixture_init(&f);
    memset(&charging, 0, sizeof(charging));
    smf_mbs_sess_remove_joined_ue(f.mbs_sess, f.sess->id);
    CHECK(charging.left == 1 && charging.sess == f.sess && charging.mbs_sess == f.mbs_sess);

    memset(&charging, 0, sizeof(charging));
    smf_mbs_indiv_set_delivery_observer(__wrap_smf_pdu_chf_delivery_observer);
    smf_mbs_sess_add_joined_ue(f.mbs_sess, f.sess->id);
    CHECK(charging.joined == 1 && charging.sess == f.sess && charging.mbs_sess == f.mbs_sess && charging.observed == 0);

    /* the first answer of an NG-RAN node that does not support MBS: the join, which started as shared, is individual */
    smf_mbs_indiv_ngran_support(f.sess, false);
    CHECK(charging.observed == 1 && charging.individual && charging.observed_at > charging.joined_at);
    smf_mbs_indiv_ngran_support(f.sess, true);
    CHECK(charging.observed == 2 && !charging.individual);

    /* a duplicate join is not a second join */
    smf_mbs_sess_add_joined_ue(f.mbs_sess, f.sess->id);
    CHECK(charging.joined == 1);

    smf_mbs_indiv_set_delivery_observer(NULL);
    drop_xacts(&f);
    fixture_final(&f);
}

/* the extension IEs of a Handover Request Acknowledge Transfer with the MBS Support Indicator of this value (-1: with none) */
static void handover_target(smf_sess_t *sess, int value)
{
    NGAP_ProtocolExtensionContainer_14713P144_t list;
    NGAP_HandoverRequestAcknowledgeTransfer_ExtIEs_t ie;
    NGAP_HandoverRequestAcknowledgeTransfer_ExtIEs_t *array[1] = { &ie };
    NGAP_MBS_SupportIndicator_t indicator = value;

    memset(&list, 0, sizeof(list));
    memset(&ie, 0, sizeof(ie));
    list.list.array = (void *)array;
    list.list.count = 1;
    ie.id = NGAP_ProtocolIE_ID_id_MBS_SupportIndicator;
    ie.extensionValue.choice.MBS_SupportIndicator = &indicator;
    smf_mbs_mobility_handover_target(sess, value < 0 ? NULL : (struct NGAP_ProtocolExtensionContainer *)&list);
}

/*
 * TS 23.247 V19.3.0 clause 7.2.3.8.1: “During N2 handover, if the target NG-RAN node support MBS multicast with reception in RRC_INACTIVE
 * state, it indicates to the SMF in the N2 SM information in the Handover Request Ack message that it supports MBS multicast with
 * reception in RRC_INACTIVE state.”
 * The target NG-RAN node says it with the Handover Request Acknowledge, and what it says applies when the handover has completed: the
 * individual delivery ends when the node supports MBS, and the level of the reception in RRC_INACTIVE state is the node's.
 */
static void test_1685c4b6e708_n2_handover_a570585c0609_completion_gives_the_level_of_the_target_node(void)
{
    fixture_t f;
    ogs_pfcp_xact_t *xact = NULL;

    fixture_init(&f);
    individual_delivery_in_use(&f);

    /* the acknowledge only keeps what the target node said */
    handover_target(f.sess, NGAP_MBS_SupportIndicator_multicast_supported_with_reception_in_RRC_inactive);
    CHECK(f.sess->handover.mbs_known && f.sess->handover.mbs_ngran_supported && f.sess->handover.mbs_ngran_rrc_inactive);
    CHECK(f.sess->mbs_ngran_support == SMF_MBS_NGRAN_SUPPORT_NO && !f.sess->mbs_ngran_rrc_inactive);
    CHECK(join_of(&f) != NULL && join_of(&f)->n4_associated);

    /* the completion: the shared delivery, with the reception in RRC_INACTIVE state */
    smf_mbs_mobility_handover_completed(f.sess);
    CHECK(!f.sess->handover.mbs_known);
    CHECK(f.sess->mbs_ngran_support == SMF_MBS_NGRAN_SUPPORT_YES && f.sess->mbs_ngran_rrc_inactive);
    CHECK(xacts_with(&f, OGS_PFCP_MODIFY_MBS_DISSOCIATE) == 1);
    xact = xact_with(&f, OGS_PFCP_MODIFY_MBS_DISSOCIATE);
    if (xact)
        upf_accepts(&f, xact);
    CHECK(join_of(&f) != NULL && !join_of(&f)->n4_associated && !join_of(&f)->n4_pending);

    /* a node that supports multicast without the reception in RRC_INACTIVE state */
    handover_target(f.sess, NGAP_MBS_SupportIndicator_multicast_supported);
    smf_mbs_mobility_handover_completed(f.sess);
    CHECK(f.sess->mbs_ngran_support == SMF_MBS_NGRAN_SUPPORT_YES && !f.sess->mbs_ngran_rrc_inactive);

    /* a node without the indicator: the individual delivery again */
    drop_xacts(&f);
    handover_target(f.sess, -1);
    CHECK(f.sess->handover.mbs_known && !f.sess->handover.mbs_ngran_supported);
    smf_mbs_mobility_handover_completed(f.sess);
    CHECK(f.sess->mbs_ngran_support == SMF_MBS_NGRAN_SUPPORT_NO && !f.sess->mbs_ngran_rrc_inactive);
    CHECK(xacts_with(&f, OGS_PFCP_MODIFY_MBS_ASSOCIATE) == 1);

    /* the completion of a handover that did not hear of the target node changes nothing */
    smf_mbs_mobility_handover_completed(f.sess);
    CHECK(f.sess->mbs_ngran_support == SMF_MBS_NGRAN_SUPPORT_NO);

    fixture_final(&f);
}

static struct {
    int count;
    smf_sess_t *sess;
    smf_mbs_sess_t *mbs_sess;
    bool individual;
} delivery;

static void delivery_observed(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess, bool individual)
{
    delivery.count++;
    delivery.sess = sess;
    delivery.mbs_sess = mbs_sess;
    delivery.individual = individual;
}

/*
 * Case 1d23616b361e.
 * TS 32.255 V19.7.0 clause 5.2.2.24.3: “After joining the multicast session, the UE may move from an NG-RAN supporting MBS to an NG-RAN not supporting MBS and vice versa, which requires the handover procedure to provide the appropriate delivery method and collect the corresponding charging information.”
 *
 * The move of the PDU session between an NG-RAN node that supports MBS and one that does not changes the delivery method of the multicast
 * MBS session that it joined, shared to individual and back. The observer (the charging of the PDU session, where that is built in) is told
 * of each change, once, with the PDU session, the MBS session and the new method: after an N2 handover, after a path switch, and at the first
 * answer of a node that does not support MBS.
 */
static void test_1d23616b361e_the_move_between_ngran_nodes_tells_the_delivery_method(void)
{
    fixture_t f;

    fixture_init(&f);
    memset(&delivery, 0, sizeof(delivery));
    smf_mbs_indiv_set_delivery_observer(delivery_observed);

    /* an NG-RAN node that supports MBS: the delivery is shared, as it starts, and nobody is told */
    smf_mbs_indiv_ngran_support(f.sess, true);
    CHECK(delivery.count == 0);

    /* the N2 handover to a node that does not support MBS */
    handover_target(f.sess, -1);
    smf_mbs_mobility_handover_completed(f.sess);
    CHECK(f.sess->mbs_ngran_support == SMF_MBS_NGRAN_SUPPORT_NO);
    CHECK(delivery.count == 1 && delivery.individual && delivery.sess == f.sess && delivery.mbs_sess == f.mbs_sess);

    /* the same answer again changes nothing */
    smf_mbs_indiv_ngran_support(f.sess, false);
    CHECK(delivery.count == 1);

    /* the N2 handover back to a node that supports MBS */
    handover_target(f.sess, NGAP_MBS_SupportIndicator_multicast_supported);
    smf_mbs_mobility_handover_completed(f.sess);
    CHECK(delivery.count == 2 && !delivery.individual && delivery.mbs_sess == f.mbs_sess);

    /* the Xn handover (the Path Switch Request without the MBS support information) to a node that does not */
    smf_mbs_mobility_path_switch_support(f.sess, 0);
    CHECK(delivery.count == 3 && delivery.individual);

    /* a PDU session that has not joined is not told */
    smf_mbs_sess_remove_joined_ue(f.mbs_sess, f.sess->id);
    smf_mbs_indiv_ngran_support(f.sess, true);
    CHECK(delivery.count == 3);

    smf_mbs_indiv_set_delivery_observer(NULL);
    drop_xacts(&f);
    smf_mbs_sess_add_joined_ue(f.mbs_sess, f.sess->id);
    fixture_final(&f);
}

/*
 * Cases 7fd4f3edd817 and 68fb0ceafe23: the Xn handover to a node that supports MBS, for a UE that is joined to a location dependent multicast MBS session of
 * this MB-SMF: the modification of the PDU session names the Area Session ID of the part of the session the UE is joined to, and not the
 * session alone; a session that is not location dependent is named without one.
 * TS 23.247 V19.3.0 clause 7.2.4.2.3: “If the target NG-RAN node support MBS after the completion of the handover procedure, the SMF provides the MBS session related information including the new Area session ID to NG-RAN via the PDU Session Modification procedure.”
 */
static void test_7fd4f3edd817_68fb0ceafe23_the_xn_handover_to_an_mbs_node_names_the_area_session_id_of_the_session(void)
{
    fixture_t f;
    ogs_pkbuf_t *transfer;
    ogs_pfcp_xact_t *xact;

    /* a location dependent session: its part for the area of the UE has the Area Session ID 7 */
    fixture_init(&f);
    individual_delivery_in_use(&f);
    f.mbs_sess->location_dependent = true;
    f.mbs_sess->area_session_id = 7;

    transfer = path_switch_request_transfer(f.qos_flow, "10.9.9.3", 0x1003, true);
    CHECK(transfer != NULL);
    CHECK(ngap_handle_path_switch_request_transfer(f.sess, (ogs_sbi_stream_t *)&stream_marker, transfer) == OGS_OK);
    xact = xact_with(&f, OGS_PFCP_MODIFY_XN_HANDOVER);
    CHECK(xact != NULL);
    if (xact)
        upf_accepts(&f, xact);
    CHECK(pushed.count == 1);
    CHECK(modify_request_area_session_id(pushed.n2smbuf, f.mbs_sess->tmgi) == 7);
    fixture_final(&f);

    /* a session that is not location dependent has no Area Session ID */
    fixture_init(&f);
    individual_delivery_in_use(&f);
    transfer = path_switch_request_transfer(f.qos_flow, "10.9.9.4", 0x1004, true);
    CHECK(transfer != NULL);
    CHECK(ngap_handle_path_switch_request_transfer(f.sess, (ogs_sbi_stream_t *)&stream_marker, transfer) == OGS_OK);
    xact = xact_with(&f, OGS_PFCP_MODIFY_XN_HANDOVER);
    CHECK(xact != NULL);
    if (xact)
        upf_accepts(&f, xact);
    CHECK(pushed.count == 1);
    CHECK(modify_request_area_session_id(pushed.n2smbuf, f.mbs_sess->tmgi) == -1);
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
    test_xn_handover_a8dd1738e787_24a22f5d98b0_changes_the_delivery_at_the_response_of_the_modification();
    test_dc2c9c1d6ba9_xn_handover_to_a_node_without_mbs_support_keeps_the_individual_delivery();
    test_xn_handover_from_a_node_with_mbs_support_triggers_no_modification();
    test_xn_handover_d6abe61b8b77_modifies_the_pdu_session_when_the_tunnel_is_unchanged();
    test_mbs_support_indicator_a570585c0609_gives_the_reception_in_rrc_inactive();
    test_1685c4b6e708_n2_handover_a570585c0609_completion_gives_the_level_of_the_target_node();
    test_join_a570585c0609_gives_the_mbs_assistance_information_of_the_ue();
    test_assistance_information_a570585c0609_names_the_session_by_its_ssm();
    test_setup_request_17f7ab63e387_names_a_session_of_another_mb_smf_that_has_no_qos_flow_yet();
    test_xn_handover_d6abe61b8b77_modifies_the_pdu_session_for_a_session_of_another_mb_smf();
    test_setup_request_a570585c0609_f71cb9a0cf7e_gives_the_mbs_assistance_information_of_the_ue();
    test_setup_request_a570585c0609_gives_the_mbs_assistance_information_of_a_session_of_another_mb_smf();
    test_xn_handover_a570585c0609_to_a_node_with_rrc_inactive_reception_modifies_the_pdu_session();
    test_xn_handover_a570585c0609_without_assistance_information_or_rrc_inactive_reception_triggers_no_modification();
    test_1d23616b361e_the_charging_knows_the_join_before_the_delivery_method();
    test_1d23616b361e_the_move_between_ngran_nodes_tells_the_delivery_method();
    test_7fd4f3edd817_68fb0ceafe23_the_xn_handover_to_an_mbs_node_names_the_area_session_id_of_the_session();

    printf("smf-mbs-mobility: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
