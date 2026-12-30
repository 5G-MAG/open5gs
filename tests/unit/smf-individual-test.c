/*
 * 5GC Individual MBS traffic delivery at the SMF: a PDU session joins a multicast MBS session, and what the UE (N1), the NG-RAN
 * (N2), the UPF of the PDU session (N4) and the MB-UPF (N4mb) are sent. The test answers for the NG-RAN and for both UPFs. Runs
 * on its own with `meson test smf-individual`.
 */

#include "sbi-path.h"
#include "pfcp-path.h"
#include "gsm-handler.h"
#include "gsm-build.h"
#include "ngap-build.h"
#include "ngap-handler.h"
#include "nsmf-handler.h"
#include "nmbsmf-handler.h"
#include "namf-build.h"
#include "namf-handler.h"
#include "nudm-handler.h"
#include "n4-handler.h"
#include "mbs-restore.h"
#include "mbs-nas.h"
#include "mbs-join.h"
#include "mbs-assoc.h"
#include "mbs-individual.h"
#include "gsm-command.h"
#include "mbs-location.h"
#include "mbs-security.h"
#include "pdu-charging.h"
#include "n4mb-build.h"
#include "n4mb-handler.h"
#include "metrics.h"
#include "smf-sm.h"
#include "s5c-handler.h"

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
    "        - address: 127.0.0.8\n"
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
    "  mbsIndividualDelivery:\n"
    "    enabled: true\n";

static ogs_pfcp_node_t *upf, *mb_upf;

static int smf_context_setup(void)
{
    char dir[] = "/tmp/smf-individual-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "smf-individual", "-c", path, NULL };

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

    ogs_assert(ogs_list_first(&ogs_pfcp_self()->pfcp_list));
    ogs_pfcp_self()->pfcp_addr = ((ogs_socknode_t *)ogs_list_first(&ogs_pfcp_self()->pfcp_list))->addr;
    upf = ogs_list_first(&ogs_pfcp_self()->pfcp_peer_list);
    ogs_assert(upf);
    mb_upf = ogs_list_next(upf);
    ogs_assert(mb_upf);
    mb_upf->sm.state = (ogs_fsm_handler_t)smf_pfcp_state_associated;
    upf->up_function_features.ftup = 1;
    upf->up_function_features.mbsn4 = 1;
    ogs_pfcp_xact_init();
    return ogs_pfcp_ue_pool_generate();
}

/* === What the SMF sends =============================================== */

/* N4 and N4mb: the messages since the last forget_messages() */
typedef struct n4_message_s {
    ogs_pfcp_node_t *node;
    uint64_t seid;
    uint8_t type;
    ogs_pfcp_xact_t *xact;
    ogs_pfcp_message_t *message;
    ogs_pkbuf_t *pkbuf;
} n4_message_t;

static n4_message_t n4[16];
static int num_of_n4;

int __wrap_ogs_pfcp_xact_update_tx(ogs_pfcp_xact_t *xact, ogs_pfcp_header_t *hdesc, ogs_pkbuf_t *pkbuf);
int __wrap_ogs_pfcp_xact_update_tx(ogs_pfcp_xact_t *xact, ogs_pfcp_header_t *hdesc, ogs_pkbuf_t *pkbuf)
{
    n4_message_t *sent = &n4[num_of_n4++];
    ogs_pfcp_header_t *h = NULL;

    ogs_assert(num_of_n4 <= OGS_ARRAY_SIZE(n4));
    ogs_pkbuf_push(pkbuf, OGS_PFCP_HEADER_LEN);
    h = (ogs_pfcp_header_t *)pkbuf->data;
    memset(h, 0, OGS_PFCP_HEADER_LEN);
    h->version = 1;
    h->seid_presence = 1;
    h->type = hdesc->type;
    sent->node = xact->node;
    sent->seid = hdesc->seid;
    sent->type = hdesc->type;
    sent->xact = xact;
    sent->pkbuf = pkbuf;
    sent->message = ogs_pfcp_parse_msg(pkbuf);
    ogs_assert(sent->message);
    return OGS_OK;
}

int __wrap_ogs_pfcp_xact_commit(ogs_pfcp_xact_t *xact);
int __wrap_ogs_pfcp_xact_commit(ogs_pfcp_xact_t *xact)
{
    return OGS_OK;
}

/* N1N2MessageTransfer */
static struct {
    int count;
    ogs_pkbuf_t *n1, *n2;
} n1n2;

void __wrap_smf_namf_comm_send_n1_n2_message_transfer(
        smf_sess_t *sess, ogs_sbi_stream_t *stream, smf_n1_n2_message_transfer_param_t *param);
void __wrap_smf_namf_comm_send_n1_n2_message_transfer(
        smf_sess_t *sess, ogs_sbi_stream_t *stream, smf_n1_n2_message_transfer_param_t *param)
{
    if (n1n2.n1)
        ogs_pkbuf_free(n1n2.n1);
    if (n1n2.n2)
        ogs_pkbuf_free(n1n2.n2);
    n1n2.count++;
    n1n2.n1 = param->n1smbuf;
    n1n2.n2 = param->n2smbuf;
}

/* Namf_EventExposure: the last subscription, and the subscriptions ended */
static struct {
    int count;
    int state;
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request;
    OpenAPI_amf_event_subscription_t *subscription;
    int deleted;
    char deleted_uri[128];
} evts;
/* The requests to the UDM, and those of them for the MBS subscription data */
static struct {
    int count, mbs_data;
} udm;

/* Nchf_ConvergedCharging: the last Charging Data Request */
static struct {
    int count, discovered;
    bool refuse_to_send;
    char uri[256];
    OpenAPI_charging_data_request_t *data;
    ogs_sbi_client_cb_f cb;
    void *cb_data;
} chf;

static void forget_charging_request(void)
{
    if (chf.data)
        OpenAPI_charging_data_request_free(chf.data);
    chf.data = NULL;
}

static void take_charging_request(ogs_sbi_request_t *request, ogs_sbi_client_cb_f cb, void *data)
{
    cJSON *item = request->http.content ? cJSON_Parse(request->http.content) : NULL;

    forget_charging_request();
    chf.count++;
    chf.cb = cb;
    chf.cb_data = data;
    ogs_cpystrn(chf.uri, request->h.uri ? request->h.uri : "/nchf-convergedcharging/v3/chargingdata", sizeof(chf.uri));
    CHECK(item != NULL);
    chf.data = OpenAPI_charging_data_request_parseFromJSON(item);
    CHECK(chf.data != NULL);
    cJSON_Delete(item);
}

static void forget_subscription_request(void)
{
    if (evts.request) {
        ogs_sbi_message_free(&evts.message);
        ogs_sbi_request_free(evts.request);
    }
    evts.request = NULL;
    evts.subscription = NULL;
}

int __wrap_smf_sbi_discover_and_send(OpenAPI_service_name_e service_name, ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(smf_sess_t *sess, void *data), smf_sess_t *sess, ogs_sbi_stream_t *to, int state, void *data);
int __wrap_smf_sbi_discover_and_send(OpenAPI_service_name_e service_name, ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(smf_sess_t *sess, void *data), smf_sess_t *sess, ogs_sbi_stream_t *to, int state, void *data)
{
    if (discovery_option)
        ogs_sbi_discovery_option_free(discovery_option);
    if (service_name == OpenAPI_service_name_nudm_sdm || service_name == OpenAPI_service_name_nudm_uecm) {
        udm.count++;
        if (service_name == OpenAPI_service_name_nudm_sdm && state == SMF_SDM_STATE_MBS_FETCH)
            udm.mbs_data++;
        return OGS_OK;
    }
    if (service_name == OpenAPI_service_name_nchf_convergedcharging) {
        ogs_sbi_request_t *request = build(sess, data);

        ogs_assert(request);
        CHECK(state == SMF_NCHF_STATE_PDU_SESSION);
        chf.discovered++;
        take_charging_request(request, NULL, NULL);
        ogs_sbi_request_free(request);
        return OGS_OK;
    }
    CHECK(service_name == OpenAPI_service_name_namf_evts);
    forget_subscription_request();
    evts.count++;
    evts.state = state;
    evts.request = build(sess, data);
    ogs_assert(evts.request);
    if (!evts.request->h.uri)
        evts.request->h.uri = ogs_strdup("/namf-evts/v1/subscriptions");
    CHECK(ogs_sbi_parse_request(&evts.message, evts.request) == OGS_OK);
    if (evts.message.AmfCreateEventSubscription)
        evts.subscription = evts.message.AmfCreateEventSubscription->subscription;
    CHECK(evts.subscription != NULL);
    return OGS_OK;
}

bool __wrap_ogs_sbi_send_request_to_client(
        ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb, ogs_sbi_request_t *request, void *data);
bool __wrap_ogs_sbi_send_request_to_client(
        ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb, ogs_sbi_request_t *request, void *data)
{
    if (!strcmp(request->h.method, OGS_SBI_HTTP_METHOD_DELETE)) {
        evts.deleted++;
        ogs_cpystrn(evts.deleted_uri, request->h.uri, sizeof(evts.deleted_uri));
    } else {
        if (chf.refuse_to_send)
            return false;
        take_charging_request(request, client_cb, data);
    }
    return true;
}

/* The answers to the AMF */
static struct {
    ogs_sbi_stream_common_t common;
} stream;
static ogs_sbi_server_t server;
static ogs_sbi_server_actions_t server_actions;
static struct {
    int count, status;
    ogs_sbi_app_errno_e cause;
    ogs_pkbuf_t *n1, *n2;
} answer;

static bool send_response(ogs_sbi_stream_t *to, ogs_sbi_response_t *response)
{
    ogs_sbi_message_t message;
    ogs_pkbuf_t *part = NULL;

    if (answer.n1)
        ogs_pkbuf_free(answer.n1);
    if (answer.n2)
        ogs_pkbuf_free(answer.n2);
    answer.n1 = answer.n2 = NULL;
    answer.count++;
    answer.status = response->status;
    response->h.uri = ogs_strdup("/nsmf-pdusession/v1/sm-contexts/1/modify");
    if (ogs_sbi_parse_response(&message, response) == OGS_OK) {
        if (message.SmContextUpdateError && message.SmContextUpdateError->error && message.SmContextUpdateError->error->cause)
            answer.cause = ogs_sbi_app_errno(message.SmContextUpdateError->error->cause);
        part = ogs_sbi_find_part_by_content_id(&message, (char *)OGS_SBI_CONTENT_5GNAS_SM_ID);
        if (part)
            answer.n1 = ogs_pkbuf_copy(part);
        part = ogs_sbi_find_part_by_content_id(&message, (char *)OGS_SBI_CONTENT_NGAP_SM_ID);
        if (part)
            answer.n2 = ogs_pkbuf_copy(part);
        ogs_sbi_message_free(&message);
    }
    ogs_sbi_response_free(response);
    return true;
}

#define STREAM ((ogs_sbi_stream_t *)&stream)

/* the stream of a request that waits for the UPF */
void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id);
void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id)
{
    return id == stream.common.id ? STREAM : NULL;
}

static void stream_init(void)
{
    server_actions.send_response = send_response;
    server.actions = &server_actions;
    stream.common.server = &server;
    stream.common.id = OGS_MIN_POOL_ID;
}

static void forget_messages(void)
{
    int i;

    for (i = 0; i < num_of_n4; i++) {
        ogs_pfcp_message_free(n4[i].message);
        ogs_pkbuf_free(n4[i].pkbuf);
    }
    memset(n4, 0, sizeof(n4));
    num_of_n4 = 0;
    if (n1n2.n1)
        ogs_pkbuf_free(n1n2.n1);
    if (n1n2.n2)
        ogs_pkbuf_free(n1n2.n2);
    memset(&n1n2, 0, sizeof(n1n2));
    if (answer.n1)
        ogs_pkbuf_free(answer.n1);
    if (answer.n2)
        ogs_pkbuf_free(answer.n2);
    memset(&answer, 0, sizeof(answer));
    evts.count = evts.deleted = 0;
    memset(&udm, 0, sizeof(udm));
}

/* The last modification of the PFCP session \p seid at \p node, with a MBS session in it for the UPF */
static n4_message_t *last_n4(ogs_pfcp_node_t *node, uint64_t seid)
{
    int i;

    for (i = num_of_n4 - 1; i >= 0; i--)
        if (n4[i].node == node && n4[i].seid == seid)
            return &n4[i];
    return NULL;
}

/* === The UE, the PDU session and the MBS session ====================== */

#define PSI 5
#define PTI 7
#define UPF_SEID(__N) (0x1000 + (__N))
#define MB_UPF_SEID 0x2000
#define SERVICE_ID "00ABCD"
#define OTHER_SERVICE_ID "00ABCE"

static smf_sess_t *pdu_session(int n)
{
    static const char *data = "{\"mbsAllowed\":true,\"mbsSessionIdList\":["
        "{\"tmgi\":{\"mbsServiceId\":\"" SERVICE_ID "\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}},"
        "{\"tmgi\":{\"mbsServiceId\":\"" OTHER_SERVICE_ID "\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}]}";
    char *supi = ogs_msprintf("imsi-0010112345678%02d", n);
    smf_ue_t *smf_ue = smf_ue_add_by_supi(supi);
    smf_sess_t *sess = NULL;
    smf_bearer_t *qos_flow = NULL;
    cJSON *item = cJSON_Parse(data);

    ogs_free(supi);
    ogs_assert(smf_ue && item);
    smf_ue->mbs_subscription_data = OpenAPI_mbs_subscription_data_parseFromJSON(item);
    ogs_assert(smf_ue->mbs_subscription_data);
    smf_ue->mbs_subscription_data_valid = true;
    cJSON_Delete(item);

    sess = smf_sess_add_by_psi(smf_ue, PSI);
    ogs_assert(sess);
    sess->session.name = ogs_strdup("internet");
    sess->session.session_type = OGS_PDU_SESSION_TYPE_IPV4;
    sess->pfcp_node = upf;
    sess->upf_n4_seid = UPF_SEID(n);
    sess->up_cnx_state = OpenAPI_up_cnx_state_ACTIVATED;
    qos_flow = smf_qos_flow_add(sess);
    ogs_assert(qos_flow);
    qos_flow->qos.index = 9;
    qos_flow->qos.arp.priority_level = 8;
    qos_flow->dl_far->apply_action = OGS_PFCP_APPLY_ACTION_FORW;
    qos_flow->dl_pdr->precedence = 65535;
    ogs_assert(ogs_getaddrinfo(&sess->local_ul_addr, AF_INET, "127.0.0.7", OGS_GTPV1_U_UDP_PORT, 0) == OGS_OK);
    return sess;
}

static void remove_pdu_session(smf_sess_t *sess)
{
    smf_ue_remove(smf_ue_find_by_id(sess->smf_ue_id));
}

static uint8_t default_qfi(smf_sess_t *sess)
{
    return smf_default_bearer_in_sess(sess)->qfi;
}

static void add_flow(ogs_list_t *list, uint8_t qfi, uint8_t five_qi, uint64_t gfbr)
{
    smf_mbs_qos_flow_t *flow = ogs_calloc(1, sizeof(*flow));

    ogs_assert(flow);
    flow->qfi = qfi;
    flow->five_qi = five_qi;
    flow->med_comp_num = ogs_msprintf("%d", qfi);
    if (gfbr) {
        flow->gbr = true;
        flow->gfbr = gfbr;
        flow->mfbr = 2 * gfbr;
    }
    ogs_list_add(list, flow);
}

#define GFBR 3000000

/* A multicast MBS session with a GBR QoS flow (QFI 1, 5QI 2) and one more (QFI 2, 5QI 9), established at the MB-UPF */
static smf_mbs_sess_t *mbs_session_in(const char *service_id, ogs_mbs_service_area_t *area, bool location_dependent)
{
    smf_mbs_sess_create_result_e result;
    smf_mbs_sess_t *mbs_sess = NULL;
    ogs_tmgi_t id, *tmgi = NULL;

    memset(&id, 0, sizeof(id));
    id.mbs_service_id = (char *)service_id;
    ogs_plmn_id_build(&id.plmn_id, 1, 1, 2);
    tmgi = smf_tmgi_find_by_tmgi(&id);
    if (!tmgi)
        tmgi = smf_tmgi_add_foreign(&id, NULL);
    ogs_assert(tmgi);
    mbs_sess = smf_mbs_sess_create(tmgi, true, NULL, "MULTICAST", area, NULL, location_dependent, &result);
    ogs_assert(mbs_sess);
    mbs_sess->activity_status = OpenAPI_mbs_session_activity_status_ACTIVE;
    add_flow(&mbs_sess->mbs_qos_flow_list, 1, 2, GFBR);
    add_flow(&mbs_sess->mbs_qos_flow_list, 2, 9, 0);
    mbs_sess->mbs_serv_info_json = ogs_strdup("{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":2,"
            "\"guarBitRate\":\"3 Mbps\",\"maxBitRate\":\"6 Mbps\"}},\"2\":{\"mbsMedCompNum\":2,\"mbsQoSReq\":{\"5qi\":9}}}}");
    ogs_assert(smf_mbs_sess_create_mbs_data_forwarding(mbs_sess));
    mbs_sess->upf->pfcp_node = mb_upf;
    mbs_sess->upf->upf_n4mb_seid = MB_UPF_SEID;
    return mbs_sess;
}

static smf_mbs_sess_t *mbs_session(const char *service_id)
{
    return mbs_session_in(service_id, NULL, false);
}

static void end(void)
{
    smf_mbs_sess_t *mbs_sess = NULL, *next = NULL;

    ogs_list_for_each_safe(&smf_self()->smf_mbs_sess_list, next, mbs_sess) {
        mbs_sess->upf->pfcp_node = NULL;
        smf_mbs_sess_release(mbs_sess);
    }
    forget_messages();
    forget_subscription_request();
    ogs_pfcp_xact_delete_all(upf);
    ogs_pfcp_xact_delete_all(mb_upf);
}

#define TMGI_ENTRY_LEN 8

/* A multicast MBS session information with a TMGI (TS 24.501 V19.8.0 figure 9.11.4.30.3) */
static void put_tmgi_entry(uint8_t *p, uint8_t operation, const char *service_id)
{
    static const uint8_t plmn_id[3] = { 0x00, 0xf1, 0x10 };

    p[0] = 1 | (operation << 2);
    p[1] = 6;
    ogs_ascii_to_hex((char *)service_id, 6, p + 2, 3);
    memcpy(p + 5, plmn_id, sizeof(plmn_id));
}

static void requested_with(smf_sess_t *sess, uint8_t *container, int length)
{
    ogs_nas_5gs_pdu_session_modification_request_t request;

    memset(&request, 0, sizeof(request));
    request.presencemask = OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_MBS_CONTAINER_PRESENT;
    request.requested_mbs_container.length = length;
    request.requested_mbs_container.buffer = container;
    sess->pti = PTI;
    forget_messages();
    CHECK(gsm_handle_pdu_session_modification_request(sess, STREAM, &request) == OGS_OK);
}

/* The UE asks to join or to leave */
static void requested(smf_sess_t *sess, uint8_t operation, const char *service_id)
{
    uint8_t container[TMGI_ENTRY_LEN];

    put_tmgi_entry(container, operation, service_id);
    requested_with(sess, container, sizeof(container));
}

#define JOIN SMF_MBS_NAS_OPERATION_JOIN
#define LEAVE SMF_MBS_NAS_OPERATION_LEAVE

/* === What the UE and the NG-RAN are told ============================== */

#define MAX_FLOWS 16

typedef struct qfi_set_s {
    int num;
    uint8_t qfi[MAX_FLOWS];         /* of the PDU session */
    uint8_t mbs_qfi[MAX_FLOWS];     /* of the MBS session, in the mapping */
    long five_qi[MAX_FLOWS];
    uint64_t gfbr[MAX_FLOWS], mfbr[MAX_FLOWS];
} qfi_set_t;

typedef struct n2_content_s {
    bool decoded;
    qfi_set_t added, mapping, released, released_mbs;
    int mbs_sessions, released_mbs_sessions;
    int assistance_info;    /* the MBS sessions with the MBS Assistance Information */
    int with_nid;           /* MBS sessions, set up or released, with the NID */
} n2_content_t;

static void take_qos(qfi_set_t *set, long qfi, NGAP_QosFlowLevelQosParameters_t *qos)
{
    int i = set->num++;

    set->qfi[i] = qfi;
    if (!qos)
        return;
    if (qos->qosCharacteristics->present == NGAP_QosCharacteristics_PR_nonDynamic5QI)
        set->five_qi[i] = qos->qosCharacteristics->choice.nonDynamic5QI->fiveQI;
    if (qos->gBR_QosInformation) {
        asn_INTEGER2umax(&qos->gBR_QosInformation->guaranteedFlowBitRateDL, &set->gfbr[i]);
        asn_INTEGER2umax(&qos->gBR_QosInformation->maximumFlowBitRateDL, &set->mfbr[i]);
    }
}

static void take_released(qfi_set_t *set, NGAP_QosFlowListWithCause_t *list)
{
    int i;

    for (i = 0; list && i < list->list.count; i++)
        set->qfi[set->num++] = list->list.array[i]->qosFlowIdentifier;
}

#define NID "0123456789A"

static bool has_nid(const NGAP_MBS_SessionID_t *id)
{
    static const uint8_t nid[] = { 0x01, 0x23, 0x45, 0x67, 0x89, 0xa0 };

    return id->nID && id->nID->size == sizeof(nid) && id->nID->bits_unused == 4 && !memcmp(id->nID->buf, nid, sizeof(nid));
}

static n2_content_t read_n2_modify(ogs_pkbuf_t *pkbuf)
{
    NGAP_PDUSessionResourceModifyRequestTransfer_t message;
    n2_content_t content;
    int i, j, k;

    memset(&content, 0, sizeof(content));
    if (!pkbuf || ogs_asn_decode(&asn_DEF_NGAP_PDUSessionResourceModifyRequestTransfer, &message, sizeof(message), pkbuf) != OGS_OK)
        return content;
    content.decoded = true;
    for (i = 0; i < OGS_ASN_LIST_COUNT(message.protocolIEs); i++) {
        NGAP_PDUSessionResourceModifyRequestTransferIEs_t *ie = OGS_ASN_LIST_GET(message.protocolIEs, i);

        if (ie->id == NGAP_ProtocolIE_ID_id_QosFlowAddOrModifyRequestList) {
            NGAP_QosFlowAddOrModifyRequestList_t *list = ie->value.choice.QosFlowAddOrModifyRequestList;

            for (j = 0; j < list->list.count; j++)
                take_qos(&content.added, list->list.array[j]->qosFlowIdentifier, list->list.array[j]->qosFlowLevelQosParameters);
        } else if (ie->id == NGAP_ProtocolIE_ID_id_QosFlowToReleaseList) {
            take_released(&content.released, ie->value.choice.QosFlowListWithCause);
        } else if (ie->id == NGAP_ProtocolIE_ID_id_MBSSessionToReleaseList) {
            NGAP_MBSSessionToReleaseList_t *list = ie->value.choice.MBSSessionToReleaseList;

            content.released_mbs_sessions = list->list.count;
            for (j = 0; j < list->list.count; j++)
                content.with_nid += has_nid(list->list.array[j]->mBS_SessionID);
        } else if (ie->id == NGAP_ProtocolIE_ID_id_MBSSessionSetuporModifyRequestList) {
            NGAP_MBSSessionSetuporModifyRequestList_t *list = ie->value.choice.MBSSessionSetuporModifyRequestList;

            content.mbs_sessions = list->list.count;
            for (j = 0; j < list->list.count; j++) {
                NGAP_MBSSessionSetuporModifyRequestItem_t *item = list->list.array[j];
                NGAP_ProtocolExtensionContainer_14713P218_t *extensions =
                    (NGAP_ProtocolExtensionContainer_14713P218_t *)item->iE_Extensions;

                content.with_nid += has_nid(item->mBS_SessionID);
                if (extensions && extensions->list.count == 1 &&
                        extensions->list.array[0]->id == NGAP_ProtocolIE_ID_id_MBS_AssistanceInformation &&
                        *extensions->list.array[0]->extensionValue.choice.MBS_AssistanceInformation ==
                            NGAP_MBS_AssistanceInformation_true)
                    content.assistance_info++;
                for (k = 0; item->associatedMBSQosFlowSetuporModifyRequestList &&
                        k < item->associatedMBSQosFlowSetuporModifyRequestList->list.count; k++) {
                    NGAP_AssociatedMBSQosFlowSetuporModifyRequestItem_t *flow =
                        item->associatedMBSQosFlowSetuporModifyRequestList->list.array[k];

                    content.mapping.mbs_qfi[content.mapping.num] = flow->mBS_QosFlowIdentifier;
                    take_qos(&content.mapping, flow->associatedUnicastQosFlowIdentifier, NULL);
                }
                take_released(&content.released_mbs, item->mBS_QosFlowToReleaseList);
            }
        }
    }
    ogs_asn_free(&asn_DEF_NGAP_PDUSessionResourceModifyRequestTransfer, &message);
    return content;
}

static n2_content_t read_n2_setup(ogs_pkbuf_t *pkbuf)
{
    NGAP_PDUSessionResourceSetupRequestTransfer_t message;
    n2_content_t content;
    int i, j, k;

    memset(&content, 0, sizeof(content));
    if (!pkbuf || ogs_asn_decode(&asn_DEF_NGAP_PDUSessionResourceSetupRequestTransfer, &message, sizeof(message), pkbuf) != OGS_OK)
        return content;
    content.decoded = true;
    for (i = 0; i < OGS_ASN_LIST_COUNT(message.protocolIEs); i++) {
        NGAP_PDUSessionResourceSetupRequestTransferIEs_t *ie = OGS_ASN_LIST_GET(message.protocolIEs, i);

        if (ie->id == NGAP_ProtocolIE_ID_id_QosFlowSetupRequestList) {
            NGAP_QosFlowSetupRequestList_t *list = ie->value.choice.QosFlowSetupRequestList;

            for (j = 0; j < list->list.count; j++)
                take_qos(&content.added, list->list.array[j]->qosFlowIdentifier, list->list.array[j]->qosFlowLevelQosParameters);
        } else if (ie->id == NGAP_ProtocolIE_ID_id_MBSSessionSetupRequestList) {
            NGAP_MBSSessionSetupRequestList_t *list = ie->value.choice.MBSSessionSetupRequestList;

            content.mbs_sessions = list->list.count;
            for (j = 0; j < list->list.count; j++) {
                NGAP_AssociatedMBSQosFlowSetupRequestList_t *flows = list->list.array[j]->associatedMBSQosFlowSetupRequestList;
                NGAP_ProtocolExtensionContainer_14713P217_t *extensions =
                    (NGAP_ProtocolExtensionContainer_14713P217_t *)list->list.array[j]->iE_Extensions;

                content.with_nid += has_nid(list->list.array[j]->mBS_SessionID);
                if (extensions && extensions->list.count == 1 &&
                        extensions->list.array[0]->id == NGAP_ProtocolIE_ID_id_MBS_AssistanceInformation)
                    content.assistance_info++;
                for (k = 0; flows && k < flows->list.count; k++) {
                    content.mapping.mbs_qfi[content.mapping.num] = flows->list.array[k]->mBS_QosFlowIdentifier;
                    take_qos(&content.mapping, flows->list.array[k]->associatedUnicastQosFlowIdentifier, NULL);
                }
            }
        }
    }
    ogs_asn_free(&asn_DEF_NGAP_PDUSessionResourceSetupRequestTransfer, &message);
    return content;
}

typedef struct n1_content_s {
    bool decoded;
    uint8_t pti;
    int num;                /* of QoS flow descriptions */
    ogs_nas_qos_flow_description_t description[OGS_NAS_MAX_NUM_OF_QOS_FLOW_DESCRIPTION];
    int container_length;
    uint8_t container[256];
    bool qos_rules;
} n1_content_t;

/* TS 24.501 figures 9.11.4.12.2 and 9.11.4.12.4 */
static int num_of_descriptions(const ogs_nas_qos_flow_descriptions_t *descriptions)
{
    const uint8_t *octet = descriptions->buffer;
    int at = 0, num = 0;

    while (at + 3 <= descriptions->length) {
        int parameters = octet[at + 2] & 0x3f;

        for (at += 3; parameters && at + 2 <= descriptions->length; parameters--)
            at += 2 + octet[at + 1];
        num++;
    }
    CHECK(at == descriptions->length);
    return num;
}

static void take_n1(n1_content_t *content, ogs_nas_5gs_message_t *nas,
        ogs_nas_received_mbs_container_t *container, ogs_nas_qos_flow_descriptions_t *descriptions)
{
    content->decoded = true;
    content->pti = nas->gsm.h.procedure_transaction_identity;
    content->container_length = container->length;
    if (container->length && container->length <= sizeof(content->container))
        memcpy(content->container, container->buffer, container->length);
    if (descriptions->length)
        content->num = num_of_descriptions(descriptions);
    /* what the parser holds */
    if (content->num && content->num <= OGS_NAS_MAX_NUM_OF_QOS_FLOW_DESCRIPTION)
        CHECK(ogs_nas_parse_qos_flow_descriptions(content->description, descriptions) == content->num);
}

/* A PDU SESSION MODIFICATION COMMAND, or a PDU SESSION ESTABLISHMENT ACCEPT */
static n1_content_t read_n1(ogs_pkbuf_t *pkbuf)
{
    ogs_nas_5gs_message_t nas;
    n1_content_t content;
    ogs_pkbuf_t *copy = NULL;

    memset(&content, 0, sizeof(content));
    if (!pkbuf)
        return content;
    copy = ogs_pkbuf_copy(pkbuf);
    memset(&nas, 0, sizeof(nas));
    if (ogs_nas_5gsm_decode(&nas, copy) != OGS_OK) {
        ogs_pkbuf_free(copy);
        return content;
    }
    if (nas.gsm.h.message_type == OGS_NAS_5GS_PDU_SESSION_MODIFICATION_COMMAND) {
        ogs_nas_5gs_pdu_session_modification_command_t *command = &nas.gsm.pdu_session_modification_command;

        take_n1(&content, &nas, &command->received_mbs_container, &command->authorized_qos_flow_descriptions);
        content.qos_rules = command->authorized_qos_rules.length > 0;
    } else if (nas.gsm.h.message_type == OGS_NAS_5GS_PDU_SESSION_ESTABLISHMENT_ACCEPT) {
        ogs_nas_5gs_pdu_session_establishment_accept_t *accept = &nas.gsm.pdu_session_establishment_accept;

        take_n1(&content, &nas, &accept->received_mbs_container, &accept->authorized_qos_flow_descriptions);
        content.qos_rules = accept->authorized_qos_rules.length > 0;
    }
    ogs_pkbuf_free(copy);
    return content;
}

static uint64_t bitrate_of(const ogs_nas_qos_flow_description_t *description, uint8_t identifier)
{
    int i;

    for (i = 0; i < description->num_of_parameter; i++)
        if (description->param[i].identifier == identifier)
            return ogs_nas_bitrate_to_uint64((ogs_nas_bitrate_t *)&description->param[i].br);
    return UINT64_MAX;
}

/* === The answers of the NG-RAN ======================================== */

/* MBS Support Indicator (TS 38.413 V19.4.0 clause 9.3.1.210): a node without MBS sends none */
typedef enum ran_e { WITHOUT_MBS, WITH_MBS, WITH_MBS_IN_RRC_INACTIVE } ran_e;

#define EXTENSION(__CONTAINER, __IE, __RAN) ({ \
    __CONTAINER *__container = NULL; \
    \
    if ((__RAN) != WITHOUT_MBS) { \
        __IE##_t *__ie = CALLOC(1, sizeof(*__ie)); \
        \
        ogs_assert(__ie); \
        __ie->id = NGAP_ProtocolIE_ID_id_MBS_SupportIndicator; \
        __ie->criticality = NGAP_Criticality_ignore; \
        __ie->extensionValue.present = __IE##__extensionValue_PR_MBS_SupportIndicator; \
        __ie->extensionValue.choice.MBS_SupportIndicator = CALLOC(1, sizeof(NGAP_MBS_SupportIndicator_t)); \
        ogs_assert(__ie->extensionValue.choice.MBS_SupportIndicator); \
        *__ie->extensionValue.choice.MBS_SupportIndicator = (__RAN) == WITH_MBS ? \
            NGAP_MBS_SupportIndicator_multicast_supported : \
            NGAP_MBS_SupportIndicator_multicast_supported_with_reception_in_RRC_inactive; \
        __container = CALLOC(1, sizeof(*__container)); \
        ogs_assert(__container); \
        ASN_SEQUENCE_ADD(&__container->list, __ie); \
    } \
    (struct NGAP_ProtocolExtensionContainer *)__container; \
})

static NGAP_UPTransportLayerInformation_t *gnb_tunnel(const char *addr, uint32_t teid)
{
    NGAP_UPTransportLayerInformation_t *info = CALLOC(1, sizeof(*info));
    ogs_ip_t ip;

    ogs_assert(info);
    memset(&ip, 0, sizeof(ip));
    ip.ipv4 = 1;
    ip.addr = inet_addr(addr);
    info->present = NGAP_UPTransportLayerInformation_PR_gTPTunnel;
    info->choice.gTPTunnel = CALLOC(1, sizeof(*info->choice.gTPTunnel));
    ogs_assert(info->choice.gTPTunnel);
    ogs_asn_ip_to_BIT_STRING(&ip, &info->choice.gTPTunnel->transportLayerAddress);
    ogs_asn_uint32_to_OCTET_STRING(teid, &info->choice.gTPTunnel->gTP_TEID);
    return info;
}

/* \p qfi are the associated QoS flows that the node sets up; the default one goes with them */
static void ran_sets_up(smf_sess_t *sess, ran_e ran, const char *addr, const uint8_t *qfi, int num)
{
    NGAP_PDUSessionResourceSetupResponseTransfer_t message;
    NGAP_QosFlowPerTNLInformation_t *tnl = CALLOC(1, sizeof(*tnl));
    int i;

    ogs_assert(tnl);
    memset(&message, 0, sizeof(message));
    message.dLQosFlowPerTNLInformation = tnl;
    tnl->uPTransportLayerInformation = gnb_tunnel(addr, 0x77);
    tnl->associatedQosFlowList = CALLOC(1, sizeof(*tnl->associatedQosFlowList));
    ogs_assert(tnl->associatedQosFlowList);
    for (i = -1; i < num; i++) {
        NGAP_AssociatedQosFlowItem_t *item = CALLOC(1, sizeof(*item));

        ogs_assert(item);
        item->qosFlowIdentifier = i < 0 ? default_qfi(sess) : qfi[i];
        ASN_SEQUENCE_ADD(&tnl->associatedQosFlowList->list, item);
    }
    message.iE_Extensions = EXTENSION(NGAP_ProtocolExtensionContainer_14713P315_t,
            NGAP_PDUSessionResourceSetupResponseTransfer_ExtIEs, ran);
    CHECK(ngap_handle_pdu_session_resource_setup_response_transfer(sess, STREAM,
                ogs_asn_encode(&asn_DEF_NGAP_PDUSessionResourceSetupResponseTransfer, &message)) == OGS_OK);
}

static void ran_modifies(smf_sess_t *sess, ran_e ran, const uint8_t *qfi, int num, const uint8_t *refused, int num_of_refused)
{
    NGAP_PDUSessionResourceModifyResponseTransfer_t message;
    int i;

    memset(&message, 0, sizeof(message));
    for (i = 0; i < num; i++) {
        NGAP_QosFlowAddOrModifyResponseItem_t *item = CALLOC(1, sizeof(*item));

        ogs_assert(item);
        if (!message.qosFlowAddOrModifyResponseList)
            message.qosFlowAddOrModifyResponseList = CALLOC(1, sizeof(*message.qosFlowAddOrModifyResponseList));
        item->qosFlowIdentifier = qfi[i];
        ASN_SEQUENCE_ADD(&message.qosFlowAddOrModifyResponseList->list, item);
    }
    for (i = 0; i < num_of_refused; i++) {
        NGAP_QosFlowWithCauseItem_t *item = CALLOC(1, sizeof(*item));

        ogs_assert(item);
        if (!message.qosFlowFailedToAddOrModifyList)
            message.qosFlowFailedToAddOrModifyList = CALLOC(1, sizeof(*message.qosFlowFailedToAddOrModifyList));
        item->qosFlowIdentifier = refused[i];
        item->cause = CALLOC(1, sizeof(*item->cause));
        item->cause->present = NGAP_Cause_PR_radioNetwork;
        item->cause->choice.radioNetwork = NGAP_CauseRadioNetwork_radio_resources_not_available;
        ASN_SEQUENCE_ADD(&message.qosFlowFailedToAddOrModifyList->list, item);
    }
    message.iE_Extensions = EXTENSION(NGAP_ProtocolExtensionContainer_14713P291_t,
            NGAP_PDUSessionResourceModifyResponseTransfer_ExtIEs, ran);
    CHECK(ngap_handle_pdu_session_resource_modify_response_transfer(sess, STREAM,
                ogs_asn_encode(&asn_DEF_NGAP_PDUSessionResourceModifyResponseTransfer, &message)) == OGS_OK);
}

static void ran_refuses_setup(smf_sess_t *sess)
{
    NGAP_PDUSessionResourceSetupUnsuccessfulTransfer_t message;

    memset(&message, 0, sizeof(message));
    message.cause = CALLOC(1, sizeof(*message.cause));
    message.cause->present = NGAP_Cause_PR_radioNetwork;
    message.cause->choice.radioNetwork = NGAP_CauseRadioNetwork_radio_resources_not_available;
    CHECK(ngap_handle_pdu_session_resource_setup_unsuccessful_transfer(sess, STREAM,
                ogs_asn_encode(&asn_DEF_NGAP_PDUSessionResourceSetupUnsuccessfulTransfer, &message)) == OGS_OK);
}

static void ran_refuses_modification_for(smf_sess_t *sess, long cause)
{
    NGAP_PDUSessionResourceModifyUnsuccessfulTransfer_t message;

    memset(&message, 0, sizeof(message));
    message.cause = CALLOC(1, sizeof(*message.cause));
    message.cause->present = NGAP_Cause_PR_radioNetwork;
    message.cause->choice.radioNetwork = cause;
    CHECK(ngap_handle_pdu_session_resource_modify_unsuccessful_transfer(sess, STREAM,
                ogs_asn_encode(&asn_DEF_NGAP_PDUSessionResourceModifyUnsuccessfulTransfer, &message)) == OGS_OK);
}

static void ran_refuses_modification(smf_sess_t *sess)
{
    ran_refuses_modification_for(sess, NGAP_CauseRadioNetwork_radio_resources_not_available);
}

/* An Xn handover to a node at \p addr */
static void path_switched(smf_sess_t *sess, ran_e ran, const char *addr, const uint8_t *qfi, int num)
{
    NGAP_PathSwitchRequestTransfer_t message;
    int i;

    memset(&message, 0, sizeof(message));
    message.dL_NGU_UP_TNLInformation = gnb_tunnel(addr, 0x78);
    message.qosFlowAcceptedList = CALLOC(1, sizeof(*message.qosFlowAcceptedList));
    for (i = -1; i < num; i++) {
        NGAP_QosFlowAcceptedItem_t *item = CALLOC(1, sizeof(*item));

        item->qosFlowIdentifier = i < 0 ? default_qfi(sess) : qfi[i];
        ASN_SEQUENCE_ADD(&message.qosFlowAcceptedList->list, item);
    }
    message.iE_Extensions = EXTENSION(NGAP_ProtocolExtensionContainer_14713P267_t,
            NGAP_PathSwitchRequestTransfer_ExtIEs, ran);
    CHECK(ngap_handle_path_switch_request_transfer(sess, STREAM,
                ogs_asn_encode(&asn_DEF_NGAP_PathSwitchRequestTransfer, &message)) == OGS_OK);
}

/* The target of an N2 handover */
/* The address of the data forwarding tunnel that the target gives, NULL for none */
static const char *forwarding_to;

static void handover_prepared(smf_sess_t *sess, ran_e ran, const char *addr, const uint8_t *qfi, int num)
{
    NGAP_HandoverRequestAcknowledgeTransfer_t message;
    int i;

    memset(&message, 0, sizeof(message));
    message.dL_NGU_UP_TNLInformation = gnb_tunnel(addr, 0x79);
    if (forwarding_to)
        message.dLForwardingUP_TNLInformation = gnb_tunnel(forwarding_to, 0x7a);
    message.qosFlowSetupResponseList = CALLOC(1, sizeof(*message.qosFlowSetupResponseList));
    for (i = -1; i < num; i++) {
        NGAP_QosFlowItemWithDataForwarding_t *item = CALLOC(1, sizeof(*item));

        item->qosFlowIdentifier = i < 0 ? default_qfi(sess) : qfi[i];
        ASN_SEQUENCE_ADD(&message.qosFlowSetupResponseList->list, item);
    }
    message.iE_Extensions = EXTENSION(NGAP_ProtocolExtensionContainer_14713P144_t,
            NGAP_HandoverRequestAcknowledgeTransfer_ExtIEs, ran);
    CHECK(ngap_handle_handover_request_ack(sess, STREAM,
                ogs_asn_encode(&asn_DEF_NGAP_HandoverRequestAcknowledgeTransfer, &message)) == OGS_OK);
}

/* === The AMF ========================================================== */

static void amf_updates(smf_sess_t *sess, OpenAPI_up_cnx_state_e up_cnx_state, OpenAPI_ho_state_e ho_state)
{
    OpenAPI_sm_context_update_data_t data;
    ogs_sbi_message_t message;

    memset(&data, 0, sizeof(data));
    memset(&message, 0, sizeof(message));
    data.up_cnx_state = up_cnx_state;
    data.ho_state = ho_state;
    message.SmContextUpdateData = &data;
    CHECK(smf_nsmf_handle_update_sm_context(sess, STREAM, &message));
}

/* === The answers of the UPF =========================================== */

typedef enum tunnel_e { SAME_TUNNEL, NEW_TUNNEL, NO_MORE_TUNNEL } tunnel_e;

#define N19MB_TEID 0x5511

/* The UPF answers the last modification of the PDU session; \p tunnel is what it says of the N19mb DL tunnel of \p mbs_sess */
static void upf_answers(smf_sess_t *sess, uint8_t cause, tunnel_e tunnel, uint32_t teid)
{
    n4_message_t *sent = last_n4(upf, sess->upf_n4_seid);
    ogs_pfcp_session_modification_response_t rsp;
    ogs_pfcp_mbs_n4_information_t info;

    CHECK(sent != NULL);
    if (!sent)
        return;
    memset(&rsp, 0, sizeof(rsp));
    memset(&info, 0, sizeof(info));
    rsp.cause.presence = 1;
    rsp.cause.u8 = cause;
    if (tunnel != SAME_TUNNEL) {
        /* the MBS session that the SMF named: that of the PDR, or of the one it had */
        smf_mbs_sess_t *mbs_sess = ogs_list_first(&smf_self()->smf_mbs_sess_list);
        ogs_pfcp_mbs_session_identifier_t id;

        ogs_assert(mbs_sess && smf_n4mb_mbs_session_identifier(mbs_sess, &id));
        ogs_pfcp_mbs_ref_set(&info.ref, &id, false, 0);
        if (tunnel == NEW_TUNNEL) {
            info.n19mb_dl_tunnel.ipv4 = 1;
            info.n19mb_dl_tunnel.addr = inet_addr("127.0.0.7");
            info.n19mb_dl_tunnel.teid = teid;
            info.n19mb_dl_tunnel_len = 9;
            info.flags.new_n19mb_dl_tunnel = 1;
        } else {
            info.flags.n19mb_dl_tunnel_removal = 1;
        }
        ogs_pfcp_build_mbs_n4_information(&rsp.mbs_session_n4_information[0], &info);
    }
    smf_5gc_n4_handle_session_modification_response(sess, sent->xact, &rsp);
}

/* === Checks of N4 and N4mb ============================================ */

typedef struct n4_content_s {
    bool sent;
    int num_of_create, num_of_remove, num_of_update;
    int num_of_mbr_removed, num_of_gbr_removed;     /* the Update QERs with a null length */
    uint8_t mbs_qfi[MAX_FLOWS], qfi[MAX_FLOWS];     /* of the PDRs and of their QERs, in the order of the message */
    uint64_t mbr[MAX_FLOWS], gbr[MAX_FLOWS];
    bool choose, urr, same_far;
    uint32_t teid;                          /* of the N19mb DL tunnel that the SMF names */
    int num_of_control;
    bool multicast;
    uint8_t updated_qfi;
} n4_content_t;

/* The last modification of the rules of the PDU session for its MBS sessions */
static n4_content_t rules_sent(smf_sess_t *sess)
{
    n4_message_t *sent = last_n4(upf, sess->upf_n4_seid);
    ogs_pfcp_session_modification_request_t *req = NULL;
    n4_content_t content;
    int i, j;

    memset(&content, 0, sizeof(content));
    if (!sent || !(sent->xact->modify_flags & OGS_PFCP_MODIFY_MBS_INDIVIDUAL))
        return content;
    req = &sent->message->pfcp_session_modification_request;
    content.sent = true;
    content.same_far = content.urr = true;
    for (i = 0; i < MAX_FLOWS && req->create_pdr[i].presence; i++) {
        ogs_pfcp_tlv_create_pdr_t *pdr = &req->create_pdr[i];
        ogs_pfcp_f_teid_t f_teid;

        content.num_of_create++;
        CHECK(pdr->pdi.source_interface.presence && pdr->pdi.source_interface.u8 == OGS_PFCP_INTERFACE_CORE);
        CHECK(pdr->pdi.mbs_session_identifier.presence && !pdr->pdi.ue_ip_address.presence);
        content.mbs_qfi[i] = pdr->pdi.qfi.u8;
        content.same_far &= pdr->far_id.u32 == smf_default_bearer_in_sess(sess)->dl_far->id;
        content.urr &= pdr->urr_id[0].presence && req->create_urr[i].presence &&
            req->create_urr[i].urr_id.u32 == pdr->urr_id[0].u32;
        for (j = 0; j < MAX_FLOWS; j++)
            if (req->create_qer[j].presence && req->create_qer[j].qer_id.u32 == pdr->qer_id[0].u32) {
                ogs_pfcp_bitrate_t bitrate;

                content.qfi[i] = req->create_qer[j].qos_flow_identifier.u8;
                if (req->create_qer[j].maximum_bitrate.presence) {
                    ogs_pfcp_parse_bitrate(&bitrate, &req->create_qer[j].maximum_bitrate);
                    content.mbr[i] = bitrate.downlink;
                }
                if (req->create_qer[j].guaranteed_bitrate.presence) {
                    ogs_pfcp_parse_bitrate(&bitrate, &req->create_qer[j].guaranteed_bitrate);
                    content.gbr[i] = bitrate.downlink;
                }
            }
        if (pdr->pdi.local_f_teid.presence) {
            memset(&f_teid, 0, sizeof(f_teid));
            memcpy(&f_teid, pdr->pdi.local_f_teid.data, ogs_min(sizeof(f_teid), pdr->pdi.local_f_teid.len));
            content.choose = f_teid.ch;
            if (!f_teid.ch)
                content.teid = be32toh(f_teid.teid);
        }
    }
    for (i = 0; i < MAX_FLOWS && req->remove_pdr[i].presence; i++) {
        content.num_of_remove++;
        CHECK(req->remove_qer[i].presence && req->remove_urr[i].presence);
        CHECK(req->remove_far[i].presence == 0);
    }
    for (i = 0; i < MAX_FLOWS && req->update_qer[i].presence; i++) {
        ogs_pfcp_bitrate_t bitrate;

        content.num_of_update++;
        content.num_of_mbr_removed += req->update_qer[i].maximum_bitrate.presence && !req->update_qer[i].maximum_bitrate.len;
        if (req->update_qer[i].guaranteed_bitrate.presence && !req->update_qer[i].guaranteed_bitrate.len) {
            content.num_of_gbr_removed++;
            continue;
        }
        ogs_pfcp_parse_bitrate(&bitrate, &req->update_qer[i].guaranteed_bitrate);
        content.gbr[i] = bitrate.downlink;
    }
    for (i = 0; i < OGS_PFCP_MAX_MBS_SESSION_N4 && req->mbs_session_n4_control_information[i].presence; i++) {
        content.num_of_control++;
        content.multicast |= req->mbs_session_n4_control_information[i].multicast_transport_information.presence;
    }
    return content;
}

/* The N19mb DL tunnels that the MB-UPF was told to send to, and to stop sending to, since the last forget_messages() */
static void n4mb_tunnels(int *added, int *removed, uint32_t *teid)
{
    int i, j, k;

    *added = *removed = 0;
    *teid = 0;
    for (i = 0; i < num_of_n4; i++) {
        ogs_pfcp_session_modification_request_t *req = &n4[i].message->pfcp_session_modification_request;

        if (n4[i].node != mb_upf || n4[i].seid != MB_UPF_SEID)
            continue;
        /* a FAR for each MBS QoS flow: they are counted in the first one */
        for (j = 0; j < 1 && req->update_far[j].presence; j++)
            for (k = 0; k < 8; k++) {
                ogs_pfcp_tlv_add_mbs_unicast_parameters_t *add = &req->update_far[j].add_mbs_unicast_parameters[k];

                if (add->presence) {
                    (*added)++;
                    *teid = be32toh(((ogs_pfcp_outer_header_creation_t *)add->outer_header_creation.data)->teid);
                }
                if (req->update_far[j].remove_mbs_unicast_parameters[k].presence)
                    (*removed)++;
            }
    }
}

/* === Steps that several tests share =================================== */

static uint8_t associated_qfi(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess, uint8_t mbs_qfi)
{
    smf_mbs_assoc_t *assoc = smf_mbs_assoc_find(sess, mbs_sess);
    smf_mbs_assoc_flow_t *flow = NULL;

    if (assoc)
        ogs_list_for_each(&assoc->flow_list, flow)
            if (flow->mbs.qfi == mbs_qfi && !flow->removing)
                return flow->qfi;
    return 0;
}

/* The PDU session joins, the NG-RAN node has no MBS and sets up both QoS flows, and the UPF takes the rules. \p qfi gets the
 * associated QoS flows. */
static void joined_without_mbs_in_ran(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess, uint8_t qfi[2], tunnel_e tunnel)
{
    requested(sess, JOIN, mbs_sess->tmgi->mbs_service_id);
    qfi[0] = associated_qfi(sess, mbs_sess, 1);
    qfi[1] = associated_qfi(sess, mbs_sess, 2);
    ran_modifies(sess, WITHOUT_MBS, qfi, 2, NULL, 0);
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, tunnel, N19MB_TEID);
}

static bool has_rules(smf_sess_t *sess)
{
    ogs_pfcp_pdr_t *pdr = NULL;

    ogs_list_for_each(&sess->pfcp.pdr_list, pdr)
        if (pdr->mbs.presence)
            return true;
    return false;
}

/* === EPS ============================================================== */

bool __wrap_ogs_diam_is_relay_or_app_advertised(uint32_t app_id);
bool __wrap_ogs_diam_is_relay_or_app_advertised(uint32_t app_id)
{
    return true;
}

#define SGW_TEID 0x3001
#define EBI 5

static ogs_gtp2_f_teid_t f_teid_of_sgw(uint8_t interface_type)
{
    ogs_gtp2_f_teid_t f_teid;

    memset(&f_teid, 0, sizeof(f_teid));
    f_teid.ipv4 = 1;
    f_teid.interface_type = interface_type;
    f_teid.teid = htobe32(SGW_TEID);
    f_teid.addr = inet_addr("127.0.0.3");
    return f_teid;
}

/* The Modify Bearer Request of the SGW with the default bearer (step 14a of TS 23.502 V19.10.0 clause 4.11.1.2.1) */
static void sgw_modifies_bearer(smf_sess_t *sess)
{
    ogs_gtp2_f_teid_t f_teid = f_teid_of_sgw(OGS_GTP2_F_TEID_S5_S8_SGW_GTP_U);
    ogs_gtp2_modify_bearer_request_t req;
    ogs_gtp2_sender_f_teid_t sender;
    ogs_gtp_xact_t xact;
    ogs_pkbuf_t *gtpbuf = ogs_pkbuf_alloc(NULL, 8);

    memset(&req, 0, sizeof(req));
    memset(&sender, 0, sizeof(sender));
    memset(&xact, 0, sizeof(xact));
    ogs_pkbuf_put_data(gtpbuf, "request", 8);
    smf_default_bearer_in_sess(sess)->ebi = EBI;
    req.bearer_contexts_to_be_modified[0].presence = 1;
    req.bearer_contexts_to_be_modified[0].eps_bearer_id.presence = 1;
    req.bearer_contexts_to_be_modified[0].eps_bearer_id.u8 = EBI;
    req.bearer_contexts_to_be_modified[0].s4_u_sgsn_f_teid.presence = 1;
    req.bearer_contexts_to_be_modified[0].s4_u_sgsn_f_teid.data = &f_teid;
    req.bearer_contexts_to_be_modified[0].s4_u_sgsn_f_teid.len = OGS_GTP2_F_TEID_IPV4_LEN;
    smf_s5c_handle_modify_bearer_request(sess, &xact, gtpbuf, &req, &sender);
    ogs_pkbuf_free(gtpbuf);
}

/* The Create Session Request of the attach of \p smf_ue, that names the PDU session \p psi in the PCO or in the ePCO */
static uint8_t ue_attaches(smf_ue_t *smf_ue, uint8_t psi, bool in_epco)
{
    /* TS 24.008 V19.5.0 clause 10.5.6.3: 001AH (PDU session ID) */
    uint8_t options[] = { 0x80, 0x00, 0x0a, 0x00, 0x00, 0x1a, 0x01, psi };
    uint8_t plmn[OGS_PLMN_ID_LEN] = { 0x00, 0xf1, 0x10 }, uli_buffer[64], qos_buffer[GTP2_BEARER_QOS_LEN], cause;
    ogs_gtp2_f_teid_t control = f_teid_of_sgw(OGS_GTP2_F_TEID_S5_S8_SGW_GTP_C);
    ogs_gtp2_f_teid_t user = f_teid_of_sgw(OGS_GTP2_F_TEID_S5_S8_SGW_GTP_U);
    ogs_gtp2_create_session_request_t req;
    ogs_gtp2_bearer_qos_t qos;
    ogs_gtp2_uli_t uli;
    ogs_gtp_xact_t xact;
    ogs_paa_t paa;
    smf_sess_t *sess = smf_sess_add_by_apn(smf_ue, (char *)"internet", OGS_GTP2_RAT_TYPE_EUTRAN);

    ogs_assert(sess);
    memset(&req, 0, sizeof(req));
    memset(&qos, 0, sizeof(qos));
    memset(&uli, 0, sizeof(uli));
    memset(&xact, 0, sizeof(xact));
    memset(&paa, 0, sizeof(paa));
    upf->sm.state = (ogs_fsm_handler_t)smf_pfcp_state_associated;
    sess->sgw_s5c_teid = SGW_TEID;
    qos.qci = 9;
    uli.flags.tai = uli.flags.e_cgi = 1;
    paa.session_type = OGS_PDU_SESSION_TYPE_IPV4;

    req.imsi.presence = 1;
    req.sender_f_teid_for_control_plane.presence = 1;
    req.sender_f_teid_for_control_plane.data = &control;
    req.sender_f_teid_for_control_plane.len = OGS_GTP2_F_TEID_IPV4_LEN;
    req.pdn_address_allocation.presence = 1;
    req.pdn_address_allocation.data = &paa;
    req.pdn_address_allocation.len = OGS_PAA_IPV4_LEN;
    req.serving_network.presence = 1;
    req.serving_network.data = plmn;
    req.serving_network.len = sizeof(plmn);
    req.user_location_information.presence = 1;
    ogs_gtp2_build_uli(&req.user_location_information, &uli, uli_buffer, sizeof(uli_buffer));
    req.bearer_contexts_to_be_created[0].presence = 1;
    req.bearer_contexts_to_be_created[0].eps_bearer_id.presence = 1;
    req.bearer_contexts_to_be_created[0].eps_bearer_id.u8 = EBI;
    req.bearer_contexts_to_be_created[0].bearer_level_qos.presence = 1;
    ogs_gtp2_build_bearer_qos(&req.bearer_contexts_to_be_created[0].bearer_level_qos, &qos, qos_buffer, sizeof(qos_buffer));
    req.bearer_contexts_to_be_created[0].s5_s8_u_sgw_f_teid.presence = 1;
    req.bearer_contexts_to_be_created[0].s5_s8_u_sgw_f_teid.data = &user;
    req.bearer_contexts_to_be_created[0].s5_s8_u_sgw_f_teid.len = OGS_GTP2_F_TEID_IPV4_LEN;
    if (in_epco) {
        req.extended_protocol_configuration_options.presence = 1;
        req.extended_protocol_configuration_options.data = options;
        req.extended_protocol_configuration_options.len = sizeof(options);
    } else {
        req.protocol_configuration_options.presence = 1;
        req.protocol_configuration_options.data = options;
        req.protocol_configuration_options.len = sizeof(options);
    }

    cause = smf_s5c_handle_create_session_request(sess, &xact, &req);
    smf_sess_remove(sess);
    return cause;
}

/* === Join and leave =================================================== */

/* TS 24.501 V19.8.0 clause 6.3.2.2: “shall use separate QoS flows dedicated for multicast”
 *
 * TS 23.247 V19.3.0 clause 7.2.1.3: “If the MBS is not supported by NG-RAN, the accepted unicast QoS flow is included in the N2 SM information. If the MBS is supported by NG-RAN, the N2 SM information further includes the indication of supporting MBS.”
 *
 * The UE is given the QoS flows of the MBS session, the NG-RAN them and their mapping, and nobody the default one again. */
static void test_join_gives_the_ue_and_the_ran_qos_flows(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    n1_content_t n1;
    n2_content_t n2;

    requested(sess, JOIN, SERVICE_ID);
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_OK);

    n1 = read_n1(answer.n1);
    CHECK(n1.decoded && n1.pti == PTI && n1.container_length == 9 && !n1.qos_rules);
    CHECK(n1.num == 2);
    CHECK(n1.description[0].code == OGS_NAS_CREATE_NEW_QOS_FLOW_DESCRIPTION && n1.description[0].E_bit == 1);
    CHECK(n1.description[0].param[0].identifier == OGS_NAX_QOS_FLOW_PARAMETER_ID_5QI && n1.description[0].param[0].qos_index == 2);
    /* TS 24.501 V19.8.0 clause 6.3.2.4: a GBR QoS flow has the four bit rates */
    CHECK(n1.description[0].num_of_parameter == 5);
    CHECK(bitrate_of(&n1.description[0], OGS_NAX_QOS_FLOW_PARAMETER_ID_GFBR_UPLINK) == 0);
    CHECK(bitrate_of(&n1.description[0], OGS_NAX_QOS_FLOW_PARAMETER_ID_GFBR_DOWNLINK) == GFBR);
    CHECK(bitrate_of(&n1.description[0], OGS_NAX_QOS_FLOW_PARAMETER_ID_MFBR_UPLINK) == 0);
    CHECK(bitrate_of(&n1.description[0], OGS_NAX_QOS_FLOW_PARAMETER_ID_MFBR_DOWNLINK) == 2 * GFBR);
    CHECK(n1.description[1].param[0].qos_index == 9 && n1.description[1].num_of_parameter == 1);
    CHECK(n1.description[0].identifier != n1.description[1].identifier && n1.description[0].identifier != default_qfi(sess) &&
            n1.description[1].identifier != default_qfi(sess));

    n2 = read_n2_modify(answer.n2);
    CHECK(n2.decoded && n2.mbs_sessions == 1);
    CHECK(n2.added.num == 2 && n2.added.qfi[0] == n1.description[0].identifier && n2.added.qfi[1] == n1.description[1].identifier);
    CHECK(n2.added.five_qi[0] == 2 && n2.added.gfbr[0] == GFBR && n2.added.mfbr[0] == 2 * GFBR && n2.added.five_qi[1] == 9);
    CHECK(n2.mapping.num == 2 && n2.mapping.mbs_qfi[0] == 1 && n2.mapping.qfi[0] == n2.added.qfi[0] &&
            n2.mapping.mbs_qfi[1] == 2 && n2.mapping.qfi[1] == n2.added.qfi[1]);

    /* the UPF is told nothing until the NG-RAN answers */
    CHECK(num_of_n4 == 0 && n1n2.count == 0);
    CHECK(smf_mbs_sess_has_joined_ue(mbs_sess, sess->id));

    remove_pdu_session(sess);
    end();
}

/* TS 23.247 V19.3.0 clause 7.2.1.3: steps 11a to 11e. TS 29.244 V19.6.0 clause 5.34.3.2: the SMF asks the UPF for the N19mb DL
 * tunnel of the MBS session with the first PDU session, names it with the others, and the MB-UPF gets it once. */
static void test_ran_without_mbs_starts_the_individual_delivery(void)
{
    smf_sess_t *first = pdu_session(1), *second = pdu_session(2);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    uint8_t qfi[2], qfi_of_second[2];
    int added, removed;
    uint32_t teid;
    n4_content_t rules;

    requested(first, JOIN, SERVICE_ID);
    qfi[0] = associated_qfi(first, mbs_sess, 1);
    qfi[1] = associated_qfi(first, mbs_sess, 2);
    forget_messages();
    ran_modifies(first, WITHOUT_MBS, qfi, 2, NULL, 0);
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    rules = rules_sent(first);
    CHECK(rules.sent && rules.num_of_create == 2 && rules.num_of_remove == 0 && rules.num_of_control == 1 && !rules.multicast);
    CHECK(rules.mbs_qfi[0] == 1 && rules.qfi[0] == qfi[0] && rules.mbs_qfi[1] == 2 && rules.qfi[1] == qfi[1]);
    CHECK(rules.mbr[0] == 2 * GFBR && rules.gbr[0] == GFBR && rules.mbr[1] == 0 && rules.gbr[1] == 0);
    CHECK(rules.choose && rules.same_far && rules.urr);

    upf_answers(first, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, NEW_TUNNEL, N19MB_TEID);
    n4mb_tunnels(&added, &removed, &teid);
    CHECK(added == 1 && removed == 0 && teid == N19MB_TEID);
    /* nothing more is sent */
    CHECK(num_of_n4 == 2 && n1n2.count == 0);

    requested(second, JOIN, SERVICE_ID);
    qfi_of_second[0] = associated_qfi(second, mbs_sess, 1);
    qfi_of_second[1] = associated_qfi(second, mbs_sess, 2);
    ran_modifies(second, WITHOUT_MBS, qfi_of_second, 2, NULL, 0);
    rules = rules_sent(second);
    CHECK(rules.num_of_create == 2 && !rules.choose && rules.teid == N19MB_TEID);
    upf_answers(second, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);
    n4mb_tunnels(&added, &removed, &teid);
    CHECK(added == 0 && removed == 0);

    remove_pdu_session(first);
    remove_pdu_session(second);
    end();
}

/* TS 23.247 V19.3.0 clause 7.2.2.2: the PDU session that leaves loses the QoS flows in the UE, in the NG-RAN and in the UPF,
 * and the N19mb DL tunnel ends in the MB-UPF when the UPF says that the last PDU session has left. */
static void test_leave_ends_the_individual_delivery(void)
{
    smf_sess_t *first = pdu_session(1), *second = pdu_session(2);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    uint8_t qfi[2], qfi_of_second[2];
    int added, removed;
    uint32_t teid;
    n1_content_t n1;
    n2_content_t n2;
    n4_content_t rules;

    joined_without_mbs_in_ran(first, mbs_sess, qfi, NEW_TUNNEL);
    joined_without_mbs_in_ran(second, mbs_sess, qfi_of_second, SAME_TUNNEL);

    requested(first, LEAVE, SERVICE_ID);
    n1 = read_n1(answer.n1);
    CHECK(n1.decoded && n1.num == 2 && n1.description[0].code == OGS_NAS_DELETE_NEW_QOS_FLOW_DESCRIPTION &&
            n1.description[0].identifier == qfi[0] && n1.description[0].num_of_parameter == 0 &&
            n1.description[1].identifier == qfi[1]);
    n2 = read_n2_modify(answer.n2);
    CHECK(n2.decoded && n2.released_mbs_sessions == 1 && n2.added.num == 0);
    CHECK(n2.released.num == 2 && n2.released.qfi[0] == qfi[0] && n2.released.qfi[1] == qfi[1]);
    rules = rules_sent(first);
    CHECK(rules.sent && rules.num_of_remove == 2 && rules.num_of_create == 0);
    CHECK(!has_rules(first) && has_rules(second));
    upf_answers(first, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);
    n4mb_tunnels(&added, &removed, &teid);
    CHECK(added == 0 && removed == 0);
    CHECK(ogs_list_empty(&first->mbs_assoc_list));

    requested(second, LEAVE, SERVICE_ID);
    upf_answers(second, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, NO_MORE_TUNNEL, 0);
    n4mb_tunnels(&added, &removed, &teid);
    CHECK(added == 0 && removed == 1);

    /* the next join makes a tunnel again */
    requested(first, JOIN, SERVICE_ID);
    qfi[0] = associated_qfi(first, mbs_sess, 1);
    ran_modifies(first, WITHOUT_MBS, qfi, 1, NULL, 0);
    CHECK(rules_sent(first).choose);

    remove_pdu_session(first);
    remove_pdu_session(second);
    end();
}

/* The MBS session is released: the UE and the NG-RAN are told in one modification, and the UPF loses the rules */
static void test_release_of_the_mbs_session_ends_the_individual_delivery(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    uint8_t qfi[2];
    n1_content_t n1;
    n2_content_t n2;

    joined_without_mbs_in_ran(sess, mbs_sess, qfi, NEW_TUNNEL);
    forget_messages();
    smf_nmbsmf_mbs_session_release_start(mbs_sess, NULL);
    CHECK(n1n2.count == 1);
    n1 = read_n1(n1n2.n1);
    CHECK(n1.decoded && n1.pti == 0 && n1.container_length == 9 && n1.num == 2 &&
            n1.description[0].code == OGS_NAS_DELETE_NEW_QOS_FLOW_DESCRIPTION);
    n2 = read_n2_modify(n1n2.n2);
    CHECK(n2.released_mbs_sessions == 1 && n2.released.num == 2);
    CHECK(rules_sent(sess).num_of_remove == 2 && !has_rules(sess));

    remove_pdu_session(sess);
    end();
}

/* The NG-RAN refuses the modification of a leave: the UE gets a REJECT and leaves locally, and the NG-RAN is told again, once */
static void test_ran_refuses_the_leave(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    uint8_t qfi[2];
    n2_content_t n2;

    joined_without_mbs_in_ran(sess, mbs_sess, qfi, NEW_TUNNEL);
    requested(sess, LEAVE, SERVICE_ID);
    forget_messages();
    ran_refuses_modification(sess);
    CHECK(answer.count == 1 && answer.n1 && !answer.n2);
    CHECK(n1n2.count == 1 && !n1n2.n1);
    n2 = read_n2_modify(n1n2.n2);
    CHECK(n2.released_mbs_sessions == 1 && n2.released.num == 2 && n2.released.qfi[0] == qfi[0] && n2.released.qfi[1] == qfi[1]);
    CHECK(!smf_mbs_sess_has_joined_ue(mbs_sess, sess->id));
    forget_messages();
    ran_refuses_modification(sess);
    CHECK(n1n2.count == 0);

    /* one that joins again meanwhile is not removed */
    requested(sess, JOIN, SERVICE_ID);
    ran_modifies(sess, WITH_MBS, NULL, 0, NULL, 0);
    requested(sess, LEAVE, SERVICE_ID);
    requested(sess, JOIN, SERVICE_ID);
    forget_messages();
    ran_refuses_modification(sess);
    CHECK(n1n2.count == 0 || read_n2_modify(n1n2.n2).released_mbs_sessions == 0);

    /* taken: there is nothing to tell when it refuses another modification */
    requested(sess, JOIN, SERVICE_ID);
    ran_modifies(sess, WITH_MBS, NULL, 0, NULL, 0);
    requested(sess, LEAVE, SERVICE_ID);
    ran_modifies(sess, WITH_MBS, NULL, 0, NULL, 0);
    forget_messages();
    ran_refuses_modification(sess);
    CHECK(n1n2.count == 0);

    remove_pdu_session(sess);
    end();
}

/* The NG-RAN refuses the modification of the removal from an MBS session, and the UE does not get the command that goes with it */
static void test_ran_refuses_the_removal(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);

    requested(sess, JOIN, SERVICE_ID);
    ran_modifies(sess, WITH_MBS, NULL, 0, NULL, 0);
    forget_messages();
    smf_nmbsmf_mbs_session_release_start(mbs_sess, NULL);
    CHECK(n1n2.count == 1 && n1n2.n1 && n1n2.n2);

    /* because of a handover: after it */
    forget_messages();
    ran_refuses_modification_for(sess, NGAP_CauseRadioNetwork_xn_handover_triggered);
    CHECK(n1n2.count == 0);
    path_switched(sess, WITH_MBS, "127.0.0.24", NULL, 0);
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);
    CHECK(n1n2.count == 1 && n1n2.n1 && read_n2_modify(n1n2.n2).released_mbs_sessions == 1);
    CHECK(read_n1(n1n2.n1).container_length == 9);

    /* another cause: at once, and then the UE is told by itself */
    forget_messages();
    ran_refuses_modification(sess);
    CHECK(n1n2.count == 1 && n1n2.n1 && read_n2_modify(n1n2.n2).released_mbs_sessions == 1);
    forget_messages();
    ran_refuses_modification(sess);
    CHECK(n1n2.count == 1 && n1n2.n1 && !n1n2.n2 && read_n1(n1n2.n1).container_length == 9);
    forget_messages();
    ran_refuses_modification(sess);
    CHECK(n1n2.count == 0);

    remove_pdu_session(sess);
    end();
}

/* TS 23.247 V19.3.0 clause 7.2.1.3: the NG-RAN node with MBS gets the data over N3mb, and the UPF is told nothing */
static void test_ran_with_mbs_gets_the_shared_delivery(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    uint8_t qfi[2];

    requested(sess, JOIN, SERVICE_ID);
    qfi[0] = associated_qfi(sess, mbs_sess, 1);
    qfi[1] = associated_qfi(sess, mbs_sess, 2);
    ran_modifies(sess, WITH_MBS, qfi, 2, NULL, 0);
    CHECK(num_of_n4 == 0 && n1n2.count == 0);
    CHECK(sess->ran_mbs_support == SMF_RAN_MBS_SUPPORTED);

    remove_pdu_session(sess);
    end();
}

/* A QoS flow that the NG-RAN does not take gets no data, and the other one does; the PDU session stays in the MBS session */
static void test_qos_flow_refused_by_the_ran_gets_no_rules(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    uint8_t qfi[2];
    n4_content_t rules;

    requested(sess, JOIN, SERVICE_ID);
    qfi[0] = associated_qfi(sess, mbs_sess, 1);
    qfi[1] = associated_qfi(sess, mbs_sess, 2);
    ran_modifies(sess, WITHOUT_MBS, &qfi[1], 1, &qfi[0], 1);
    rules = rules_sent(sess);
    CHECK(rules.num_of_create == 1 && rules.mbs_qfi[0] == 2 && rules.qfi[0] == qfi[1]);
    CHECK(smf_mbs_sess_has_joined_ue(mbs_sess, sess->id) && n1n2.count == 0);
    remove_pdu_session(sess);

    /* a node that does nothing of the modification */
    sess = pdu_session(1);
    requested(sess, JOIN, SERVICE_ID);
    forget_messages();
    ran_refuses_modification(sess);
    CHECK(num_of_n4 == 0 && n1n2.count == 0);
    remove_pdu_session(sess);
    end();
}

/* Two MBS sessions of a PDU session have their own QoS flows, rules and Control Information; a PDU session has four of them at
 * most */
static void test_two_mbs_sessions(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID), *other = mbs_session(OTHER_SERVICE_ID);
    uint8_t qfi[2], other_qfi[2];
    n1_content_t n1;

    joined_without_mbs_in_ran(sess, mbs_sess, qfi, NEW_TUNNEL);
    requested(sess, JOIN, OTHER_SERVICE_ID);
    n1 = read_n1(answer.n1);
    CHECK(n1.num == 2 && n1.container_length == 9);
    other_qfi[0] = associated_qfi(sess, other, 1);
    other_qfi[1] = associated_qfi(sess, other, 2);
    CHECK(other_qfi[0] && other_qfi[1] && other_qfi[0] != qfi[0] && other_qfi[0] != qfi[1] && other_qfi[1] != qfi[0] &&
            other_qfi[1] != qfi[1]);
    ran_modifies(sess, WITHOUT_MBS, other_qfi, 2, NULL, 0);
    CHECK(rules_sent(sess).num_of_create == 2 && rules_sent(sess).choose);
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);

    /* leaving one touches nothing of the other */
    requested(sess, LEAVE, SERVICE_ID);
    n1 = read_n1(answer.n1);
    CHECK(n1.num == 2 && n1.description[0].identifier == qfi[0] && n1.description[1].identifier == qfi[1]);
    CHECK(rules_sent(sess).num_of_remove == 2 && has_rules(sess));
    CHECK(associated_qfi(sess, other, 1) == other_qfi[0]);

    remove_pdu_session(sess);
    end();
}

/* The QoS flows of two MBS sessions, more than those that the QERs of the PFCP session leave: the first ones have an associated
 * QoS flow, and the rest have none */
static void test_many_associated_qos_flows(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID), *other = mbs_session(OTHER_SERVICE_ID);
    uint8_t first[7], rest[7];
    n4_content_t n4;
    int i;

    CHECK(SMF_MBS_MAX_ASSOC_FLOW == 12);
    for (i = 3; i <= 7; i++) {
        add_flow(&mbs_sess->mbs_qos_flow_list, i, 8, 0);
        add_flow(&other->mbs_qos_flow_list, i, 2, GFBR);
    }
    requested(sess, JOIN, SERVICE_ID);
    for (i = 0; i < 7; i++)
        CHECK((first[i] = associated_qfi(sess, mbs_sess, i + 1)) != 0);
    CHECK(read_n1(answer.n1).num == 7 && read_n2_modify(answer.n2).added.num == 7);
    ran_modifies(sess, WITHOUT_MBS, first, 7, NULL, 0);
    n4 = rules_sent(sess);
    CHECK(n4.num_of_create == 7 && n4.qfi[6] == first[6] && n4.mbs_qfi[6] == 7);
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);

    requested(sess, JOIN, OTHER_SERVICE_ID);
    for (i = 0; i < 7; i++) {
        rest[i] = associated_qfi(sess, other, i + 1);
        CHECK((rest[i] != 0) == (i < 5));
    }
    CHECK(read_n1(answer.n1).num == 5 && read_n2_modify(answer.n2).added.num == 5);
    ran_modifies(sess, WITHOUT_MBS, rest, 5, NULL, 0);
    n4 = rules_sent(sess);
    CHECK(n4.num_of_create == 5 && n4.qfi[4] == rest[4] && n4.mbr[4] == 2 * GFBR);
    CHECK(ogs_list_count(&sess->pfcp.qer_list) == 13 && ogs_list_count(&sess->pfcp.urr_list) == 13);
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);

    /* leaving gives them all back */
    requested(sess, LEAVE, SERVICE_ID);
    CHECK(read_n1(answer.n1).num == 7 && read_n2_modify(answer.n2).released.num == 7);
    CHECK(rules_sent(sess).num_of_remove == 7);
    CHECK(ogs_list_count(&sess->pfcp.qer_list) == 6);
    remove_pdu_session(sess);

    /* all of them in one command */
    for (i = 8; i <= 12; i++)
        add_flow(&mbs_sess->mbs_qos_flow_list, i, 8, 0);
    sess = pdu_session(1);
    requested(sess, JOIN, SERVICE_ID);
    CHECK(read_n1(answer.n1).num == 12 && read_n2_modify(answer.n2).added.num == 12);

    remove_pdu_session(sess);
    end();
}

/* === The UPF ========================================================== */

/* TS 23.247 V19.3.0 clause 7.2.1.3: with multicast transport over N19mb the UPF joins the low layer SSM of the MB-UPF, and the
 * MB-UPF is told nothing */
static void test_multicast_transport_over_n19mb(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    uint8_t qfi[2];
    n4_content_t rules;

    CHECK(smf_mbs_individual_delivery_configure("true", "multicast", NULL));
    mbs_sess->upf->c_teid = 0x99;
    mbs_sess->upf->ll_ssm.dest_ip_addr.ipv4 = 1;
    mbs_sess->upf->ll_ssm.dest_ip_addr.addr = inet_addr("232.0.0.9");
    mbs_sess->upf->ll_ssm.src_ip_addr.ipv4 = 1;
    mbs_sess->upf->ll_ssm.src_ip_addr.addr = inet_addr("127.0.0.8");
    requested(sess, JOIN, SERVICE_ID);
    qfi[0] = associated_qfi(sess, mbs_sess, 1);
    ran_modifies(sess, WITHOUT_MBS, qfi, 1, NULL, 0);
    rules = rules_sent(sess);
    CHECK(rules.num_of_create == 1 && rules.multicast && !rules.choose && !rules.teid);
    if (rules.multicast) {
        ogs_pfcp_multicast_transport_information_t *multicast = last_n4(upf, sess->upf_n4_seid)->message->
            pfcp_session_modification_request.mbs_session_n4_control_information[0].multicast_transport_information.data;

        CHECK(be32toh(multicast->c_teid) == 0x99);
    }
    CHECK(smf_mbs_individual_delivery_configure("true", NULL, NULL));

    remove_pdu_session(sess);
    end();
}

/* The UPF of \p sess was told last of that low layer SSM */
static bool told_ssm(smf_sess_t *sess, const char *dest, uint32_t c_teid)
{
    n4_message_t *sent = last_n4(upf, sess->upf_n4_seid);
    ogs_pfcp_tlv_multicast_transport_information_t *ie = sent ?
        &sent->message->pfcp_session_modification_request.mbs_session_n4_control_information[0].multicast_transport_information :
        NULL;
    ogs_pfcp_multicast_transport_information_t multicast;

    return ie && ie->presence && ogs_pfcp_parse_multicast_transport_information(&multicast, ie) > 0 &&
        be32toh(multicast.c_teid) == c_teid &&
        multicast.ip_multicast_distribution_address.ipv4_addr == inet_addr(dest);
}

/* The restoration at another MB-UPF.
 * TS 23.527 V19.5.0 clause 8.2.3: “the SMF shall update the UPF terminating the N19mb tunnel about the new LL SSM address and C-TEID” */
static void test_new_low_layer_ssm_after_a_relocation(void)
{
    smf_sess_t *sess[] = { pdu_session(1), pdu_session(2) };
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    ogs_pfcp_session_establishment_response_t rsp;
    ogs_pfcp_f_seid_t f_seid;
    uint8_t qfi;
    n4_content_t rules;
    int i;

    CHECK(smf_mbs_individual_delivery_configure("true", "multicast", NULL));
    mbs_sess->upf->c_teid = 0x99;
    mbs_sess->upf->ll_ssm.dest_ip_addr.ipv4 = 1;
    mbs_sess->upf->ll_ssm.dest_ip_addr.addr = inet_addr("232.0.0.9");
    mbs_sess->upf->ll_ssm.src_ip_addr.ipv4 = 1;
    mbs_sess->upf->ll_ssm.src_ip_addr.addr = inet_addr("127.0.0.8");
    for (i = 0; i < 2; i++) {
        requested(sess[i], JOIN, SERVICE_ID);
        qfi = associated_qfi(sess[i], mbs_sess, 1);
        ran_modifies(sess[i], WITHOUT_MBS, &qfi, 1, NULL, 0);
        CHECK(told_ssm(sess[i], "232.0.0.9", 0x99));
        upf_answers(sess[i], OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);
    }

    memset(&rsp, 0, sizeof(rsp));
    memset(&f_seid, 0, sizeof(f_seid));
    f_seid.seid = htobe64(MB_UPF_SEID);
    rsp.cause.presence = 1;
    rsp.cause.u8 = OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
    rsp.up_f_seid.presence = 1;
    rsp.up_f_seid.data = &f_seid;
    rsp.up_f_seid.len = sizeof(f_seid);
    mbs_sess->upf->relocating = true;
    mbs_sess->upf->c_teid = 0x9a;
    mbs_sess->upf->ll_ssm.dest_ip_addr.addr = inet_addr("232.0.0.10");
    forget_messages();
    smf_n4mb_handle_session_restoration_response(
            mbs_sess->upf, ogs_pfcp_xact_local_create(mb_upf, NULL, NULL), &rsp);

    /* the two PDU sessions are in the same UPF: one request, without other rules */
    CHECK((last_n4(upf, sess[0]->upf_n4_seid) != NULL) + (last_n4(upf, sess[1]->upf_n4_seid) != NULL) == 1);
    i = last_n4(upf, sess[0]->upf_n4_seid) ? 0 : 1;
    rules = rules_sent(sess[i]);
    CHECK(rules.num_of_create == 0 && rules.num_of_remove == 0 && rules.num_of_control == 1);
    CHECK(told_ssm(sess[i], "232.0.0.10", 0x9a));
    upf_answers(sess[i], OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);
    forget_messages();
    smf_mbs_individual_update(sess[i]);
    CHECK(num_of_n4 == 0);

    /* by unicast, it is of no interest to the UPF */
    CHECK(smf_mbs_individual_delivery_configure("true", NULL, NULL));
    smf_mbs_individual_multicast_changed(mbs_sess);
    CHECK(num_of_n4 == 0);

    remove_pdu_session(sess[0]);
    remove_pdu_session(sess[1]);
    end();
}

/* TS 38.413 V19.4.0 clause 9.3.1.206: the MBS Session ID has the NID of an MBS session of an SNPN */
static void test_nid_of_the_mbs_session(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    ogs_pkbuf_t *setup = NULL;
    n2_content_t n2;

    mbs_sess->mbs_session_id.nid = ogs_strdup(NID);
    requested(sess, JOIN, SERVICE_ID);
    n2 = read_n2_modify(answer.n2);
    CHECK(n2.mbs_sessions == 1 && n2.with_nid == 1);
    setup = ngap_build_pdu_session_resource_setup_request_transfer(sess);
    CHECK(read_n2_setup(setup).with_nid == 1);
    if (setup)
        ogs_pkbuf_free(setup);
    requested(sess, LEAVE, SERVICE_ID);
    n2 = read_n2_modify(answer.n2);
    CHECK(n2.released_mbs_sessions == 1 && n2.with_nid == 1);

    ogs_free(mbs_sess->mbs_session_id.nid);
    mbs_sess->mbs_session_id.nid = NULL;
    requested(sess, JOIN, SERVICE_ID);
    n2 = read_n2_modify(answer.n2);
    CHECK(n2.mbs_sessions == 1 && n2.with_nid == 0);

    remove_pdu_session(sess);
    end();
}

/* TS 24.008 V19.5.0 figure 10.5.154: the MCC and MNC of a TMGI (octets 6 to 8) are optional. It is one of the serving PLMN. */
static void test_join_with_a_tmgi_without_the_plmn(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    uint8_t container[TMGI_ENTRY_LEN];

    ogs_plmn_id_build(&sess->serving_plmn_id, 1, 1, 2);
    put_tmgi_entry(container, JOIN, SERVICE_ID);
    container[1] = 3;
    requested_with(sess, container, 5);
    CHECK(smf_mbs_sess_has_joined_ue(mbs_sess, sess->id));
    CHECK(read_n2_modify(answer.n2).mbs_sessions == 1);

    remove_pdu_session(sess);
    end();
}

/* The N19mb DL tunnel that the SMF names may have ended at the UPF: it is asked for a new one; what the UPF then refuses is not
 * asked for again until something changes */
static void test_rules_refused_by_the_upf(void)
{
    smf_sess_t *first = pdu_session(1), *second = pdu_session(2);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    uint8_t qfi[2];
    int count;

    joined_without_mbs_in_ran(first, mbs_sess, qfi, NEW_TUNNEL);
    requested(second, JOIN, SERVICE_ID);
    qfi[0] = associated_qfi(second, mbs_sess, 1);
    qfi[1] = associated_qfi(second, mbs_sess, 2);
    ran_modifies(second, WITHOUT_MBS, qfi, 2, NULL, 0);
    CHECK(rules_sent(second).teid == N19MB_TEID);
    upf_answers(second, OGS_PFCP_CAUSE_REQUEST_REJECTED, SAME_TUNNEL, 0);
    CHECK(rules_sent(second).num_of_create == 2 && rules_sent(second).choose);
    count = num_of_n4;
    upf_answers(second, OGS_PFCP_CAUSE_REQUEST_REJECTED, SAME_TUNNEL, 0);
    CHECK(num_of_n4 == count && !has_rules(second));
    smf_mbs_individual_update(second);
    CHECK(num_of_n4 == count);

    /* a UPF without MBS over N4 (TS 29.244 V19.6.0 table 8.2.25-1, MBSN4) is not asked */
    upf->up_function_features.mbsn4 = 0;
    remove_pdu_session(second);
    second = pdu_session(2);
    requested(second, JOIN, SERVICE_ID);
    qfi[0] = associated_qfi(second, mbs_sess, 1);
    ran_modifies(second, WITHOUT_MBS, qfi, 1, NULL, 0);
    CHECK(num_of_n4 == 0);
    upf->up_function_features.mbsn4 = 1;

    remove_pdu_session(first);
    remove_pdu_session(second);
    end();
}

/* The MB-UPF got a GTP-U Error Indication for the N19mb DL tunnel (TS 23.527 V19.5.0 clause 5.3): it stops sending to it, and the
 * next PDU session asks for a tunnel */
static void test_error_indication_on_the_n19mb_tunnel(void)
{
    smf_sess_t *first = pdu_session(1), *second = pdu_session(2);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    uint8_t qfi[2];
    int added, removed;
    uint32_t teid;
    ogs_ip_t addr;

    memset(&addr, 0, sizeof(addr));
    addr.ipv4 = 1;
    addr.addr = inet_addr("127.0.0.7");
    joined_without_mbs_in_ran(first, mbs_sess, qfi, NEW_TUNNEL);
    forget_messages();
    CHECK(smf_mbs_upf_take_error_indication(mbs_sess->upf, &addr, N19MB_TEID) == 1);
    n4mb_tunnels(&added, &removed, &teid);
    CHECK(added == 0 && removed == 1);

    requested(second, JOIN, SERVICE_ID);
    qfi[0] = associated_qfi(second, mbs_sess, 1);
    ran_modifies(second, WITHOUT_MBS, qfi, 1, NULL, 0);
    CHECK(rules_sent(second).num_of_create == 1 && rules_sent(second).choose);
    /* the UPF gives the one that it had: the MB-UPF sends to it again */
    upf_answers(second, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, NEW_TUNNEL, N19MB_TEID);
    n4mb_tunnels(&added, &removed, &teid);
    CHECK(added == 1 && removed == 0 && teid == N19MB_TEID);

    remove_pdu_session(first);
    remove_pdu_session(second);
    end();
}

/* The UPF gives another N19mb DL tunnel in place of the one it had: the MB-UPF is told of both */
static void test_another_n19mb_tunnel_of_the_same_upf(void)
{
    smf_sess_t *first = pdu_session(1), *second = pdu_session(2);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    uint8_t qfi[2];
    int added, removed;
    uint32_t teid;

    joined_without_mbs_in_ran(first, mbs_sess, qfi, NEW_TUNNEL);
    requested(second, JOIN, SERVICE_ID);
    qfi[0] = associated_qfi(second, mbs_sess, 1);
    ran_modifies(second, WITHOUT_MBS, qfi, 1, NULL, 0);
    upf_answers(second, OGS_PFCP_CAUSE_REQUEST_REJECTED, SAME_TUNNEL, 0);
    CHECK(rules_sent(second).choose);
    upf_answers(second, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, NEW_TUNNEL, N19MB_TEID + 1);
    n4mb_tunnels(&added, &removed, &teid);
    CHECK(added == 1 && removed == 1 && teid == N19MB_TEID + 1);

    remove_pdu_session(first);
    remove_pdu_session(second);
    end();
}

/* The PFCP session is made again after a restart of the UPF: the rules go in the establishment, with a new N19mb DL tunnel */
static void test_restoration_of_the_upf(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    ogs_pfcp_session_establishment_request_t *req = NULL;
    uint8_t qfi[2];
    int i, num = 0;

    joined_without_mbs_in_ran(sess, mbs_sess, qfi, NEW_TUNNEL);
    forget_messages();
    CHECK(smf_5gc_pfcp_send_session_establishment_request(sess, NULL, OGS_PFCP_CREATE_RESTORATION_INDICATION) == OGS_OK);
    CHECK(num_of_n4 == 1);
    if (num_of_n4) {
        req = &n4[0].message->pfcp_session_establishment_request;
        for (i = 0; i < OGS_ARRAY_SIZE(req->create_pdr); i++) {
            ogs_pfcp_tlv_pdi_t *pdi = &req->create_pdr[i].pdi;

            if (!req->create_pdr[i].presence || !pdi->mbs_session_identifier.presence)
                continue;
            num++;
            CHECK(pdi->local_f_teid.presence && (*(uint8_t *)pdi->local_f_teid.data & 0x04));
        }
        CHECK(num == 2 && req->mbs_session_n4_control_information[0].presence &&
                !req->mbs_session_n4_control_information[1].presence);
    }

    remove_pdu_session(sess);
    end();
}

/* === Changes of the MBS session ======================================= */

/* TS 23.247 V19.3.0 clause 7.2.5.3 step 4a and clause 7.2.5.2: the QoS flows end in a node without MBS when the MBS session is
 * deactivated, with their rules, and come back when it is activated. The UE keeps their descriptions. */
static void test_deactivation_and_activation(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    uint8_t qfi[2];
    n2_content_t n2;

    joined_without_mbs_in_ran(sess, mbs_sess, qfi, NEW_TUNNEL);
    forget_messages();
    mbs_sess->activity_status = OpenAPI_mbs_session_activity_status_INACTIVE;
    smf_mbs_individual_session_changed(mbs_sess);
    CHECK(n1n2.count == 1 && !n1n2.n1);
    n2 = read_n2_modify(n1n2.n2);
    CHECK(n2.released.num == 2 && n2.released.qfi[0] == qfi[0] && n2.released_mbs_sessions == 0 && n2.added.num == 0);
    CHECK(n2.released_mbs.num == 0);
    CHECK(rules_sent(sess).num_of_remove == 2 && !has_rules(sess));
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, NO_MORE_TUNNEL, 0);
    ran_modifies(sess, WITHOUT_MBS, NULL, 0, NULL, 0);

    forget_messages();
    mbs_sess->activity_status = OpenAPI_mbs_session_activity_status_ACTIVE;
    smf_mbs_individual_session_changed(mbs_sess);
    CHECK(n1n2.count == 1 && !n1n2.n1);
    n2 = read_n2_modify(n1n2.n2);
    CHECK(n2.added.num == 2 && n2.added.qfi[0] == qfi[0] && n2.added.qfi[1] == qfi[1] && n2.mapping.num == 2);
    CHECK(num_of_n4 == 0);
    ran_modifies(sess, WITHOUT_MBS, qfi, 2, NULL, 0);
    CHECK(rules_sent(sess).num_of_create == 2 && rules_sent(sess).choose);

    /* the same, asked for by the consumer of the MB-SMF */
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, NEW_TUNNEL, N19MB_TEID);
    forget_messages();
    {
        OpenAPI_list_t *items = OpenAPI_list_create();
        cJSON *json = cJSON_CreateString("INACTIVE");
        OpenAPI_patch_item_t *item = OpenAPI_patch_item_create(OpenAPI_patch_operation_replace,
                ogs_strdup("/activityStatus"), NULL, false, OpenAPI_any_type_create(json));
        ogs_sbi_message_t message;

        cJSON_Delete(json);
        memset(&message, 0, sizeof(message));
        OpenAPI_list_add(items, item);
        CHECK(smf_nmbsmf_mbs_session_patch_apply(mbs_sess, STREAM, &message, items, true));
        OpenAPI_patch_item_free(item);
        OpenAPI_list_free(items);
    }
    CHECK(mbs_sess->activity_status == OpenAPI_mbs_session_activity_status_INACTIVE);
    CHECK(read_n2_modify(n1n2.n2).released.num == 2 && !has_rules(sess));

    remove_pdu_session(sess);
    end();
}

/* The FAR of the PDRs that the only modification of the PDU session changes, 0 when it is not that of both PDRs */
static uint32_t far_given(smf_sess_t *sess)
{
    n4_message_t *sent = last_n4(upf, sess->upf_n4_seid);
    ogs_pfcp_session_modification_request_t *req = sent ? &sent->message->pfcp_session_modification_request : NULL;

    if (!req || !req->update_pdr[0].presence || !req->update_pdr[1].presence || req->update_pdr[2].presence ||
            req->update_pdr[0].pdr_id.u16 == req->update_pdr[1].pdr_id.u16 ||
            req->update_pdr[0].far_id.u32 != req->update_pdr[1].far_id.u32 || req->create_pdr[0].presence ||
            req->remove_pdr[0].presence)
        return 0;
    return req->update_pdr[0].far_id.u32;
}

/* The deactivation removes the PDRs, but TS 29.244 V19.6.0 clause 5.34.3.2: “unless the SMF decides to keep the UPF
 * receiving MBS Session data from N19mb, in which case the PDR shall be associated with a FAR set to drop packets”.
 * At the activation, TS 29.244 V19.6.0 clause 5.34.3.2: “associating the DL PDR(s) of the MBS QoS flows with the FAR provisioned with the N3 DL F-TEID to forward
 * packets” */
static void test_n19mb_kept_while_inactive(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    ogs_pfcp_session_modification_request_t *req = NULL;
    uint32_t dl_far = smf_default_bearer_in_sess(sess)->dl_far->id, drop_far = 0;
    uint8_t qfi[2];
    int i;

    CHECK(smf_mbs_individual_delivery_configure("true", NULL, "true"));
    joined_without_mbs_in_ran(sess, mbs_sess, qfi, NEW_TUNNEL);
    for (i = 0; i < 2; i++) {       /* the second time the same */
        forget_messages();
        mbs_sess->activity_status = OpenAPI_mbs_session_activity_status_INACTIVE;
        smf_mbs_individual_session_changed(mbs_sess);
        CHECK(n1n2.count == 1 && read_n2_modify(n1n2.n2).released.num == 2);
        drop_far = far_given(sess);
        CHECK(drop_far && drop_far != dl_far && has_rules(sess));
        req = &last_n4(upf, sess->upf_n4_seid)->message->pfcp_session_modification_request;
        CHECK(req->create_far[0].presence && req->create_far[0].far_id.u32 == drop_far && !req->create_far[1].presence);
        CHECK(req->create_far[0].apply_action.u16 == OGS_PFCP_APPLY_ACTION_DROP);
        upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);
        ran_modifies(sess, WITHOUT_MBS, NULL, 0, NULL, 0);

        /* forwarded once the NG-RAN node has the QoS flows */
        forget_messages();
        mbs_sess->activity_status = OpenAPI_mbs_session_activity_status_ACTIVE;
        smf_mbs_individual_session_changed(mbs_sess);
        CHECK(n1n2.count == 1 && read_n2_modify(n1n2.n2).added.num == 2 && num_of_n4 == 0);
        ran_modifies(sess, WITHOUT_MBS, qfi, 2, NULL, 0);
        CHECK(far_given(sess) == dl_far);
        req = &last_n4(upf, sess->upf_n4_seid)->message->pfcp_session_modification_request;
        CHECK(req->remove_far[0].presence && req->remove_far[0].far_id.u32 == drop_far && !req->create_far[0].presence);
        upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);
    }

    /* the UPF refuses the change: the reception ends */
    forget_messages();
    mbs_sess->activity_status = OpenAPI_mbs_session_activity_status_INACTIVE;
    smf_mbs_individual_session_changed(mbs_sess);
    CHECK(far_given(sess));
    upf_answers(sess, OGS_PFCP_CAUSE_RULE_CREATION_MODIFICATION_FAILURE, SAME_TUNNEL, 0);
    CHECK(rules_sent(sess).num_of_remove == 2 && !has_rules(sess));
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, NO_MORE_TUNNEL, 0);
    ran_modifies(sess, WITHOUT_MBS, NULL, 0, NULL, 0);
    mbs_sess->activity_status = OpenAPI_mbs_session_activity_status_ACTIVE;
    smf_mbs_individual_session_changed(mbs_sess);
    ran_modifies(sess, WITHOUT_MBS, qfi, 2, NULL, 0);
    CHECK(rules_sent(sess).num_of_create == 2 && rules_sent(sess).same_far);
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, NEW_TUNNEL, N19MB_TEID);

    /* the UE leaves while the MBS session is inactive */
    mbs_sess->activity_status = OpenAPI_mbs_session_activity_status_INACTIVE;
    smf_mbs_individual_session_changed(mbs_sess);
    drop_far = far_given(sess);
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);
    ran_modifies(sess, WITHOUT_MBS, NULL, 0, NULL, 0);
    forget_messages();
    requested(sess, LEAVE, SERVICE_ID);
    CHECK(!has_rules(sess));
    req = &last_n4(upf, sess->upf_n4_seid)->message->pfcp_session_modification_request;
    CHECK(req->remove_pdr[1].presence && req->remove_far[0].presence && req->remove_far[0].far_id.u32 == drop_far);

    CHECK(smf_mbs_individual_delivery_configure("true", NULL, NULL));
    remove_pdu_session(sess);
    end();
}

/* TS 23.247 V19.3.0 clause 7.2.8: “For the non-MBS supporting NG-RAN node, the unicast QoS flow associated with the MBS session are not established.” */
static void test_join_of_an_inactive_mbs_session(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    n2_content_t n2;

    mbs_sess->activity_status = OpenAPI_mbs_session_activity_status_INACTIVE;
    requested(sess, JOIN, SERVICE_ID);
    CHECK(read_n1(answer.n1).num == 2);
    n2 = read_n2_modify(answer.n2);
    CHECK(n2.mbs_sessions == 1 && n2.added.num == 0 && n2.mapping.num == 0);
    ran_modifies(sess, WITHOUT_MBS, NULL, 0, NULL, 0);
    CHECK(num_of_n4 == 0 && n1n2.count == 0);
    remove_pdu_session(sess);

    /* a node with MBS gets them once it is known to have it: it holds them without resources */
    sess = pdu_session(1);
    requested(sess, JOIN, SERVICE_ID);
    ran_modifies(sess, WITH_MBS, NULL, 0, NULL, 0);
    CHECK(num_of_n4 == 0 && n1n2.count == 1 && !n1n2.n1);
    n2 = read_n2_modify(n1n2.n2);
    CHECK(n2.added.num == 2 && n2.mapping.num == 2);
    remove_pdu_session(sess);
    end();
}

/* TS 23.247 V19.3.0 clause 6.6: the associated QoS flows have the QoS of those of the MBS session, also after a change: one
 * that has other bit rates, one that ends and one that comes */
static void test_change_of_the_qos_of_the_mbs_session(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    smf_mbs_qos_flow_t *flow = NULL;
    uint8_t qfi[2], new_qfi;
    n1_content_t n1;
    n2_content_t n2;
    n4_content_t rules;

    joined_without_mbs_in_ran(sess, mbs_sess, qfi, NEW_TUNNEL);
    forget_messages();
    flow = ogs_list_first(&mbs_sess->mbs_qos_flow_list);
    flow->gfbr = 2 * GFBR;
    flow->mfbr = 2 * GFBR;
    flow = ogs_list_next(flow);
    flow->qfi = 3;
    flow->five_qi = 7;
    smf_mbs_individual_session_changed(mbs_sess);
    new_qfi = associated_qfi(sess, mbs_sess, 3);
    CHECK(new_qfi && new_qfi != qfi[0] && new_qfi != qfi[1]);

    CHECK(n1n2.count == 1);
    n1 = read_n1(n1n2.n1);
    CHECK(n1.num == 3 && n1.container_length == 0 && n1.pti == 0);
    CHECK(n1.description[0].code == OGS_NAS_MODIFY_NEW_QOS_FLOW_DESCRIPTION && n1.description[0].identifier == qfi[0] &&
            bitrate_of(&n1.description[0], OGS_NAX_QOS_FLOW_PARAMETER_ID_GFBR_DOWNLINK) == 2 * GFBR);
    CHECK(n1.description[1].code == OGS_NAS_DELETE_NEW_QOS_FLOW_DESCRIPTION && n1.description[1].identifier == qfi[1]);
    CHECK(n1.description[2].code == OGS_NAS_CREATE_NEW_QOS_FLOW_DESCRIPTION && n1.description[2].identifier == new_qfi &&
            n1.description[2].param[0].qos_index == 7);
    n2 = read_n2_modify(n1n2.n2);
    CHECK(n2.added.num == 2 && n2.added.qfi[0] == qfi[0] && n2.added.gfbr[0] == 2 * GFBR && n2.added.qfi[1] == new_qfi);
    CHECK(n2.released.num == 1 && n2.released.qfi[0] == qfi[1] && n2.released_mbs.num == 1 && n2.released_mbs.qfi[0] == 2);
    rules = rules_sent(sess);
    CHECK(rules.num_of_update == 1 && rules.gbr[0] == 2 * GFBR && rules.num_of_remove == 1 && rules.num_of_create == 0);
    CHECK(!rules.num_of_mbr_removed && !rules.num_of_gbr_removed);
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);

    qfi[1] = new_qfi;
    ran_modifies(sess, WITHOUT_MBS, qfi, 2, NULL, 0);
    rules = rules_sent(sess);
    CHECK(rules.num_of_create == 1 && rules.mbs_qfi[0] == 3 && rules.qfi[0] == new_qfi && rules.teid == N19MB_TEID);
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);

    /* the GBR flow is non-GBR now: the UPF does not keep its bit rates */
    flow = ogs_list_first(&mbs_sess->mbs_qos_flow_list);
    flow->gbr = false;
    flow->five_qi = 9;
    smf_mbs_individual_session_changed(mbs_sess);
    rules = rules_sent(sess);
    CHECK(rules.num_of_update == 1 && rules.num_of_mbr_removed == 1 && rules.num_of_gbr_removed == 1);

    remove_pdu_session(sess);
    end();
}

/* TS 38.413 V19.4.0 clause 8.2.3.2: “For a PDU session or a QoS flow which failed to be modified, the NG-RAN node shall fall back to the configuration of the PDU session or the QoS flow as it was configured prior to the reception of the PDU SESSION RESOURCE MODIFY REQUEST message.”
 *
 * TS 23.502 V19.10.0 clause 4.3.3.2: “If the N2 SM information indicates failure of whole N2 SM request (i.e. no part of the N2 SM request is successful in (R)AN), the SMF assumes that the NAS PDU, if provided in step 3, was not forwarded by NG-RAN to UE, as described in TS 38.413 [10].” */
static void test_change_of_the_qos_refused_by_the_ran(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    smf_mbs_qos_flow_t *flow = NULL;
    uint8_t qfi[2];
    n1_content_t n1;
    n2_content_t n2;

    joined_without_mbs_in_ran(sess, mbs_sess, qfi, NEW_TUNNEL);
    flow = ogs_list_first(&mbs_sess->mbs_qos_flow_list);

    /* one QoS flow: it goes on, and the UE had the command */
    flow->gfbr = 2 * GFBR;
    flow->mfbr = 2 * GFBR;
    smf_mbs_individual_session_changed(mbs_sess);
    forget_messages();
    ran_modifies(sess, WITHOUT_MBS, NULL, 0, qfi, 1);
    CHECK(num_of_n4 == 0 && n1n2.count == 0 && has_rules(sess));

    /* the whole modification: the UE is told by itself */
    flow->gfbr = 3 * GFBR;
    flow->mfbr = 3 * GFBR;
    smf_mbs_individual_session_changed(mbs_sess);
    forget_messages();
    ran_refuses_modification(sess);
    CHECK(num_of_n4 == 0 && has_rules(sess));
    CHECK(n1n2.count == 1 && n1n2.n1 && !n1n2.n2);
    n1 = read_n1(n1n2.n1);
    CHECK(n1.num == 1 && n1.description[0].code == OGS_NAS_MODIFY_NEW_QOS_FLOW_DESCRIPTION &&
            n1.description[0].identifier == qfi[0] &&
            bitrate_of(&n1.description[0], OGS_NAX_QOS_FLOW_PARAMETER_ID_GFBR_DOWNLINK) == 3 * GFBR);

    /* the NG-RAN has the QoS flow, and is told to release it when the UE leaves */
    forget_messages();
    requested(sess, LEAVE, SERVICE_ID);
    n2 = read_n2_modify(answer.n2);
    CHECK(n2.released.num == 2 && n2.released.qfi[0] == qfi[0]);
    remove_pdu_session(sess);
    end();
}

/* === User plane and handovers ========================================= */

/* TS 23.247 V19.3.0 clause 7.2.8: at the activation of the user plane the NG-RAN is given the MBS sessions with their QoS
 * flows. The UPF keeps the rules meanwhile, whose FAR buffers. */
static void test_user_plane_activation(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    uint8_t qfi[2];
    n2_content_t n2;

    joined_without_mbs_in_ran(sess, mbs_sess, qfi, NEW_TUNNEL);
    forget_messages();
    amf_updates(sess, OpenAPI_up_cnx_state_DEACTIVATED, 0);
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);
    CHECK(sess->up_cnx_state == OpenAPI_up_cnx_state_DEACTIVATED && has_rules(sess) && num_of_n4 == 1);
    CHECK(sess->ran_mbs_support == SMF_RAN_MBS_UNKNOWN);

    forget_messages();
    sess->sm.state = (ogs_fsm_handler_t)smf_gsm_state_operational;
    amf_updates(sess, OpenAPI_up_cnx_state_ACTIVATING, 0);
    n2 = read_n2_setup(answer.n2);
    CHECK(n2.decoded && n2.mbs_sessions == 1);
    CHECK(n2.added.num == 3 && n2.added.qfi[0] == default_qfi(sess) && n2.added.qfi[1] == qfi[0] && n2.added.qfi[2] == qfi[1]);
    CHECK(n2.added.gfbr[1] == GFBR && n2.mapping.num == 2 && n2.mapping.qfi[0] == qfi[0] && n2.mapping.mbs_qfi[0] == 1);

    /* a node without MBS goes on with the rules that are there */
    forget_messages();
    ran_sets_up(sess, WITHOUT_MBS, "127.0.0.21", qfi, 2);
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);
    CHECK(sess->up_cnx_state == OpenAPI_up_cnx_state_ACTIVATED && has_rules(sess) && num_of_n4 == 1 && n1n2.count == 0);

    /* one with MBS gets the data over N3mb: the rules go */
    amf_updates(sess, OpenAPI_up_cnx_state_DEACTIVATED, 0);
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);
    amf_updates(sess, OpenAPI_up_cnx_state_ACTIVATING, 0);
    forget_messages();
    ran_sets_up(sess, WITH_MBS, "127.0.0.22", NULL, 0);
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);
    CHECK(rules_sent(sess).num_of_remove == 2 && !has_rules(sess) && n1n2.count == 0);

    remove_pdu_session(sess);
    end();
}

/* TS 23.247 V19.3.0 clause 7.2.3.2: after an Xn handover from a node without MBS to one with MBS, the SMF gives it the MBS
 * session with a modification of the PDU session, and the UPF stops when the node has answered; clause 7.2.3.6 for the other
 * way. */
static void test_xn_handover(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    uint8_t qfi[2];
    n2_content_t n2;

    joined_without_mbs_in_ran(sess, mbs_sess, qfi, NEW_TUNNEL);
    forget_messages();
    path_switched(sess, WITH_MBS, "127.0.0.22", qfi, 2);
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);
    CHECK(n1n2.count == 1 && !n1n2.n1);
    n2 = read_n2_modify(n1n2.n2);
    CHECK(n2.mbs_sessions == 1 && n2.mapping.num == 2 && n2.mapping.qfi[0] == qfi[0] && n2.added.num == 0);
    CHECK(has_rules(sess) && num_of_n4 == 1);
    ran_modifies(sess, WITH_MBS, NULL, 0, NULL, 0);
    CHECK(rules_sent(sess).num_of_remove == 2 && !has_rules(sess));
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, NO_MORE_TUNNEL, 0);

    /* to a node without MBS: it has the QoS flows, and the UPF gets the rules */
    forget_messages();
    path_switched(sess, WITHOUT_MBS, "127.0.0.23", qfi, 2);
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);
    CHECK(n1n2.count == 0 && rules_sent(sess).num_of_create == 2 && rules_sent(sess).choose);
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, NEW_TUNNEL, N19MB_TEID);

    /* a node with MBS that refuses the MBS session: the UPF goes on, and the node is asked again when the MBS session changes */
    path_switched(sess, WITH_MBS, "127.0.0.24", qfi, 2);
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);
    forget_messages();
    ran_refuses_modification(sess);
    CHECK(has_rules(sess) && num_of_n4 == 0 && n1n2.count == 0);
    smf_mbs_individual_session_changed(mbs_sess);
    CHECK(n1n2.count == 1 && !n1n2.n1 && read_n2_modify(n1n2.n2).mbs_sessions == 1);
    CHECK(has_rules(sess) && num_of_n4 == 0);
    ran_modifies(sess, WITH_MBS, NULL, 0, NULL, 0);
    CHECK(rules_sent(sess).num_of_remove == 2 && !has_rules(sess));

    remove_pdu_session(sess);
    end();
}

/* Between two nodes with MBS nothing is sent, also of an inactive MBS session.
 * TS 23.247 V19.3.0 clause 7.2.3.6: “After a handover to a target NG-RAN node not supporting MBS, the SMF removes the associated QoS flow(s) information.” */
static void test_xn_handover_between_nodes_with_mbs(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    uint8_t qfi[2];

    requested(sess, JOIN, SERVICE_ID);
    qfi[0] = associated_qfi(sess, mbs_sess, 1);
    qfi[1] = associated_qfi(sess, mbs_sess, 2);
    ran_modifies(sess, WITH_MBS, qfi, 2, NULL, 0);
    forget_messages();
    path_switched(sess, WITH_MBS, "127.0.0.22", NULL, 0);
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);
    CHECK(n1n2.count == 0 && num_of_n4 == 1);

    mbs_sess->activity_status = OpenAPI_mbs_session_activity_status_INACTIVE;
    smf_mbs_individual_session_changed(mbs_sess);
    CHECK(n1n2.count == 0);
    forget_messages();
    path_switched(sess, WITHOUT_MBS, "127.0.0.23", qfi, 2);
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);
    CHECK(n1n2.count == 1 && read_n2_modify(n1n2.n2).released.num == 2);
    CHECK(num_of_n4 == 1 && !has_rules(sess));

    remove_pdu_session(sess);
    end();
}

/* An N2 handover changes the delivery when it is completed, and not when it is cancelled */
static void test_n2_handover(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    uint8_t qfi[2];

    joined_without_mbs_in_ran(sess, mbs_sess, qfi, NEW_TUNNEL);
    forget_messages();
    sess->sm.state = (ogs_fsm_handler_t)smf_gsm_state_operational;

    /* the Handover Request to the target has the PDU session set up */
    ogs_pkbuf_free(ngap_build_pdu_session_resource_setup_request_transfer(sess));
    handover_prepared(sess, WITH_MBS, "127.0.0.22", NULL, 0);
    CHECK(num_of_n4 == 0 && has_rules(sess) && sess->ran_mbs_support == SMF_RAN_MBS_NOT_SUPPORTED);
    amf_updates(sess, 0, OpenAPI_ho_state_CANCELLED);
    CHECK(has_rules(sess) && sess->ran_mbs_support == SMF_RAN_MBS_NOT_SUPPORTED);

    ogs_pkbuf_free(ngap_build_pdu_session_resource_setup_request_transfer(sess));
    handover_prepared(sess, WITH_MBS, "127.0.0.22", NULL, 0);
    forget_messages();
    amf_updates(sess, 0, OpenAPI_ho_state_COMPLETED);
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);
    CHECK(sess->ran_mbs_support == SMF_RAN_MBS_SUPPORTED);
    CHECK(rules_sent(sess).num_of_remove == 2 && !has_rules(sess) && n1n2.count == 0);
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, NO_MORE_TUNNEL, 0);

    /* and back to a node without MBS */
    ogs_pkbuf_free(ngap_build_pdu_session_resource_setup_request_transfer(sess));
    handover_prepared(sess, WITHOUT_MBS, "127.0.0.21", qfi, 2);
    forget_messages();
    amf_updates(sess, 0, OpenAPI_ho_state_COMPLETED);
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);
    CHECK(rules_sent(sess).num_of_create == 2 && has_rules(sess));

    remove_pdu_session(sess);
    end();
}

/* What the AMF sends to the state machine of the PDU session */
static void amf_relays(smf_sess_t *sess, OpenAPI_n2_sm_info_type_e type, ogs_pkbuf_t *n2)
{
    smf_event_t e;

    memset(&e, 0, sizeof(e));
    e.h.id = SMF_EVT_NGAP_MESSAGE;
    e.h.sbi.data = OGS_UINT_TO_POINTER(stream.common.id);
    e.sess_id = sess->id;
    e.pkbuf = n2;
    e.ngap.type = type;
    ogs_fsm_dispatch(&sess->sm, &e);
    ogs_pkbuf_free(n2);
}

static ogs_pkbuf_t *allocation_unsuccessful(long cause)
{
    NGAP_HandoverResourceAllocationUnsuccessfulTransfer_t message;

    memset(&message, 0, sizeof(message));
    message.cause = CALLOC(1, sizeof(*message.cause));
    message.cause->present = NGAP_Cause_PR_radioNetwork;
    message.cause->choice.radioNetwork = cause;
    return ogs_asn_encode(&asn_DEF_NGAP_HandoverResourceAllocationUnsuccessfulTransfer, &message);
}

/* TS 29.502 V19.8.0 clause 5.2.2.3.4.2 step 4b and clause 5.2.2.3.4.3: the target node refuses the PDU session, which goes on
 * where it was, and is deactivated when the UE leaves with the others */
static void test_n2_handover_refused_for_the_pdu_session(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    NGAP_HandoverPreparationUnsuccessfulTransfer_t transfer;
    OpenAPI_sm_context_update_data_t data;
    ogs_sbi_message_t message;
    n4_message_t *sent = NULL;
    uint8_t qfi[2];
    ogs_pkbuf_t *garbage = NULL;

    joined_without_mbs_in_ran(sess, mbs_sess, qfi, NEW_TUNNEL);
    sess->sm.state = (ogs_fsm_handler_t)smf_gsm_state_operational;
    ogs_pkbuf_free(ngap_build_pdu_session_resource_setup_request_transfer(sess));

    forget_messages();
    amf_relays(sess, OpenAPI_n2_sm_info_type_HANDOVER_RES_ALLOC_FAIL,
            allocation_unsuccessful(NGAP_CauseRadioNetwork_no_radio_resources_available_in_target_cell));
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_FORBIDDEN && answer.n2);
    CHECK(answer.cause == OGS_SBI_APP_ERRNO_HANDOVER_RESOURCE_ALLOCATION_FAILURE);
    if (answer.n2 && ogs_asn_decode(&asn_DEF_NGAP_HandoverPreparationUnsuccessfulTransfer, &transfer, sizeof(transfer),
                answer.n2) == OGS_OK) {
        CHECK(transfer.cause && transfer.cause->present == NGAP_Cause_PR_radioNetwork && transfer.cause->choice.radioNetwork ==
                NGAP_CauseRadioNetwork_no_radio_resources_available_in_target_cell);
        ogs_asn_free(&asn_DEF_NGAP_HandoverPreparationUnsuccessfulTransfer, &transfer);
    }
    CHECK(num_of_n4 == 0 && has_rules(sess) && sess->up_cnx_state == OpenAPI_up_cnx_state_ACTIVATED);
    CHECK(OGS_FSM_CHECK(&sess->sm, smf_gsm_state_operational));

    forget_messages();
    memset(&data, 0, sizeof(data));
    memset(&message, 0, sizeof(message));
    data.cause = OpenAPI_cause_HO_FAILURE;
    message.SmContextUpdateData = &data;
    CHECK(smf_nsmf_handle_update_sm_context(sess, STREAM, &message));
    sent = last_n4(upf, sess->upf_n4_seid);
    CHECK(sent && sent->message->pfcp_session_modification_request.update_far[0].apply_action.u16 ==
            (OGS_PFCP_APPLY_ACTION_BUFF|OGS_PFCP_APPLY_ACTION_NOCP));
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_OK);
    CHECK(sess->up_cnx_state == OpenAPI_up_cnx_state_DEACTIVATED);

    /* one that is not of a handover, and one that cannot be read, get an answer too */
    forget_messages();
    amf_relays(sess, OpenAPI_n2_sm_info_type_SECONDARY_RAT_USAGE,
            allocation_unsuccessful(NGAP_CauseRadioNetwork_unspecified));
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_FORBIDDEN);
    garbage = ogs_pkbuf_alloc(NULL, 1);
    ogs_pkbuf_put_u8(garbage, 0xff);
    forget_messages();
    amf_relays(sess, OpenAPI_n2_sm_info_type_HANDOVER_RES_ALLOC_FAIL, garbage);
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);

    remove_pdu_session(sess);
    end();
}

/* The AMF relays the 5GSM message of the UE, or N2 SM information of \p type; \p sess_id may be of a PDU session that is gone */
static void smf_gets(ogs_pool_id_t sess_id, const char *n1, OpenAPI_n2_sm_info_type_e type)
{
    static ogs_fsm_t fsm;
    smf_event_t e;

    memset(&e, 0, sizeof(e));
    e.h.id = n1 ? SMF_EVT_5GSM_MESSAGE : SMF_EVT_NGAP_MESSAGE;
    e.h.sbi.data = OGS_UINT_TO_POINTER(stream.common.id);
    e.sess_id = sess_id;
    e.ngap.type = type;
    e.pkbuf = ogs_pkbuf_alloc(NULL, OGS_MAX_SDU_LEN);
    if (n1)
        ogs_pkbuf_put_data(e.pkbuf, n1, strlen(n1));
    smf_state_operational(&fsm, &e);
}

/* A request of the AMF or of the V-SMF to the PDU session */
static void session_gets(smf_sess_t *sess, const char *resource, const char *operation, OpenAPI_hsmf_update_data_t *data)
{
    ogs_sbi_message_t message;
    smf_event_t e;

    memset(&message, 0, sizeof(message));
    message.h.service.name = OpenAPI_service_name_ToString(OpenAPI_service_name_nsmf_pdusession);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)resource;
    message.h.resource.component[1] = (char *)"1";
    message.h.resource.component[2] = (char *)operation;
    message.HsmfUpdateData = data;
    memset(&e, 0, sizeof(e));
    e.h.id = OGS_EVENT_SBI_SERVER;
    e.h.sbi.data = OGS_UINT_TO_POINTER(stream.common.id);
    e.h.sbi.message = &message;
    e.sess_id = sess->id;
    forget_messages();
    ogs_fsm_dispatch(&sess->sm, &e);
}

#define RELEASE_COMPLETE "\x2e\x05\x01\xd4"
#define CUT_SHORT "\x2e\x05"

/* Every request gets its answer, also in the states that have no use for it. TS 29.502 V19.8.0 clause 5.2.2.3.1: “On failure or
 * redirection, one of the HTTP status codes listed in Table 6.1.3.3.4.2.2-2 shall be returned.” */
static void test_requests_that_are_not_handled(void)
{
    static const ogs_fsm_handler_t busy[] = {
        (ogs_fsm_handler_t)smf_gsm_state_wait_5gc_sm_policy_association,
        (ogs_fsm_handler_t)smf_gsm_state_wait_pfcp_establishment,
        (ogs_fsm_handler_t)smf_gsm_state_wait_pfcp_deletion,
    };
    smf_sess_t *sess = pdu_session(1);
    OpenAPI_hsmf_update_data_t data;
    ogs_pool_id_t sess_id = sess->id;
    int i;

    sess->sm.state = (ogs_fsm_handler_t)smf_gsm_state_wait_5gc_n1_n2_release;
    forget_messages();
    smf_gets(sess_id, NULL, OpenAPI_n2_sm_info_type_SECONDARY_RAT_USAGE);
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_FORBIDDEN && answer.cause == OGS_SBI_APP_ERRNO_N2_SM_ERRNO);

    for (i = 0; i < OGS_ARRAY_SIZE(busy); i++) {
        sess->sm.state = busy[i];
        session_gets(sess, OGS_SBI_RESOURCE_NAME_SM_CONTEXTS, OGS_SBI_RESOURCE_NAME_RELEASE, NULL);
        CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
        CHECK(sess->sm.state == busy[i]);
    }

    /* what came before the release, and is taken after it began */
    sess->sm.state = (ogs_fsm_handler_t)smf_gsm_state_5gc_session_will_deregister;
    forget_messages();
    smf_gets(sess_id, RELEASE_COMPLETE, 0);
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_FORBIDDEN && answer.cause == OGS_SBI_APP_ERRNO_N1_SM_ERRNO);
    sess->sm.state = (ogs_fsm_handler_t)smf_gsm_state_wait_pfcp_deletion;
    forget_messages();
    smf_gets(sess_id, NULL, OpenAPI_n2_sm_info_type_PDU_RES_MOD_RSP);
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_FORBIDDEN && answer.cause == OGS_SBI_APP_ERRNO_N2_SM_ERRNO);

    sess->sm.state = (ogs_fsm_handler_t)smf_gsm_state_operational;
    forget_messages();
    smf_gets(sess_id, CUT_SHORT, 0);
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_FORBIDDEN && answer.cause == OGS_SBI_APP_ERRNO_N1_SM_ERRNO);

    /* the V-SMF asks for something that the H-SMF does not do */
    memset(&data, 0, sizeof(data));
    data.request_indication = OpenAPI_request_indication_NW_REQ_PDU_SES_AUTH;
    session_gets(sess, OGS_SBI_RESOURCE_NAME_PDU_SESSIONS, OGS_SBI_RESOURCE_NAME_MODIFY, &data);
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);

    remove_pdu_session(sess);
    forget_messages();
    smf_gets(sess_id, RELEASE_COMPLETE, 0);
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND && answer.cause == OGS_SBI_APP_ERRNO_CONTEXT_NOT_FOUND);
    forget_messages();
    smf_gets(sess_id, NULL, OpenAPI_n2_sm_info_type_PDU_RES_MOD_RSP);
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND && answer.cause == OGS_SBI_APP_ERRNO_CONTEXT_NOT_FOUND);

    /* the state that rejects the establishment ends then */
    sess = pdu_session(1);
    sess_id = sess->id;
    sess->sm.state = (ogs_fsm_handler_t)smf_gsm_state_5gc_n1_n2_reject;
    session_gets(sess, OGS_SBI_RESOURCE_NAME_SM_CONTEXTS, OGS_SBI_RESOURCE_NAME_RELEASE, NULL);
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
    CHECK(smf_sess_find_by_id(sess_id) == NULL);
    end();
}

static void handover_required(smf_sess_t *sess)
{
    NGAP_HandoverRequiredTransfer_t message;
    ogs_pkbuf_t *n2 = NULL;

    memset(&message, 0, sizeof(message));
    n2 = ogs_asn_encode(&asn_DEF_NGAP_HandoverRequiredTransfer, &message);
    CHECK(ngap_handle_handover_required_transfer(sess, STREAM, n2) == OGS_OK);
    ogs_pkbuf_free(n2);
}

/* Whether the answer has a Handover Command Transfer without a tunnel for the data forwarding */
static bool command_without_forwarding(void)
{
    NGAP_HandoverCommandTransfer_t transfer;
    bool without = false;

    if (answer.count != 1 || answer.status != OGS_SBI_HTTP_STATUS_OK || !answer.n2)
        return false;
    if (ogs_asn_decode(&asn_DEF_NGAP_HandoverCommandTransfer, &transfer, sizeof(transfer), answer.n2) == OGS_OK)
        without = !transfer.dLForwardingUP_TNLInformation;
    ogs_asn_free(&asn_DEF_NGAP_HandoverCommandTransfer, &transfer);
    return without;
}

/* A PDU session that has not the PDRs of the indirect data forwarding is handed over without it */
static void test_indirect_data_forwarding_without_pdrs(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_bearer_t *qos_flow = smf_default_bearer_in_sess(sess), *other = smf_qos_flow_add(sess);

    other->qos.index = 5;
    other->qos.arp.priority_level = 1;
    /* one is left, and there are two QoS flows */
    while (ogs_pool_avail(&sess->pfcp.pdr_id_pool) > 1)
        ogs_pfcp_pdr_associate_far(ogs_pfcp_pdr_add(&sess->pfcp), qos_flow->dl_far);

    forwarding_to = "127.0.0.22";
    handover_required(sess);
    forget_messages();
    handover_prepared(sess, WITH_MBS, "127.0.0.22", NULL, 0);
    CHECK(command_without_forwarding() && num_of_n4 == 0);
    CHECK(ogs_pool_avail(&sess->pfcp.pdr_id_pool) == 1 && !smf_sess_have_indirect_data_forwarding(sess));
    forwarding_to = NULL;

    remove_pdu_session(sess);
    end();
}

/* The target of a handover asks for data forwarding, and that of the next one does not */
static void test_data_forwarding_is_of_one_handover(void)
{
    smf_sess_t *sess = pdu_session(1);

    forwarding_to = "127.0.0.22";
    handover_required(sess);
    forget_messages();
    handover_prepared(sess, WITH_MBS, "127.0.0.22", NULL, 0);
    CHECK(answer.count == 0 && num_of_n4 == 1 && smf_sess_have_indirect_data_forwarding(sess));
    forwarding_to = NULL;

    handover_required(sess);
    forget_messages();
    handover_prepared(sess, WITH_MBS, "127.0.0.23", NULL, 0);
    CHECK(command_without_forwarding() && num_of_n4 == 0);

    remove_pdu_session(sess);
    end();
}

/* The UPF of an EPC session gives its S5-U address: an IPv6 one that the bearer had is freed, whatever comes instead of it */
static void test_s5u_address_replaced(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_bearer_t *bearer = smf_default_bearer_in_sess(sess);
    ogs_pfcp_xact_t *xact = ogs_pfcp_xact_local_create(upf, NULL, NULL);
    ogs_pfcp_session_establishment_response_t rsp;
    ogs_pfcp_session_modification_response_t modification;
    ogs_pfcp_f_seid_t f_seid;
    ogs_pfcp_f_teid_t f_teid;
    size_t blocks[3];
    int i;

    memset(&rsp, 0, sizeof(rsp));
    memset(&f_seid, 0, sizeof(f_seid));
    memset(&f_teid, 0, sizeof(f_teid));
    f_teid.ipv6 = 1;
    f_teid.teid = htobe32(0x11);
    f_teid.addr6[0] = 0x20;
    rsp.cause.presence = 1;
    rsp.cause.u8 = OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
    rsp.up_f_seid.presence = 1;
    rsp.up_f_seid.data = &f_seid;
    rsp.up_f_seid.len = 13;
    rsp.created_pdr[0].presence = 1;
    rsp.created_pdr[0].pdr_id.presence = 1;
    rsp.created_pdr[0].pdr_id.u16 = bearer->ul_pdr->id;
    rsp.created_pdr[0].local_f_teid.presence = 1;
    rsp.created_pdr[0].local_f_teid.data = &f_teid;
    rsp.created_pdr[0].local_f_teid.len = 21;

    memset(&modification, 0, sizeof(modification));
    modification.cause = rsp.cause;
    modification.created_pdr[0] = rsp.created_pdr[0];
    xact->modify_flags = OGS_PFCP_MODIFY_URR;
    xact->data = OGS_UINT_TO_POINTER(bearer->id);

    for (i = 0; i < 3; i++) {
        CHECK(smf_epc_n4_handle_session_establishment_response(sess, xact, &rsp) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
        CHECK(!bearer->pgw_s5u_addr && bearer->pgw_s5u_addr6 && bearer->pgw_s5u_teid == 0x11);

        ogs_list_init(&xact->pdr_to_create_list);
        ogs_list_add(&xact->pdr_to_create_list, &bearer->ul_pdr->to_create_node);
        smf_epc_n4_handle_session_modification_response(sess, xact, NULL, &modification);
        CHECK(!bearer->pgw_s5u_addr && bearer->pgw_s5u_addr6);
        blocks[i] = talloc_total_blocks(__ogs_talloc_core);
    }
    CHECK(blocks[2] == blocks[1]);

    remove_pdu_session(sess);
    end();
}

/* === The join with the establishment, and before the start ============ */

static void forget_subscription_data(smf_sess_t *sess)
{
    smf_ue_t *smf_ue = smf_ue_find_by_id(sess->smf_ue_id);

    OpenAPI_mbs_subscription_data_free(smf_ue->mbs_subscription_data);
    smf_ue->mbs_subscription_data = NULL;
    smf_ue->mbs_subscription_data_valid = false;
}

static void udm_gives_subscription_data(smf_sess_t *sess)
{
    ogs_sbi_message_t message;
    cJSON *item = cJSON_Parse("{\"mbsAllowed\":true,\"mbsSessionIdList\":["
            "{\"tmgi\":{\"mbsServiceId\":\"" SERVICE_ID "\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}]}");

    memset(&message, 0, sizeof(message));
    message.res_status = OGS_SBI_HTTP_STATUS_OK;
    message.MbsSubscriptionData = OpenAPI_mbs_subscription_data_parseFromJSON(item);
    ogs_assert(message.MbsSubscriptionData);
    cJSON_Delete(item);
    CHECK(smf_nudm_sdm_handle_mbs_data(sess, &message) == true);
    OpenAPI_mbs_subscription_data_free(message.MbsSubscriptionData);
    gsm_mbs_subscription_data_settled(sess);
}

/* A PDU session whose PDU SESSION ESTABLISHMENT REQUEST has the Requested MBS container \p container, established at the UPF */
static smf_sess_t *establishing(int n, uint8_t *container, int length)
{
    ogs_nas_5gs_pdu_session_establishment_request_t request;
    smf_sess_t *sess = pdu_session(n);

    forget_subscription_data(sess);
    sess->pti = PTI;
    sess->up_cnx_state = OpenAPI_up_cnx_state_NULL;
    sess->session.ambr.downlink = sess->session.ambr.uplink = 1000000000;
    sess->session.ssc_mode = 1;
    OGS_FSM_TRAN(&sess->sm, smf_gsm_state_operational);
    memset(&request, 0, sizeof(request));
    if (container) {
        request.presencemask = OGS_NAS_5GS_PDU_SESSION_ESTABLISHMENT_REQUEST_REQUESTED_MBS_CONTAINER_PRESENT;
        request.requested_mbs_container.length = length;
        request.requested_mbs_container.buffer = container;
    }
    forget_messages();
    CHECK(gsm_handle_pdu_session_establishment_request(sess, STREAM, &request) == OGS_OK);
    CHECK(udm.count == 2 && udm.mbs_data == 1);
    CHECK(gsm_send_pdu_session_establishment_accept(sess) == true);
    return sess;
}

/* TS 24.501 V19.8.0 clause 6.4.1.3: “shall include the TMGI for multicast MBS session IDs that the UE is not allowed to join, if any, in the Received MBS container IE, shall set the MBS decision to "MBS join is rejected" for each of those Received MBS information”
 *
 * The ACCEPT waits for the UDM; the NG-RAN gets the MBS session with the set up of the PDU session, and nothing more before it
 * answers. */
static void test_join_with_the_establishment(void)
{
    static const uint8_t received[] = {
        0x02, 0x00, 0x06, 0x00, 0xab, 0xcd, 0x00, 0xf1, 0x10,       /* accepted */
        0x43, 0x00, 0x06, 0x00, 0xab, 0xce, 0x00, 0xf1, 0x10,       /* rejected: not authorized */
        0xa3, 0x00, 0x06, 0x00, 0xab, 0xcf, 0x00, 0xf1, 0x10,       /* rejected: session context not found */
    };
    uint8_t container[4 * TMGI_ENTRY_LEN], qfi[2];
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    smf_sess_t *sess = NULL;
    n1_content_t n1;
    n2_content_t n2;

    mbs_session(OTHER_SERVICE_ID);
    put_tmgi_entry(container, JOIN, SERVICE_ID);
    put_tmgi_entry(container + TMGI_ENTRY_LEN, JOIN, OTHER_SERVICE_ID);
    put_tmgi_entry(container + 2 * TMGI_ENTRY_LEN, JOIN, "00ABCF");
    put_tmgi_entry(container + 3 * TMGI_ENTRY_LEN, LEAVE, SERVICE_ID);
    sess = establishing(1, container, sizeof(container));
    CHECK(n1n2.count == 0);
    CHECK(!smf_mbs_sess_has_joined_ue(mbs_sess, sess->id));

    udm_gives_subscription_data(sess);
    CHECK(n1n2.count == 1);
    n1 = read_n1(n1n2.n1);
    CHECK(n1.decoded && n1.pti == PTI && n1.qos_rules && n1.num == 3);
    CHECK(n1.description[0].identifier == default_qfi(sess));
    CHECK(n1.container_length == sizeof(received) && !memcmp(n1.container, received, sizeof(received)));
    n2 = read_n2_setup(n1n2.n2);
    CHECK(n2.decoded && n2.mbs_sessions == 1 && n2.added.num == 3 && n2.mapping.num == 2);
    CHECK(smf_mbs_sess_has_joined_ue(mbs_sess, sess->id));
    qfi[0] = associated_qfi(sess, mbs_sess, 1);
    qfi[1] = associated_qfi(sess, mbs_sess, 2);
    CHECK(n1.description[1].identifier == qfi[0] && n1.description[2].identifier == qfi[1]);

    /* a change before the NG-RAN answers waits for it */
    smf_mbs_individual_session_changed(mbs_sess);
    CHECK(n1n2.count == 1 && num_of_n4 == 0);

    ran_sets_up(sess, WITHOUT_MBS, "127.0.0.21", qfi, 2);
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, NO_MORE_TUNNEL, 0);
    CHECK(rules_sent(sess).num_of_create == 2 && has_rules(sess));
    CHECK(n1n2.count == 1);

    remove_pdu_session(sess);
    end();
}

/* Without a Requested MBS container nothing waits, nor is there an answer to one; without the UDM the join is rejected, not the PDU
 * session; and a PDU session in release gets nothing */
static void test_establishment_without_the_subscription_data(void)
{
    static const uint8_t rejected[] = { 0x43, 0x00, 0x06, 0x00, 0xab, 0xcd, 0x00, 0xf1, 0x10 };
    uint8_t container[TMGI_ENTRY_LEN];
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    smf_sess_t *sess = establishing(1, NULL, 0);
    n1_content_t n1 = read_n1(n1n2.n1);

    CHECK(n1n2.count == 1 && n1.decoded && n1.container_length == 0 && n1.num == 1);
    CHECK(read_n2_setup(n1n2.n2).decoded && read_n2_setup(n1n2.n2).mbs_sessions == 0);
    gsm_mbs_subscription_data_settled(sess);
    CHECK(n1n2.count == 1);
    remove_pdu_session(sess);

    put_tmgi_entry(container, JOIN, SERVICE_ID);
    sess = establishing(2, container, sizeof(container));
    CHECK(n1n2.count == 0);
    gsm_mbs_subscription_data_settled(sess);
    n1 = read_n1(n1n2.n1);
    CHECK(n1n2.count == 1 && n1.container_length == sizeof(rejected) && !memcmp(n1.container, rejected, sizeof(rejected)));
    CHECK(read_n2_setup(n1n2.n2).decoded && read_n2_setup(n1n2.n2).mbs_sessions == 0);
    CHECK(smf_mbs_sess_num_joined_ues(mbs_sess) == 0);
    remove_pdu_session(sess);

    sess = establishing(3, container, sizeof(container));
    OGS_FSM_TRAN(&sess->sm, smf_gsm_state_wait_pfcp_deletion);
    udm_gives_subscription_data(sess);
    CHECK(n1n2.count == 0);
    remove_pdu_session(sess);
    end();
}

/* TS 23.247 V19.3.0 clause 7.2.1.3: “UE join request via PDU Session signalling will fail if NG-RAN rejects the PDU Session Resource setup request (e.g. due to the number of UEs reaching a limit).” */
static void test_establishment_refused_by_the_ran(void)
{
    uint8_t container[TMGI_ENTRY_LEN];
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    smf_sess_t *sess = NULL;

    put_tmgi_entry(container, JOIN, SERVICE_ID);
    sess = establishing(1, container, sizeof(container));
    udm_gives_subscription_data(sess);
    CHECK(smf_mbs_sess_has_joined_ue(mbs_sess, sess->id));
    ran_refuses_setup(sess);
    CHECK(!smf_mbs_sess_has_joined_ue(mbs_sess, sess->id));
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, NO_MORE_TUNNEL, 0);
    CHECK(!smf_mbs_assoc_find(sess, mbs_sess));
    remove_pdu_session(sess);
    end();
}

/* TS 23.247 V19.3.0 clause 7.2.1.3: “If a UE joins prior to the start time of the multicast MBS session, the SMF may accept the join request and indicate to the UE the start time, or it may reject the join request with an appropriate error cause and optionally a back-off timer.” */
static void test_join_before_the_start_time(void)
{
    /* MBS decision 010 with the MBS start time (MTI 01), 2099-12-31 21:59:58 UTC, each octet with its first digit in bits 1 to 4 */
    static const uint8_t with_start_time[] = {
        0x02, 0x02, 0x06, 0x00, 0xab, 0xcd, 0x00, 0xf1, 0x10, 0x99, 0x21, 0x13, 0x12, 0x95, 0x85 };
    /* MBS decision 011 with the cause 011 and the MBS back-off timer (MTI 10): 6 times 10 minutes, 31 times 1 minute and 31 times
     * 10 hours, the most for this timer, of TS 24.008 V19.5.0 clause 10.5.7.4a */
    static const uint8_t with_back_off[] = { 0x63, 0x04, 0x06, 0x00, 0xab, 0xcd, 0x00, 0xf1, 0x10 };
    static const struct {
        int seconds;
        uint8_t timer;
    } back_offs[] = { { 3600, 0x06 }, { 1860, 0xbf }, { 8 * 320 * 3600 - 100, 0x5f }, { 900, 0x9e }, { 60, 0x7e } };
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    n1_content_t n1;
    int i;

    mbs_sess->start_time = ogs_strdup("2099-12-31T23:59:58+02:00");
    requested(sess, JOIN, SERVICE_ID);
    n1 = read_n1(answer.n1);
    CHECK(n1.container_length == sizeof(with_start_time) && !memcmp(n1.container, with_start_time, sizeof(with_start_time)));
    CHECK(smf_mbs_sess_has_joined_ue(mbs_sess, sess->id));
    requested(sess, LEAVE, SERVICE_ID);

    CHECK(smf_mbs_join_ahead_configure("600"));
    for (i = 0; i < OGS_ARRAY_SIZE(back_offs); i++) {
        ogs_free(mbs_sess->start_time);
        mbs_sess->start_time = ogs_sbi_gmtime_string(ogs_time_now() + ogs_time_from_sec(600 + back_offs[i].seconds));
        requested(sess, JOIN, SERVICE_ID);
        n1 = read_n1(answer.n1);
        CHECK(n1.container_length == sizeof(with_back_off) + 1 && !memcmp(n1.container, with_back_off, sizeof(with_back_off)));
        CHECK(n1.container[sizeof(with_back_off)] == back_offs[i].timer);
        CHECK(n1.num == 0 && !answer.n2 && !smf_mbs_sess_has_joined_ue(mbs_sess, sess->id));
    }

    /* not long before the start, and after it */
    ogs_free(mbs_sess->start_time);
    mbs_sess->start_time = ogs_sbi_gmtime_string(ogs_time_now() + ogs_time_from_sec(500));
    requested(sess, JOIN, SERVICE_ID);
    n1 = read_n1(answer.n1);
    CHECK(n1.container_length == sizeof(with_start_time) && n1.container[0] == 0x02 && n1.container[1] == 0x02);
    requested(sess, LEAVE, SERVICE_ID);
    ogs_free(mbs_sess->start_time);
    mbs_sess->start_time = ogs_strdup("2020-01-01T00:00:00Z");
    requested(sess, JOIN, SERVICE_ID);
    n1 = read_n1(answer.n1);
    CHECK(n1.container_length == 9 && n1.container[0] == 0x02 && n1.container[1] == 0x00);

    CHECK(smf_mbs_join_ahead_configure("0"));
    CHECK(!smf_mbs_join_ahead_configure("-1"));
    CHECK(!smf_mbs_join_ahead_configure("2592001"));
    CHECK(!smf_mbs_join_ahead_configure("10m"));
    CHECK(!smf_mbs_join_ahead_configure(NULL));
    smf_self()->has_mbs_join_ahead = false;

    remove_pdu_session(sess);
    end();
}

/* === The MBS assistance information =================================== */

/* TS 23.247 V19.3.0 clause 6.17: “Per the MBS session that the UE joined, the related "MBS assistance information for the MBS session" is provided to NG-RAN by the SMF if the MBS assistance information is available in the SMF and the MBS session that the UE joined is included in the MBS assistance information.” */
static void test_mbs_assistance_information(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_ue_t *smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID), *other = mbs_session(OTHER_SERVICE_ID);
    cJSON *item = cJSON_Parse("{\"mbsAllowed\":true,"
            "\"mbsSessionIdList\":[{\"tmgi\":{\"mbsServiceId\":\"" SERVICE_ID "\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}},"
            "{\"tmgi\":{\"mbsServiceId\":\"" OTHER_SERVICE_ID "\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}],"
            "\"ueMbsAssistanceInfo\":[{\"tmgi\":{\"mbsServiceId\":\"" SERVICE_ID "\","
            "\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}]}");
    ogs_pkbuf_t *setup = NULL;
    n2_content_t n2;
    uint8_t qfi[4];

    ogs_assert(item);
    OpenAPI_mbs_subscription_data_free(smf_ue->mbs_subscription_data);
    smf_ue->mbs_subscription_data = OpenAPI_mbs_subscription_data_parseFromJSON(item);
    ogs_assert(smf_ue->mbs_subscription_data);
    cJSON_Delete(item);

    requested(sess, JOIN, SERVICE_ID);
    n2 = read_n2_modify(answer.n2);
    CHECK(n2.mbs_sessions == 1 && n2.assistance_info == 1);
    qfi[0] = associated_qfi(sess, mbs_sess, 1);
    qfi[1] = associated_qfi(sess, mbs_sess, 2);
    ran_modifies(sess, WITH_MBS, qfi, 2, NULL, 0);
    requested(sess, JOIN, OTHER_SERVICE_ID);
    n2 = read_n2_modify(answer.n2);
    CHECK(n2.mbs_sessions == 1 && n2.assistance_info == 0);
    qfi[2] = associated_qfi(sess, other, 1);
    qfi[3] = associated_qfi(sess, other, 2);
    ran_modifies(sess, WITH_MBS, qfi + 2, 2, NULL, 0);
    setup = ngap_build_pdu_session_resource_setup_request_transfer(sess);
    n2 = read_n2_setup(setup);
    ogs_pkbuf_free(setup);
    CHECK(n2.mbs_sessions == 2 && n2.assistance_info == 1);

    /* the source of an Xn handover without reception in RRC_INACTIVE does not give it to the target with it */
    forget_messages();
    path_switched(sess, WITH_MBS_IN_RRC_INACTIVE, "127.0.0.22", NULL, 0);
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);
    CHECK(n1n2.count == 1 && !n1n2.n1);
    n2 = read_n2_modify(n1n2.n2);
    CHECK(n2.mbs_sessions == 1 && n2.assistance_info == 1 && n2.added.num == 0);
    ran_modifies(sess, WITH_MBS_IN_RRC_INACTIVE, NULL, 0, NULL, 0);
    path_switched(sess, WITH_MBS_IN_RRC_INACTIVE, "127.0.0.23", NULL, 0);
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);
    path_switched(sess, WITH_MBS, "127.0.0.22", NULL, 0);
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);
    CHECK(n1n2.count == 1);

    remove_pdu_session(sess);
    end();
}

#define TMGI_OF(__SERVICE_ID) \
    "{\"tmgi\":{\"mbsServiceId\":\"" __SERVICE_ID "\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}"

/* A Nudm_SDM_Notification about the MBS subscription data of the UE of pdu_session(1) */
static void udm_notifies(const char *changes)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    ogs_sbi_message_t message;

    ogs_assert(request);
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_POST);
    request->h.uri = ogs_strdup("/nsmf-callback/v1/sdmsubscription-notify/imsi-001011234567801/5mbs-data");
    ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    request->http.content = ogs_msprintf("{\"notifyItems\":[{\"resourceId\":\"/imsi-001011234567801/5mbs-data\",\"changes\":[%s]}],"
            "\"subscriptionId\":\"7\"}", changes);
    request->http.content_length = strlen(request->http.content);
    CHECK(ogs_sbi_parse_request(&message, request) == OGS_OK);
    forget_messages();
    CHECK(smf_nsmf_callback_sdm_data_change_notify_status(&message) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    ogs_sbi_message_free(&message);
    ogs_sbi_request_free(request);
}

/* TS 23.247 V19.3.0 clause 7.2.9: the MBS assistance information that becomes available after the join.
 *
 * TS 29.503 V19.7.0 clause 5.2.2.5.2: “When the notification in the POST request body includes one or more arrays, the UDM shall use the complete replacement representation of the arrays, see TS 29.501 [5], Annex E.” */
static void test_mbs_assistance_information_that_comes_after_the_join(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_ue_t *smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID), *other = mbs_session(OTHER_SERVICE_ID);
    uint8_t qfi[4];
    n2_content_t n2;

    smf_ue->mbs_data_subscription.id = ogs_strdup("7");
    requested(sess, JOIN, SERVICE_ID);
    qfi[0] = associated_qfi(sess, mbs_sess, 1);
    qfi[1] = associated_qfi(sess, mbs_sess, 2);
    ran_modifies(sess, WITH_MBS_IN_RRC_INACTIVE, qfi, 2, NULL, 0);
    requested(sess, JOIN, OTHER_SERVICE_ID);
    qfi[2] = associated_qfi(sess, other, 1);
    qfi[3] = associated_qfi(sess, other, 2);
    ran_modifies(sess, WITH_MBS_IN_RRC_INACTIVE, qfi + 2, 2, NULL, 0);

    udm_notifies("{\"op\":\"ADD\",\"path\":\"/ueMbsAssistanceInfo\",\"newValue\":[" TMGI_OF(SERVICE_ID) "]}");
    CHECK(n1n2.count == 1 && !n1n2.n1);
    n2 = read_n2_modify(n1n2.n2);
    CHECK(n2.mbs_sessions == 1 && n2.assistance_info == 1 && n2.added.num == 0);

    /* one more in the complete array: only that one is told */
    udm_notifies("{\"op\":\"REPLACE\",\"path\":\"/ueMbsAssistanceInfo\",\"newValue\":["
            TMGI_OF(SERVICE_ID) "," TMGI_OF(OTHER_SERVICE_ID) "]}");
    CHECK(n1n2.count == 1 && !n1n2.n1);
    n2 = read_n2_modify(n1n2.n2);
    CHECK(n2.mbs_sessions == 1 && n2.assistance_info == 1);

    /* a change of something else, and the end of the information */
    udm_notifies("{\"op\":\"REPLACE\",\"path\":\"/mbsSessionIdList\",\"newValue\":["
            TMGI_OF(OTHER_SERVICE_ID) "," TMGI_OF(SERVICE_ID) "]}");
    CHECK(n1n2.count == 0 && smf_mbs_sess_has_joined_ue(mbs_sess, sess->id));
    udm_notifies("{\"op\":\"REMOVE\",\"path\":\"/ueMbsAssistanceInfo\",\"origValue\":["
            TMGI_OF(SERVICE_ID) "," TMGI_OF(OTHER_SERVICE_ID) "]}");
    CHECK(n1n2.count == 0);

    /* a node without reception in RRC_INACTIVE ignores it */
    path_switched(sess, WITH_MBS, "127.0.0.22", NULL, 0);
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);
    udm_notifies("{\"op\":\"ADD\",\"path\":\"/ueMbsAssistanceInfo\",\"newValue\":[" TMGI_OF(SERVICE_ID) "]}");
    CHECK(n1n2.count == 0);

    /* the complete array of the MBS sessions without one that the UE joined */
    udm_notifies("{\"op\":\"REPLACE\",\"path\":\"/mbsSessionIdList\",\"newValue\":[" TMGI_OF(OTHER_SERVICE_ID) "]}");
    CHECK(!smf_mbs_sess_has_joined_ue(mbs_sess, sess->id) && smf_mbs_sess_has_joined_ue(other, sess->id));
    CHECK(n1n2.count == 1 && read_n2_modify(n1n2.n2).released_mbs_sessions == 1);

    remove_pdu_session(sess);
    end();
}

/* === Security ========================================================= */

static OpenAPI_mbs_security_context_t *security_context_of(const char *key_list)
{
    char *json = ogs_msprintf("{\"keyList\":{%s}}", key_list);
    cJSON *item = cJSON_Parse(json);
    OpenAPI_mbs_security_context_t *context = NULL;

    ogs_assert(item);
    context = OpenAPI_mbs_security_context_parseFromJSON(item);
    ogs_assert(context);
    cJSON_Delete(item);
    ogs_free(json);
    return context;
}

/* Key domain ID 00 f1 10, MSK ID 01 02 03 04 and an MSK of 16 octets 5a; then the MSK ID 01 02 03 05 */
#define FIRST_MSK "\"1\":{\"keyDomainId\":\"APEQ\",\"mskId\":\"AQIDBA==\",\"msk\":\"WlpaWlpaWlpaWlpaWlpaWg==\"," \
    "\"mtkId\":\"AAE=\",\"mtk\":\"WlpaWlpaWlpaWlpaWlpaWg==\"}"
#define SECOND_MSK "\"2\":{\"keyDomainId\":\"APEQ\",\"mskId\":\"AQIDBQ==\",\"msk\":\"WlpaWlpaWlpaWlpaWlpaWg==\"}"

/* TS 24.501 V19.8.0 clause 6.3.2.2: “If the SMF wants to update the MBS security information of an multicast MBS session that the UE has joined, the SMF shall include the corresponding multicast MBS session ID and the MBS security container in the Received MBS container IE in the PDU SESSION MODIFICATION COMMAND message, and shall set the MBS Decision to "MBS security information update" in the Received MBS information.” */
static void test_keys_go_to_the_ues_that_joined(void)
{
    static const uint8_t accepted[] = { 0x02, 0x08, 0x06, 0x00, 0xab, 0xcd, 0x00, 0xf1, 0x10,
        1, 0x00, 0x00, 0xf1, 0x10, 0x01, 0x02, 0x03, 0x04,
        0x5a, 0x5a, 0x5a, 0x5a, 0x5a, 0x5a, 0x5a, 0x5a, 0x5a, 0x5a, 0x5a, 0x5a, 0x5a, 0x5a, 0x5a, 0x5a };
    smf_sess_t *sess = pdu_session(1), *idle = pdu_session(2), *other = pdu_session(3);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    OpenAPI_mbs_security_context_t *context = NULL;
    n1_content_t n1;

    requested(other, JOIN, SERVICE_ID);
    n1 = read_n1(answer.n1);
    CHECK(n1.container_length == 9 && n1.container[1] == 0);
    requested(other, LEAVE, SERVICE_ID);

    mbs_sess->mbs_security_context = security_context_of(FIRST_MSK);
    requested(sess, JOIN, SERVICE_ID);
    n1 = read_n1(answer.n1);
    CHECK(n1.container_length == sizeof(accepted) && !memcmp(n1.container, accepted, sizeof(accepted)));
    requested(idle, JOIN, SERVICE_ID);
    idle->up_cnx_state = OpenAPI_up_cnx_state_DEACTIVATED;

    /* the two UEs that joined, and no other; the NG-RAN has nothing to do */
    context = security_context_of(FIRST_MSK "," SECOND_MSK);
    forget_messages();
    CHECK(smf_mbs_sess_set_security_context(mbs_sess, context));
    CHECK(!smf_mbs_sess_set_security_context(mbs_sess, context));
    OpenAPI_mbs_security_context_free(context);
    CHECK(n1n2.count == 2 && !n1n2.n2);
    n1 = read_n1(n1n2.n1);
    CHECK(n1.decoded && n1.pti == 0 && n1.container_length == 9 + 1 + 2 * 24);
    CHECK(n1.container[0] == 0x05 && n1.container[1] == 0x08 && n1.container[9] == 2);
    CHECK(!memcmp(n1.container + 10, accepted + 10, 24));
    CHECK(n1.container[10 + 24 + 7] == 0x05);

    /* the keys do not go with a leave; a context without an MSK gives nothing */
    requested(sess, LEAVE, SERVICE_ID);
    CHECK(read_n1(answer.n1).container_length == 9);
    OpenAPI_mbs_security_context_free(mbs_sess->mbs_security_context);
    mbs_sess->mbs_security_context = security_context_of(
            "\"1\":{\"keyDomainId\":\"APEQ\",\"mskId\":\"AQIDBA==\"},"
            "\"2\":{\"keyDomainId\":\"APEQ\",\"mskId\":\"AQIDBA==\",\"msk\":\"Wlpa\"}");
    forget_messages();
    smf_mbs_send_security_context_update(mbs_sess);
    CHECK(n1n2.count == 0);
    requested(sess, JOIN, SERVICE_ID);
    n1 = read_n1(answer.n1);
    CHECK(n1.container_length == 9 && n1.container[1] == 0);

    remove_pdu_session(sess);
    remove_pdu_session(idle);
    remove_pdu_session(other);
    end();
}

/* === The MBS service area ============================================= */

#define CELL_1 "000000011"
#define CELL_2 "000000022"
#define CELL_3 "000000033"
#define SUBSCRIPTION_URI "http://127.0.0.5:7777/namf-evts/v1/subscriptions/1"

static ogs_mbs_service_area_t *area_of(const char *cell)
{
    ogs_mbs_service_area_t *area = ogs_calloc(1, sizeof(*area));
    ogs_ncgi_tai_t *ncgi_tai = ogs_calloc(1, sizeof(*ncgi_tai));
    ogs_ncgi_t *ncgi = ogs_calloc(1, sizeof(*ncgi));

    ogs_assert(area && ncgi_tai && ncgi);
    ogs_plmn_id_build(&ncgi->plmn_id, 1, 1, 2);
    ncgi->nr_cell_id = ogs_strdup(cell);
    ogs_plmn_id_build(&ncgi_tai->tai.plmn_id, 1, 1, 2);
    ncgi_tai->tai.tac = ogs_strdup("000001");
    ogs_list_add(&ncgi_tai->cell_list, ncgi);
    area->ncgi_tai_list = ogs_calloc(1, sizeof(*area->ncgi_tai_list));
    ogs_assert(area->ncgi_tai_list);
    ogs_list_add(area->ncgi_tai_list, ncgi_tai);
    return area;
}

/* The User Location Information that the AMF gives with the PDU session */
static void located(smf_sess_t *sess, const char *cell)
{
    OpenAPI_plmn_id_t plmn_id = { (char *)"001", (char *)"01" };
    OpenAPI_tai_t tai;
    OpenAPI_ncgi_t ncgi;
    OpenAPI_nr_location_t location;

    memset(&tai, 0, sizeof(tai));
    memset(&ncgi, 0, sizeof(ncgi));
    memset(&location, 0, sizeof(location));
    tai.plmn_id = ncgi.plmn_id = &plmn_id;
    tai.tac = (char *)"000001";
    ncgi.nr_cell_id = (char *)cell;
    location.tai = &tai;
    location.ncgi = &ncgi;
    smf_sess_set_location(sess, &location);
}

/* The AMF takes the last subscription. \p presence is that of each area, "" for no immediate report, NULL for a refusal. */
static void amf_answers_subscription(smf_sess_t *sess, int state, const char *presence[], int num, const char *expiry)
{
    char body[2048] = "{\"subscription\":{\"eventList\":[{\"type\":\"PRESENCE_IN_AOI_REPORT\"}],\"eventNotifyUri\":\"/\","
        "\"notifyCorrelationId\":\"1\",\"nfId\":\"a8b1c2d3-0000-4000-8000-000000000001\",\"options\":{\"trigger\":\"CONTINUOUS\"";
    ogs_sbi_message_t message;
    cJSON *item = NULL;
    int i;

    if (expiry)
        sprintf(body + strlen(body), ",\"expiry\":\"%s\"", expiry);
    strcat(body, "}},\"subscriptionId\":\"" SUBSCRIPTION_URI "\"");
    for (i = 0; i < num; i++)
        sprintf(body + strlen(body), "%s{\"type\":\"PRESENCE_IN_AOI_REPORT\",\"state\":{\"active\":true},"
                "\"timeStamp\":\"2026-01-01T00:00:00Z\",\"refId\":%d,\"areaList\":[{\"presenceInfo\":{\"presenceState\":\"%s\"}}]}",
                i ? "," : ",\"reportList\":[", i + 1, presence[i]);
    strcat(body, num ? "]}" : "}");

    memset(&message, 0, sizeof(message));
    message.res_status = OGS_SBI_HTTP_STATUS_CREATED;
    message.http.location = (char *)SUBSCRIPTION_URI;
    item = cJSON_Parse(body);
    ogs_assert(item);
    message.AmfCreatedEventSubscription = OpenAPI_amf_created_event_subscription_parseFromJSON(item);
    ogs_assert(message.AmfCreatedEventSubscription);
    cJSON_Delete(item);
    smf_mbs_location_subscribe_answered(sess, state, &message);
    OpenAPI_amf_created_event_subscription_free(message.AmfCreatedEventSubscription);
}

/* A Namf_EventExposure_Notify, as the SMF gets it. \p reports are AmfEventReport, without the mandatory state and time. */
static void amf_notifies(int correlation_id, const char *reports)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    ogs_sbi_message_t message;

    ogs_assert(request);
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_POST);
    request->h.uri = ogs_strdup("/namf-evts/v1/amf-event-notify");
    ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    request->http.content = ogs_msprintf("{\"notifyCorrelationId\":\"%d\",\"reportList\":[%s]}", correlation_id, reports);
    request->http.content_length = strlen(request->http.content);
    CHECK(ogs_sbi_parse_request(&message, request) == OGS_OK);
    CHECK(message.AmfEventNotification != NULL);
    smf_mbs_location_handle_notify(STREAM, &message);
    ogs_sbi_message_free(&message);
    ogs_sbi_request_free(request);
}

#define REPORT(__REF_ID, __STATE) \
    "{\"type\":\"PRESENCE_IN_AOI_REPORT\",\"state\":{\"active\":true},\"timeStamp\":\"2026-01-01T00:00:00Z\"," \
    "\"refId\":" #__REF_ID ",\"areaList\":[{\"presenceInfo\":{\"presenceState\":\"" __STATE "\"}}]}"

/* The cell of the Area Of Interest of an event of the last subscription */
static const char *aoi_of(int i)
{
    OpenAPI_lnode_t *node = evts.subscription && evts.subscription->event_list ?
        OpenAPI_list_find(evts.subscription->event_list, i) : NULL;
    OpenAPI_amf_event_t *event = node ? node->data : NULL;
    OpenAPI_presence_info_t *info = NULL;

    if (!event || event->type != OpenAPI_amf_event_type_PRESENCE_IN_AOI_REPORT || !event->immediate_flag ||
            !event->is_ref_id || event->ref_id != i + 1 || !event->area_list || event->area_list->count != 1)
        return "";
    info = ((OpenAPI_amf_event_area_t *)event->area_list->first->data)->presence_info;
    if (!info || info->pra_id || info->tracking_area_list || !info->ncgi_list || info->ncgi_list->count != 1)
        return "";
    return ((OpenAPI_ncgi_t *)info->ncgi_list->first->data)->nr_cell_id;
}

/* TS 23.247 V19.3.0 clause 7.2.4.3.2: “The SMF supplies the service area associated with the Multicast MBS session as Area Of Interest.”
 * Clause 6.2.2 of the individual delivery: it ends when the UE goes out, starts again when it comes back, and the leave ends the
 * subscription. */
static void test_local_mbs_session_follows_the_area_of_interest(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session_in(SERVICE_ID, area_of(CELL_1), false);
    const char *in[] = { "IN_AREA" };
    uint8_t qfi[2];
    int correlation_id;
    n2_content_t n2;

    located(sess, CELL_1);
    joined_without_mbs_in_ran(sess, mbs_sess, qfi, NEW_TUNNEL);
    CHECK(evts.count == 1 && evts.deleted == 0);
    CHECK(evts.subscription && evts.subscription->event_list->count == 1 && !strcmp(aoi_of(0), CELL_1));
    CHECK(evts.subscription && evts.subscription->supi && !strcmp(evts.subscription->supi, "imsi-001011234567801"));
    CHECK(evts.subscription && evts.subscription->options &&
            evts.subscription->options->trigger == OpenAPI_amf_event_trigger_CONTINUOUS);
    /* TS 29.518 V19.8.0 table 6.2.6.2.6-1: maxReports or expiry with CONTINUOUS */
    CHECK(evts.subscription && evts.subscription->options &&
            evts.subscription->options->is_max_reports && evts.subscription->options->max_reports == INT32_MAX);
    CHECK(evts.subscription && atoi(evts.subscription->notify_correlation_id) == evts.state);
    CHECK(evts.subscription && strstr(evts.subscription->event_notify_uri, "/namf-evts/v1/amf-event-notify"));
    correlation_id = evts.state;
    forget_messages();
    amf_answers_subscription(sess, correlation_id, in, 1, NULL);
    CHECK(n1n2.count == 0 && num_of_n4 == 0);

    amf_notifies(correlation_id, REPORT(1, "OUT_OF_AREA"));
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(n1n2.count == 1 && !n1n2.n1);
    n2 = read_n2_modify(n1n2.n2);
    CHECK(n2.released.num == 2 && n2.released.qfi[0] == qfi[0] && n2.released_mbs_sessions == 0);
    CHECK(rules_sent(sess).num_of_remove == 2 && !has_rules(sess));
    CHECK(smf_mbs_sess_has_joined_ue(mbs_sess, sess->id));
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, NO_MORE_TUNNEL, 0);

    /* the same again, and what the AMF does not know, change nothing */
    forget_messages();
    amf_notifies(correlation_id, REPORT(1, "OUT_OF_AREA"));
    amf_notifies(correlation_id, REPORT(1, "UNKNOWN"));
    CHECK(answer.count == 2 && n1n2.count == 0 && num_of_n4 == 0);

    amf_notifies(correlation_id, REPORT(1, "IN_AREA"));
    CHECK(read_n2_modify(n1n2.n2).added.num == 2);
    ran_modifies(sess, WITHOUT_MBS, qfi, 2, NULL, 0);
    CHECK(rules_sent(sess).num_of_create == 2 && has_rules(sess));
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, NEW_TUNNEL, N19MB_TEID);
    CHECK(evts.count == 0 && evts.deleted == 0);

    requested(sess, LEAVE, SERVICE_ID);
    CHECK(evts.deleted == 1 && !strcmp(evts.deleted_uri, SUBSCRIPTION_URI));
    forget_messages();
    amf_notifies(correlation_id, REPORT(1, "OUT_OF_AREA"));
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND && n1n2.count == 0);

    remove_pdu_session(sess);
    end();
}

/* The UE goes out of the area while a handover is prepared: the source hears of it when the handover is cancelled */
static void test_ue_goes_out_during_a_cancelled_handover(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session_in(SERVICE_ID, area_of(CELL_1), false);
    const char *in[] = { "IN_AREA" };
    uint8_t qfi[2];
    int correlation_id;

    located(sess, CELL_1);
    joined_without_mbs_in_ran(sess, mbs_sess, qfi, NEW_TUNNEL);
    correlation_id = evts.state;
    amf_answers_subscription(sess, correlation_id, in, 1, NULL);
    sess->sm.state = (ogs_fsm_handler_t)smf_gsm_state_operational;
    ogs_pkbuf_free(ngap_build_pdu_session_resource_setup_request_transfer(sess));
    handover_prepared(sess, WITH_MBS, "127.0.0.22", NULL, 0);
    forget_messages();
    amf_notifies(correlation_id, REPORT(1, "OUT_OF_AREA"));
    CHECK(n1n2.count == 0 && num_of_n4 == 0 && has_rules(sess));

    amf_updates(sess, 0, OpenAPI_ho_state_CANCELLED);
    CHECK(n1n2.count == 1 && read_n2_modify(n1n2.n2).released.num == 2);
    CHECK(rules_sent(sess).num_of_remove == 2 && !has_rules(sess));
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, NO_MORE_TUNNEL, 0);

    remove_pdu_session(sess);
    end();
}

/* The NID is that of the MBS session the UE is in: not that of another with the same TMGI, and also once it is released */
static void test_nid_of_an_mbs_session_with_the_same_tmgi(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = NULL;
    n2_content_t n2;

    mbs_session_in(SERVICE_ID, area_of(CELL_1), true);
    mbs_sess = mbs_session_in(SERVICE_ID, area_of(CELL_2), true);
    mbs_sess->mbs_session_id.nid = ogs_strdup(NID);
    located(sess, CELL_2);
    requested(sess, JOIN, SERVICE_ID);
    n2 = read_n2_modify(answer.n2);
    CHECK(n2.mbs_sessions == 1 && n2.with_nid == 1);
    ran_modifies(sess, WITH_MBS, NULL, 0, NULL, 0);

    forget_messages();
    smf_nmbsmf_mbs_session_release_start(mbs_sess, NULL);
    n2 = read_n2_modify(n1n2.n2);
    CHECK(n2.released_mbs_sessions == 1 && n2.with_nid == 1);
    mbs_sess->upf->pfcp_node = NULL;
    smf_mbs_sess_release(mbs_sess);
    forget_messages();
    ran_refuses_modification(sess);
    n2 = read_n2_modify(n1n2.n2);
    CHECK(n2.released_mbs_sessions == 1 && n2.with_nid == 1);

    remove_pdu_session(sess);
    end();
}

/* TS 23.247 V19.3.0 clause 7.2.4.2.1: “The SMF supplies all MBS service areas of the location dependent MBS session as Area Of Interest.”
 * The UE goes to another part: the UPF gets the data of that part, and the NG-RAN its Area Session ID. */
static void test_location_dependent_mbs_session_changes_part(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *first = mbs_session_in(SERVICE_ID, area_of(CELL_1), true);
    smf_mbs_sess_t *second = mbs_session_in(SERVICE_ID, area_of(CELL_2), true);
    const char *in_first[] = { "IN_AREA", "OUT_OF_AREA" };
    smf_mbs_assoc_t *assoc = NULL;
    uint8_t qfi[2];
    int correlation_id;

    CHECK(first->area_session_id != second->area_session_id);
    located(sess, CELL_1);
    joined_without_mbs_in_ran(sess, first, qfi, SAME_TUNNEL);
    CHECK(smf_mbs_sess_has_joined_ue(first, sess->id));
    CHECK(evts.count == 1 && !strcmp(aoi_of(0), CELL_1) && !strcmp(aoi_of(1), CELL_2) && !strcmp(aoi_of(2), ""));
    correlation_id = evts.state;
    amf_answers_subscription(sess, correlation_id, in_first, 2, NULL);
    CHECK(smf_mbs_sess_has_joined_ue(first, sess->id));

    forget_messages();
    amf_notifies(correlation_id, REPORT(1, "OUT_OF_AREA") "," REPORT(2, "IN_AREA"));
    CHECK(!smf_mbs_sess_has_joined_ue(first, sess->id) && smf_mbs_sess_has_joined_ue(second, sess->id));
    assoc = smf_mbs_assoc_find(sess, second);
    CHECK(assoc && !assoc->outside && assoc->area_session_id == second->area_session_id);
    CHECK(n1n2.count >= 1 && read_n2_modify(n1n2.n2).mbs_sessions == 1 && read_n2_modify(n1n2.n2).released.num == 0);
    /* the rules of the first part go, and those of the second come when the UPF has answered */
    CHECK(rules_sent(sess).num_of_remove == 2 && rules_sent(sess).num_of_create == 0);
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);
    CHECK(rules_sent(sess).num_of_create == 2 && has_rules(sess));
    CHECK(evts.count == 0 && evts.deleted == 0);

    /* out of both */
    forget_messages();
    amf_notifies(correlation_id, REPORT(2, "OUT_OF_AREA"));
    CHECK(read_n2_modify(n1n2.n2).released.num == 2 && rules_sent(sess).num_of_remove == 2);
    CHECK(smf_mbs_sess_has_joined_ue(second, sess->id));

    /* the release of the PDU session ends the subscription */
    forget_messages();
    smf_mbs_location_unsubscribe_all(sess);
    CHECK(evts.deleted == 1);

    remove_pdu_session(sess);
    end();
}

/* The timers that are due, and the event they send */
static void run_timers(void)
{
    smf_event_t *e = NULL;

    ogs_timer_mgr_expire(ogs_app()->timer_mgr);
    while (ogs_queue_trypop(ogs_app()->queue, (void **)&e) == OGS_OK) {
        if (e->h.id == SMF_EVT_MBS_LOCATION_TIMER)
            smf_mbs_location_timer_expired(e->sess_id);
        else if (e->h.id == SMF_EVT_PDU_CHARGING)
            smf_pdu_charging_answered(OGS_POINTER_TO_UINT(e->h.sbi.data), e->h.sbi.state, e->h.sbi.response);
        if (e->h.id == SMF_EVT_PDU_CHARGING && e->h.sbi.response)
            ogs_sbi_response_free(e->h.sbi.response);
        ogs_event_free(e);
    }
}

/* TS 23.247 V19.3.0 clause 7.2.4.3.3: “Per operator's policy (e.g. when a local configured timer expires since the UE left the whole MBS service area of the MBS session) the SMF may remove the UE from the MBS session as defined in clause 7.2.2.3.” */
static void test_grace_period_out_of_the_area(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session_in(SERVICE_ID, area_of(CELL_1), false);
    n1_content_t n1;
    int correlation_id;

    CHECK(smf_mbs_out_of_area_grace_period_configure("3600"));
    CHECK(smf_self()->mbs_out_of_area_grace_period == ogs_time_from_sec(3600));
    smf_self()->mbs_out_of_area_grace_period = ogs_time_from_msec(20);

    located(sess, CELL_1);
    requested(sess, JOIN, SERVICE_ID);
    correlation_id = evts.state;
    amf_answers_subscription(sess, correlation_id, NULL, 0, NULL);
    ran_modifies(sess, WITH_MBS, NULL, 0, NULL, 0);

    /* back before the end */
    amf_notifies(correlation_id, REPORT(1, "OUT_OF_AREA"));
    amf_notifies(correlation_id, REPORT(1, "IN_AREA"));
    ogs_msleep(40);
    run_timers();
    CHECK(smf_mbs_sess_has_joined_ue(mbs_sess, sess->id));

    amf_notifies(correlation_id, REPORT(1, "OUT_OF_AREA"));
    run_timers();
    CHECK(smf_mbs_sess_has_joined_ue(mbs_sess, sess->id));
    ogs_msleep(40);
    forget_messages();
    run_timers();
    CHECK(!smf_mbs_sess_has_joined_ue(mbs_sess, sess->id));
    CHECK(n1n2.count == 1 && read_n2_modify(n1n2.n2).released_mbs_sessions == 1);
    n1 = read_n1(n1n2.n1);
    /* TS 24.501 V19.8.0 clause 9.11.4.31: "Remove UE from multicast MBS session", "User is outside of local MBS service area" */
    CHECK(n1.decoded && n1.container_length == 9);
    CHECK(evts.deleted == 1);

    CHECK(!smf_mbs_out_of_area_grace_period_configure("0"));
    CHECK(!smf_mbs_out_of_area_grace_period_configure("-1"));
    CHECK(!smf_mbs_out_of_area_grace_period_configure("86401"));
    CHECK(!smf_mbs_out_of_area_grace_period_configure("60s"));
    CHECK(!smf_mbs_out_of_area_grace_period_configure(NULL));
    smf_self()->mbs_out_of_area_grace_period = 0;

    remove_pdu_session(sess);
    end();
}

/* TS 23.247 V19.3.0 clause 7.2.6: “For an MBS Service Area update, if the SMF previously subscribed at the AMF to notifications about the UE moving in or out of a subscribed "Area Of Interest", the SMF updates the subscription with the new MBS Service Area as area of interest.” */
static void test_update_of_the_mbs_service_area(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session_in(SERVICE_ID, area_of(CELL_1), false);
    const char *out[] = { "OUT_OF_AREA" };
    uint8_t qfi[2];
    int late, correlation_id;

    located(sess, CELL_1);
    joined_without_mbs_in_ran(sess, mbs_sess, qfi, NEW_TUNNEL);
    late = evts.state;
    forget_messages();
    ogs_mbs_service_area_free(mbs_sess->mbs_service_area);
    mbs_sess->mbs_service_area = area_of(CELL_2);
    smf_mbs_location_area_changed(mbs_sess);
    correlation_id = evts.state;
    CHECK(evts.count == 1 && correlation_id != late && !strcmp(aoi_of(0), CELL_2));

    /* the answer to the first subscription comes late: nothing needs it */
    amf_answers_subscription(sess, late, out, 1, NULL);
    CHECK(evts.deleted == 1 && n1n2.count == 0 && has_rules(sess));
    /* the immediate report of the new one */
    amf_answers_subscription(sess, correlation_id, out, 1, NULL);
    CHECK(evts.deleted == 1 && read_n2_modify(n1n2.n2).released.num == 2 && !has_rules(sess));

    /* that of a PDU session that is gone */
    forget_messages();
    amf_answers_subscription(NULL, correlation_id, out, 1, NULL);
    CHECK(evts.deleted == 1);

    remove_pdu_session(sess);
    end();
}

/* The subscription to the new area is refused after the first one was granted */
static void test_refused_subscription_to_the_new_area(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session_in(SERVICE_ID, area_of(CELL_1), false);
    const char *in[] = { "IN_AREA" };
    ogs_sbi_message_t refused;
    uint8_t qfi[2];

    located(sess, CELL_1);
    joined_without_mbs_in_ran(sess, mbs_sess, qfi, NEW_TUNNEL);
    amf_answers_subscription(sess, evts.state, in, 1, NULL);
    forget_messages();
    ogs_mbs_service_area_free(mbs_sess->mbs_service_area);
    mbs_sess->mbs_service_area = area_of(CELL_2);
    smf_mbs_location_area_changed(mbs_sess);
    CHECK(evts.count == 1 && evts.deleted == 1 && n1n2.count == 0 && has_rules(sess));

    /* the last location of the UE is out of the new area */
    memset(&refused, 0, sizeof(refused));
    refused.res_status = OGS_SBI_HTTP_STATUS_FORBIDDEN;
    smf_mbs_location_subscribe_answered(sess, evts.state, &refused);
    CHECK(n1n2.count == 1 && read_n2_modify(n1n2.n2).released.num == 2 && !has_rules(sess));

    remove_pdu_session(sess);
    end();
}

/* Without the subscription the SMF follows the User Location Information of TS 23.247 V19.3.0 clause 7.2.4.3.3 */
static void test_location_without_the_subscription(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session_in(SERVICE_ID, area_of(CELL_1), false);
    ogs_sbi_message_t refused;
    uint8_t qfi[2];

    located(sess, CELL_1);
    joined_without_mbs_in_ran(sess, mbs_sess, qfi, NEW_TUNNEL);
    forget_messages();
    memset(&refused, 0, sizeof(refused));
    refused.res_status = OGS_SBI_HTTP_STATUS_FORBIDDEN;
    smf_mbs_location_subscribe_answered(sess, evts.state, &refused);
    CHECK(n1n2.count == 0 && smf_mbs_sess_has_joined_ue(mbs_sess, sess->id));
    /* nor does it ask for it time and again */
    smf_mbs_individual_update(sess);
    CHECK(evts.count == 0);

    /* an Xn handover to a node without MBS, out of the area */
    located(sess, CELL_3);
    CHECK(n1n2.count == 0 && num_of_n4 == 0);
    path_switched(sess, WITHOUT_MBS, "127.0.0.23", qfi, 2);
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);
    CHECK(n1n2.count == 1 && read_n2_modify(n1n2.n2).released.num == 2);
    CHECK(rules_sent(sess).num_of_remove == 2 && !has_rules(sess));

    /* and to one with MBS, which knows the area by itself, and gets the MBS session */
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, NO_MORE_TUNNEL, 0);
    forget_messages();
    path_switched(sess, WITH_MBS, "127.0.0.22", NULL, 0);
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);
    CHECK(n1n2.count == 1 && read_n2_modify(n1n2.n2).mbs_sessions == 1 && read_n2_modify(n1n2.n2).mapping.num == 2);
    CHECK(!has_rules(sess));

    remove_pdu_session(sess);
    end();
}

/* TS 29.518 V19.8.0 table 6.2.6.3.3-1: “This event type is used by the AMF to inform the NF service consumer that the subscription Id for the event subscription is changed (e.g. Subscription Id creation at the target AMF for individual UE level event subscriptions, during mobility registration or handover procedures involving an AMF change).” */
static void test_subscription_of_another_amf_and_its_expiry(void)
{
    smf_sess_t *sess = pdu_session(1);
    const char *in[] = { "IN_AREA" };
    char expiry[64];
    ogs_time_t at = ogs_time_now() + ogs_time_from_msec(1200);
    char *string = NULL;
    int correlation_id;

    mbs_session_in(SERVICE_ID, area_of(CELL_1), false);
    located(sess, CELL_1);
    requested(sess, JOIN, SERVICE_ID);
    correlation_id = evts.state;
    string = ogs_sbi_gmtime_string(at);
    ogs_cpystrn(expiry, string, sizeof(expiry));
    ogs_free(string);
    amf_answers_subscription(sess, correlation_id, in, 1, expiry);
    amf_notifies(correlation_id, "{\"type\":\"SUBSCRIPTION_ID_CHANGE\",\"state\":{\"active\":true},"
            "\"timeStamp\":\"2026-01-01T00:00:00Z\",\"subscriptionId\":\"http://127.0.0.6:7777/namf-evts/v1/subscriptions/9\"}");
    CHECK(answer.count >= 1 && evts.deleted == 0);
    smf_mbs_location_unsubscribe_all(sess);
    CHECK(evts.deleted == 1 && !strcmp(evts.deleted_uri, "http://127.0.0.6:7777/namf-evts/v1/subscriptions/9"));

    /* a subscription that expires is made again */
    requested(sess, LEAVE, SERVICE_ID);
    requested(sess, JOIN, SERVICE_ID);
    correlation_id = evts.state;
    amf_answers_subscription(sess, correlation_id, in, 1, expiry);
    forget_messages();
    ogs_msleep(1300);
    run_timers();
    CHECK(evts.count == 1 && evts.deleted == 0 && evts.state != correlation_id);

    remove_pdu_session(sess);
    end();
}

/* A UE without user plane that comes back to the area of an active MBS session is paged */
static void test_return_to_the_area_without_user_plane(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session_in(SERVICE_ID, area_of(CELL_1), false);
    uint8_t qfi[2];
    int correlation_id;

    located(sess, CELL_1);
    joined_without_mbs_in_ran(sess, mbs_sess, qfi, NEW_TUNNEL);
    correlation_id = evts.state;
    amf_answers_subscription(sess, correlation_id, NULL, 0, NULL);
    amf_updates(sess, OpenAPI_up_cnx_state_DEACTIVATED, 0);
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);
    CHECK(has_rules(sess));
    forget_messages();
    amf_notifies(correlation_id, REPORT(1, "OUT_OF_AREA"));
    CHECK(n1n2.count == 0 && !has_rules(sess) && sess->up_cnx_state == OpenAPI_up_cnx_state_DEACTIVATED);
    amf_notifies(correlation_id, REPORT(1, "IN_AREA"));
    CHECK(n1n2.count == 1 && read_n2_setup(n1n2.n2).added.num == 3 && sess->up_cnx_state == OpenAPI_up_cnx_state_ACTIVATING);

    remove_pdu_session(sess);
    end();
}

/* === Configuration ==================================================== */

/* TS 23.247 V19.3.0 clause 7.4.1: “For the PDU Session used also for MBS, the SMF+PGW-C removes the UE from the Multicast MBS session context(s), if it exists, upon receiving a Modify Bearer Request of the PDU Session from the SGW (i.e. step 14a of clause 4.11.1.2.1 of TS 23.502 [6]).”
 *
 * The UPF stops sending the MBS data to the SGW, the AMF no longer follows the UE, and nobody else is told. */
static void test_move_to_eps_with_n26(void)
{
    smf_sess_t *sess = pdu_session(1), *other = pdu_session(2);
    smf_mbs_sess_t *mbs_sess = mbs_session_in(SERVICE_ID, area_of(CELL_1), false);
    const char *in[] = { "IN_AREA" };
    uint8_t qfi[2], qfi_of_other[2];
    n4_message_t *first = NULL;
    int i;

    located(sess, CELL_1);
    located(other, CELL_1);
    joined_without_mbs_in_ran(sess, mbs_sess, qfi, NEW_TUNNEL);
    amf_answers_subscription(sess, evts.state, in, 1, NULL);
    joined_without_mbs_in_ran(other, mbs_sess, qfi_of_other, SAME_TUNNEL);
    forget_messages();

    sgw_modifies_bearer(sess);
    CHECK(!smf_mbs_sess_has_joined_ue(mbs_sess, sess->id) && smf_mbs_sess_has_joined_ue(mbs_sess, other->id));
    CHECK(ogs_list_empty(&sess->mbs_assoc_list) && !has_rules(sess) && has_rules(other));
    CHECK(ogs_list_empty(&sess->mbs_location_list) && evts.deleted == 1);
    CHECK(n1n2.count == 0);
    /* the rules go before the FAR that they share is that of the SGW */
    for (i = 0; i < num_of_n4 && !first; i++)
        if (n4[i].seid == sess->upf_n4_seid)
            first = &n4[i];
    CHECK(num_of_n4 == 2 && first && (first->xact->modify_flags & OGS_PFCP_MODIFY_MBS_INDIVIDUAL));
    CHECK(first && first->message->pfcp_session_modification_request.remove_pdr[1].presence);

    /* in EPS already */
    forget_messages();
    sgw_modifies_bearer(sess);
    CHECK(num_of_n4 == 1 && evts.deleted == 0 && n1n2.count == 0);

    remove_pdu_session(sess);
    remove_pdu_session(other);
    end();
}

/* TS 23.247 V19.3.0 clause 7.4.1: “When 5GS to EPS mobility is complete, if there is pending request of removing a UE from a released MBS Session (see step 2 of clause 7.2.2.3), the pending request is also removed locally.” */
static void test_pending_removal_of_a_ue_that_moves_to_eps(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    uint8_t qfi[2];

    joined_without_mbs_in_ran(sess, mbs_sess, qfi, NEW_TUNNEL);
    sess->up_cnx_state = OpenAPI_up_cnx_state_DEACTIVATED;
    smf_mbs_individual_update(sess);
    forget_messages();
    smf_nmbsmf_mbs_session_release_start(mbs_sess, NULL);
    CHECK(!ogs_list_empty(&sess->mbs_removal_list) && n1n2.count == 0);

    sgw_modifies_bearer(sess);
    CHECK(ogs_list_empty(&sess->mbs_removal_list) && ogs_list_empty(&sess->mbs_assoc_list));
    CHECK(n1n2.count == 0 && !has_rules(sess));

    remove_pdu_session(sess);
    end();
}

/* The UE joins again before it is told of its removal: it is not told of it any more, whatever the case of the hexadecimal digits of
 * the TMGI (TS 29.571 V19.8.0 table 5.9.4.2-1) */
static void test_join_with_a_pending_removal(void)
{
    static const char *service_id[] = { "A1B2C3", "a1b2c3" };
    int i;

    for (i = 0; i < 2; i++) {
        smf_sess_t *sess = pdu_session(1);
        smf_mbs_sess_t *mbs_sess = mbs_session(service_id[i]);

        mbs_sess->any_ue_ind = true;
        requested(sess, JOIN, "A1B2C3");
        sess->up_cnx_state = OpenAPI_up_cnx_state_DEACTIVATED;
        smf_nmbsmf_mbs_session_release_start(mbs_sess, NULL);
        CHECK(!ogs_list_empty(&sess->mbs_removal_list));
        mbs_sess->upf->pfcp_node = NULL;
        smf_mbs_sess_release(mbs_sess);

        mbs_sess = mbs_session(service_id[i]);
        mbs_sess->any_ue_ind = true;
        requested(sess, JOIN, "A1B2C3");
        CHECK(smf_mbs_sess_has_joined_ue(mbs_sess, sess->id));
        CHECK(ogs_list_empty(&sess->mbs_removal_list));

        remove_pdu_session(sess);
        end();
    }
}

/* === T3591 ============================================================ */

static void ue_sends(smf_sess_t *sess, uint8_t pti, uint8_t type, const uint8_t *rest, int length)
{
    static ogs_fsm_t fsm;
    const uint8_t header[] = { 0x2e, PSI, pti, type };
    smf_event_t e;

    memset(&e, 0, sizeof(e));
    e.h.id = SMF_EVT_5GSM_MESSAGE;
    e.h.sbi.data = OGS_UINT_TO_POINTER(stream.common.id);
    e.sess_id = sess->id;
    e.pkbuf = ogs_pkbuf_alloc(NULL, OGS_MAX_SDU_LEN);
    ogs_pkbuf_put_data(e.pkbuf, header, sizeof(header));
    if (length)
        ogs_pkbuf_put_data(e.pkbuf, rest, length);
    sess->pti = pti;
    forget_messages();
    smf_state_operational(&fsm, &e);
}

static void ue_completes(smf_sess_t *sess, uint8_t pti)
{
    ue_sends(sess, pti, OGS_NAS_5GS_PDU_SESSION_MODIFICATION_COMPLETE, NULL, 0);
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
}

static void ue_asks_to_join(smf_sess_t *sess, uint8_t pti, const char *service_id)
{
    uint8_t container[3 + TMGI_ENTRY_LEN] = { OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_MBS_CONTAINER_TYPE,
        0, TMGI_ENTRY_LEN };

    put_tmgi_entry(container + 3, JOIN, service_id);
    ue_sends(sess, pti, OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST, container, sizeof(container));
}

/* T3591 of the oldest command: it runs for \p seconds, and expires now */
static void t3591_expires(smf_sess_t *sess, int seconds)
{
    smf_gsm_command_t *command = ogs_list_first(&sess->gsm_command_list);
    ogs_time_t left;

    CHECK(command && command->t3591->running);
    if (!command)
        return;
    left = command->t3591->timeout - ogs_get_monotonic_time();
    CHECK(left > ogs_time_from_sec(seconds - 1) && left <= ogs_time_from_sec(seconds));
    ogs_timer_start(command->t3591, 1);
    ogs_usleep(100);
    forget_messages();
    ogs_timer_mgr_expire(ogs_app()->timer_mgr);
}

/* A PDU session that joined, whose UE is told of the end of the MBS session */
static smf_sess_t *told_of_a_removal(smf_mbs_sess_t *mbs_sess, uint8_t *command, int *length)
{
    smf_sess_t *sess = pdu_session(1);

    sess->sm.state = (ogs_fsm_handler_t)smf_gsm_state_operational;
    requested(sess, JOIN, SERVICE_ID);
    CHECK(ogs_list_count(&sess->gsm_command_list) == 1);
    ue_completes(sess, PTI);
    CHECK(ogs_list_empty(&sess->gsm_command_list));
    ran_modifies(sess, WITH_MBS, NULL, 0, NULL, 0);
    forget_messages();
    smf_nmbsmf_mbs_session_release_start(mbs_sess, NULL);
    CHECK(n1n2.count == 1 && n1n2.n1 && n1n2.n2);
    ogs_assert(n1n2.n1 && n1n2.n1->len <= 64);
    *length = n1n2.n1->len;
    memcpy(command, n1n2.n1->data, n1n2.n1->len);
    return sess;
}

/* TS 24.501 V19.8.0 clause 6.3.2.5: “On the first expiry of the timer T3591, the SMF shall resend the PDU SESSION MODIFICATION COMMAND message and shall reset and restart timer T3591. This retransmission is repeated four times, i.e. on the fifth expiry of timer T3591, the SMF shall abort the procedure and enter the state PDU SESSION ACTIVE.” */
static void test_command_without_an_answer(void)
{
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    uint8_t command[64];
    int length, i;
    smf_sess_t *sess = told_of_a_removal(mbs_sess, command, &length);

    for (i = 0; i < 4; i++) {
        t3591_expires(sess, 16);
        CHECK(n1n2.count == 1 && n1n2.n1 && !n1n2.n2);
        CHECK(n1n2.n1 && n1n2.n1->len == length && !memcmp(n1n2.n1->data, command, length));
    }
    /* what a UE of a satellite NG-RAN cell has */
    sess->sbi_rat_type = OpenAPI_rat_type_NR_LEO;
    smf_gsm_command_user_plane_activated(sess);
    for (i = 0; i < 4; i++) {
        t3591_expires(sess, 22);
        CHECK(n1n2.count == 1);
    }
    t3591_expires(sess, 22);
    CHECK(n1n2.count == 0 && ogs_list_empty(&sess->gsm_command_list));
    CHECK(OGS_FSM_CHECK(&sess->sm, smf_gsm_state_operational));

    remove_pdu_session(sess);
    end();
}

/* COMPLETE, COMMAND REJECT, and a PDU session that is no longer there to be modified, end the procedure */
static void test_command_that_ends(void)
{
    static const uint8_t cause = OGS_5GSM_CAUSE_REQUEST_REJECTED_UNSPECIFIED;
    uint8_t command[64];
    int length, i;

    for (i = 0; i < 5; i++) {
        smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
        smf_sess_t *sess = told_of_a_removal(mbs_sess, command, &length);

        switch (i) {
        case 0:
            ue_completes(sess, 0);
            break;
        case 1:
            ue_sends(sess, 0, OGS_NAS_5GS_PDU_SESSION_MODIFICATION_COMMAND_REJECT, &cause, 1);
            CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
            break;
        case 2:
            /* TS 24.501 V19.8.0 clause 6.3.2.5: the NG-RAN did not forward it. The removal goes again, with another command */
            forget_messages();
            ran_refuses_modification(sess);
            CHECK(n1n2.count == 1 && n1n2.n1 && n1n2.n2);
            break;
        case 3:
            sess->sm.state = (ogs_fsm_handler_t)smf_gsm_state_wait_5gc_n1_n2_release;
            t3591_expires(sess, 16);
            CHECK(n1n2.count == 0);
            break;
        default:
            /* with T3591 running */
            break;
        }
        CHECK(ogs_list_count(&sess->gsm_command_list) == (i == 2 || i == 4 ? 1 : 0));
        remove_pdu_session(sess);
        end();
    }
}

/* TS 24.501 V19.8.0 clause 6.3.2.5: “ignore the PDU SESSION MODIFICATION REQUEST message received in the state PDU SESSION MODIFICATION PENDING and proceed with the network-requested PDU session modification procedure as if no PDU SESSION MODIFICATION REQUEST message was received from the UE.” */
static void test_join_that_collides_with_a_command(void)
{
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID), *other = NULL;
    uint8_t command[64];
    int length;
    smf_sess_t *sess = told_of_a_removal(mbs_sess, command, &length);

    other = mbs_session(OTHER_SERVICE_ID);
    ue_asks_to_join(sess, PTI + 1, OTHER_SERVICE_ID);
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT && !answer.n1);
    CHECK(!smf_mbs_sess_has_joined_ue(other, sess->id) && ogs_list_count(&sess->gsm_command_list) == 1);

    ue_completes(sess, 0);
    ue_asks_to_join(sess, PTI + 2, OTHER_SERVICE_ID);
    CHECK(answer.count == 1 && answer.n1 && smf_mbs_sess_has_joined_ue(other, sess->id));

    /* the UE lacks the command that answers it, and asks again */
    ue_asks_to_join(sess, PTI + 2, OTHER_SERVICE_ID);
    CHECK(answer.count == 1 && answer.n1 && ogs_list_count(&sess->gsm_command_list) == 1);
    ue_completes(sess, PTI + 2);
    CHECK(ogs_list_empty(&sess->gsm_command_list));

    remove_pdu_session(sess);
    end();
}

/* TS 23.247 V19.3.0 clause 7.4.1, without N26: the PDU session that the attach names leaves, and not another one */
static void test_move_to_eps_without_n26(void)
{
    smf_sess_t *sess = NULL;
    smf_mbs_sess_t *mbs_sess = NULL;
    uint8_t qfi[2];
    int in_epco;

    for (in_epco = 0; in_epco < 2; in_epco++) {
        sess = pdu_session(1);
        mbs_sess = mbs_session(SERVICE_ID);
        joined_without_mbs_in_ran(sess, mbs_sess, qfi, NEW_TUNNEL);
        forget_messages();

        CHECK(ue_attaches(smf_ue_find_by_id(sess->smf_ue_id), PSI + 1, in_epco) == OGS_GTP2_CAUSE_REQUEST_ACCEPTED);
        CHECK(smf_mbs_sess_has_joined_ue(mbs_sess, sess->id) && has_rules(sess));

        CHECK(ue_attaches(smf_ue_find_by_id(sess->smf_ue_id), PSI, in_epco) == OGS_GTP2_CAUSE_REQUEST_ACCEPTED);
        CHECK(!smf_mbs_sess_has_joined_ue(mbs_sess, sess->id) && !has_rules(sess));
        CHECK(rules_sent(sess).num_of_remove == 2 && n1n2.count == 0);

        remove_pdu_session(sess);
        end();
    }
}

/* TS 23.247 V19.3.0 clause 7.2.1.3: “Based on operator policy, the SMF may prepare for 5GC Individual MBS traffic delivery fall-back.” */
static void test_without_the_policy_nothing_is_prepared(void)
{
    smf_sess_t *sess = pdu_session(1);
    n2_content_t n2;

    mbs_session(SERVICE_ID);
    CHECK(smf_mbs_individual_delivery_configure(NULL, NULL, NULL));
    requested(sess, JOIN, SERVICE_ID);
    CHECK(read_n1(answer.n1).decoded && read_n1(answer.n1).num == 0);
    n2 = read_n2_modify(answer.n2);
    CHECK(n2.mbs_sessions == 1 && n2.added.num == 0 && n2.mapping.num == 0);
    ran_modifies(sess, WITHOUT_MBS, NULL, 0, NULL, 0);
    CHECK(num_of_n4 == 0 && n1n2.count == 0);

    CHECK(!smf_mbs_individual_delivery_configure("yes", NULL, NULL));
    CHECK(!smf_mbs_individual_delivery_configure("true", NULL, "yes") && !smf_mbs_individual_delivery_configure(NULL, NULL, "true"));
    CHECK(!smf_mbs_individual_delivery_configure("true", "tcp", NULL));
    CHECK(!smf_mbs_individual_delivery_configure("false", "unicast", NULL));
    CHECK(!smf_mbs_individual_delivery_configure(NULL, "unicast", NULL));
    CHECK(smf_mbs_individual_delivery_configure("true", "unicast", NULL));

    remove_pdu_session(sess);
    end();
}

/* TS 23.247 V19.3.0 clause 7.2.4.3.4: “The SMF invokes Namf_MT_EnableGroupReachability service operation to AMF, which include the MBS service area associated with the MBS session.”
 *
 * TS 23.247 V19.3.0 clause 7.2.4.2.4: “the sum of all MBS service area associated with the MBS Session ID regardless of the Area Session ID” */
static void test_activation_tells_the_amf_where_to_page(void)
{
    int kind;

    for (kind = 0; kind < 3; kind++) {
        smf_sess_t *sess = pdu_session(1);
        smf_mbs_sess_t *mbs_sess = mbs_session_in(SERVICE_ID, kind ? area_of(CELL_1) : NULL, kind == 2);
        smf_mbs_qos_flow_t *flow = ogs_list_last(&mbs_sess->mbs_qos_flow_list);
        ogs_sbi_request_t *request = NULL;
        ogs_sbi_message_t message;
        OpenAPI_enable_group_reachability_req_data_t *data = NULL;

        if (kind == 2)
            mbs_session_in(SERVICE_ID, area_of(CELL_2), true);
        if (kind) {
            flow->arp_present = true;
            flow->arp_priority_level = 3;
            flow->arp_may_preempt = true;
        }
        if (kind == 2) {
            smf_mbs_qos_flow_t *less_demanding = ogs_list_first(&mbs_sess->mbs_qos_flow_list);

            less_demanding->arp_present = true;
            less_demanding->arp_priority_level = 5;
        }
        located(sess, CELL_1);
        requested(sess, JOIN, SERVICE_ID);
        CHECK(smf_mbs_sess_has_joined_ue(mbs_sess, sess->id));
        sess->up_cnx_state = OpenAPI_up_cnx_state_DEACTIVATED;

        request = smf_namf_mt_build_enable_group_reachability_request(mbs_sess, sess->amf_nf_id);
        ogs_assert(request);
        if (!request->h.uri)
            request->h.uri = ogs_strdup("/namf-mt/v1/ue-contexts/enable-group-reachability");
        CHECK(ogs_sbi_parse_request(&message, request) == OGS_OK);
        data = message.EnableGroupReachabilityReqData;
        ogs_assert(data);
        CHECK(!strcmp(data->tmgi->mbs_service_id, SERVICE_ID) && data->ue_info_list->count == 1 && data->is__5qi);
        CHECK((data->mbs_service_area != NULL) == (kind == 1));
        CHECK(kind != 1 || (data->mbs_service_area && data->mbs_service_area->ncgi_list && !data->mbs_service_area->tai_list));
        CHECK((data->mbs_service_area_info_list ? data->mbs_service_area_info_list->count : 0) == (kind == 2 ? 2 : 0));
        if (kind)
            CHECK(data->arp && data->arp->priority_level == 3 && data->_5qi == 9 &&
                    data->arp->preempt_cap == OpenAPI_preemption_capability_MAY_PREEMPT &&
                    data->arp->preempt_vuln == OpenAPI_preemption_vulnerability_NOT_PREEMPTABLE);
        else
            CHECK(!data->arp && data->_5qi == 2);
        ogs_sbi_message_free(&message);
        ogs_sbi_request_free(request);

        remove_pdu_session(sess);
        end();
    }
}

/* === PDU session charging of multicast ================================ */

#define CHF "http://127.0.0.21:7777"
#define CHARGING_DATA CHF "/nchf-convergedcharging/v3/chargingdata"
#define CHARGING_DATA_REF CHARGING_DATA "/1"

#define CHF_RESPONSE(__MORE) \
    "{\"invocationTimeStamp\":\"2026-01-01T00:00:00Z\",\"invocationSequenceNumber\":1" __MORE "}"
#define CREATED CHF_RESPONSE(",\"supportedFeatures\":\"400000\"")

/* The last request to the CHF is answered; status 0 when it is not */
static void chf_answers(int status, const char *body)
{
    ogs_sbi_response_t *response = NULL;

    ogs_assert(chf.cb);
    if (status) {
        response = ogs_sbi_response_new();
        ogs_assert(response);
        response->status = status;
        response->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_POST);
        response->h.uri = ogs_strdup(chf.uri);
        if (status == OGS_SBI_HTTP_STATUS_CREATED)
            ogs_sbi_header_set(response->http.headers, OGS_SBI_LOCATION, CHARGING_DATA_REF);
        if (body) {
            ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
            response->http.content = ogs_strdup(body);
            response->http.content_length = strlen(body);
        }
    }
    chf.cb(status ? OGS_OK : OGS_TIMEUP, response, chf.cb_data);
    run_timers();
}

static void charging_on(const char *uri)
{
    CHECK(smf_pdu_charging_configure("4294967295", uri));
    chf.count = chf.discovered = 0;
}

static void charging_off(void)
{
    run_timers();
    smf_pdu_charging_final();
    forget_charging_request();
}

static bool sent_to(const char *uri)
{
    return !strcmp(chf.uri, uri);
}

static OpenAPI_trigger_type_e trigger_in(OpenAPI_list_t *list, int n)
{
    OpenAPI_lnode_t *node = NULL;

    OpenAPI_list_for_each(list, node)
        if (!n--)
            return ((OpenAPI_trigger_t *)node->data)->trigger_type;
    return OpenAPI_trigger_type_NULL;
}

/* The event of the last Charging Data Request, when it has only one */
static OpenAPI_trigger_type_e event_told(void)
{
    return chf.data && chf.data->triggers && chf.data->triggers->count == 1 ?
        trigger_in(chf.data->triggers, 0) : OpenAPI_trigger_type_NULL;
}

/* The Used Unit Container \p n of the last Charging Data Request */
static OpenAPI_used_unit_container_t *used(int n)
{
    OpenAPI_multiple_unit_usage_t *usage = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (!chf.data || !chf.data->multiple_unit_usage || !chf.data->multiple_unit_usage->first)
        return NULL;
    usage = chf.data->multiple_unit_usage->first->data;
    CHECK(usage->rating_group == 4294967295 && chf.data->multiple_unit_usage->count == 1);
    OpenAPI_list_for_each(usage->used_unit_container, node)
        if (!n--)
            return node->data;
    return NULL;
}

static bool is_used(int n, const char *service_id, OpenAPI_mbs_delivery_method_e method, OpenAPI_trigger_type_e trigger)
{
    OpenAPI_used_unit_container_t *container = used(n);

    return container && container->p_du_container_information && container->trigger_timestamp && container->is_time &&
        trigger_in(container->triggers, 0) == trigger && container->local_sequence_number > 0 &&
        container->p_du_container_information->m_bs_delivery_method == method &&
        container->p_du_container_information->m_bs_session_id && container->p_du_container_information->m_bs_session_id->tmgi &&
        !strcmp(container->p_du_container_information->m_bs_session_id->tmgi->mbs_service_id, service_id);
}

static OpenAPI_pdu_session_information_t *pdu_session_told(void)
{
    ogs_assert(chf.data && chf.data->p_du_session_charging_information);
    ogs_assert(chf.data->p_du_session_charging_information->pdu_session_information);
    return chf.data->p_du_session_charging_information->pdu_session_information;
}

static void put_volume(ogs_pfcp_tlv_urr_id_t *urr_id, ogs_tlv_octet_t *volume_measurement, uint8_t *buffer, int size,
        uint32_t id, uint64_t octets)
{
    ogs_pfcp_volume_measurement_t volume;

    memset(&volume, 0, sizeof(volume));
    volume.tovol = volume.dlvol = 1;
    volume.total_volume = volume.downlink_volume = octets;
    urr_id->presence = 1;
    urr_id->u32 = id;
    volume_measurement->presence = 1;
    CHECK(ogs_pfcp_build_volume_measurement(volume_measurement, &volume, buffer, size) > 0);
}

/* The UPF answers the removal of the rules, with the volume that each URR removed measured */
static void upf_answers_with_usage(smf_sess_t *sess, const uint64_t *octets, int num)
{
    static uint8_t buffer[4][64];
    n4_message_t *sent = last_n4(upf, sess->upf_n4_seid);
    ogs_pfcp_session_modification_response_t rsp;
    int i;

    ogs_assert(sent && num <= 4);
    memset(&rsp, 0, sizeof(rsp));
    rsp.cause.presence = 1;
    rsp.cause.u8 = OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
    for (i = 0; i < num; i++) {
        ogs_pfcp_tlv_remove_urr_t *remove = &sent->message->pfcp_session_modification_request.remove_urr[i];

        CHECK(remove->presence && remove->urr_id.presence);
        rsp.usage_report[i].presence = 1;
        put_volume(&rsp.usage_report[i].urr_id, &rsp.usage_report[i].volume_measurement, buffer[i], sizeof(buffer[i]),
                remove->urr_id.u32, octets[i]);
    }
    smf_5gc_n4_handle_session_modification_response(sess, sent->xact, &rsp);
}

/* The volume of the PDU session until its release */
static void upf_answers_the_deletion(smf_sess_t *sess, uint64_t octets)
{
    static uint8_t buffer[64];
    ogs_pfcp_session_deletion_response_t rsp;
    smf_mbs_assoc_t *assoc = ogs_list_first(&sess->mbs_assoc_list);
    smf_mbs_assoc_flow_t *flow = assoc ? ogs_list_first(&assoc->flow_list) : NULL;

    ogs_assert(flow && flow->urr);
    memset(&rsp, 0, sizeof(rsp));
    rsp.cause.presence = 1;
    rsp.cause.u8 = OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
    rsp.usage_report[0].presence = 1;
    put_volume(&rsp.usage_report[0].urr_id, &rsp.usage_report[0].volume_measurement, buffer, sizeof(buffer), flow->urr->id, octets);
    CHECK(smf_5gc_n4_handle_session_deletion_response(sess, STREAM, OGS_PFCP_DELETE_TRIGGER_UE_REQUESTED, &rsp) ==
            OGS_SBI_HTTP_STATUS_OK);
}

/* TS 29.502 V19.8.0 clause 5.2.2.3.27: the AMF asks for the release of the PDU session of an MBSR that is not authorized any more.
 * TS 23.502 V19.10.0 clause 4.3.4.2: the UE gets the PDU Session Release Command, so it is not as that of a duplicated session. */
static void test_release_for_an_mbsr_that_is_not_authorized(void)
{
    static const struct {
        OpenAPI_cause_e cause;
        int trigger, answers;
    } cases[] = {
        { OpenAPI_cause_REL_DUE_TO_MBSR_NOT_AUTHORIZED, OGS_PFCP_DELETE_TRIGGER_PCF_INITIATED, 1 },
        { OpenAPI_cause_REL_DUE_TO_DUPLICATE_SESSION_ID, OGS_PFCP_DELETE_TRIGGER_AMF_UPDATE_SM_CONTEXT, 0 },
    };
    unsigned int i;

    for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
        smf_sess_t *sess = pdu_session(1);
        OpenAPI_sm_context_update_data_t data;
        ogs_sbi_message_t message;
        smf_event_t *e = NULL;

        memset(&data, 0, sizeof(data));
        memset(&message, 0, sizeof(message));
        data.is_release = true;
        data.release = 1;
        data.cause = cases[i].cause;
        message.SmContextUpdateData = &data;
        while (ogs_queue_trypop(ogs_app()->queue, (void **)&e) == OGS_OK && e)
            ogs_event_free(e);
        CHECK(smf_nsmf_handle_update_sm_context(sess, STREAM, &message));
        CHECK(answer.count == cases[i].answers && (!answer.count || answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT));
        e = NULL;
        CHECK(ogs_queue_trypop(ogs_app()->queue, (void **)&e) == OGS_OK && e && e->h.id == SMF_EVT_SESSION_RELEASE &&
                e->sess_id == sess->id && e->h.sbi.state == cases[i].trigger && !e->h.sbi.data == (cases[i].answers == 1));
        if (e)
            ogs_event_free(e);
        remove_pdu_session(sess);
        end();
    }
}

/* TS 32.255 V19.7.0 table 5.2.1.4.1: the join and the leave are chargeable events that the CHF is told of at once, and the end
 * of the PDU session terminates the charging session. Clause 5.1.3: with the volume of 5GC Individual MBS traffic delivery. */
static void test_charging_of_the_individual_delivery(void)
{
    const uint64_t octets[2] = { 70000, 5000 };
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    uint8_t qfi[2];

    charging_on(CHF);
    joined_without_mbs_in_ran(sess, mbs_sess, qfi, NEW_TUNNEL);
    CHECK(answer.count > 0);
    CHECK(chf.count == 1 && sent_to("/nchf-convergedcharging/v3/chargingdata"));
    CHECK(chf.data->invocation_sequence_number == 1 && !strcmp(chf.data->subscriber_identifier, "imsi-001011234567801"));
    CHECK(chf.data->nf_consumer_identification->node_functionality == OpenAPI_node_functionality_SMF);
    CHECK(!strcmp(chf.data->supported_features, "400000") && !chf.data->triggers && !chf.data->multiple_unit_usage);
    CHECK(chf.data->notify_uri && strstr(chf.data->notify_uri, "/nchf-convergedcharging/v3/pdu-session-charging-notify/"));
    CHECK(pdu_session_told()->pdu_session_id == PSI && !strcmp(pdu_session_told()->dnn_id, "internet"));
    CHECK(pdu_session_told()->start_time && !pdu_session_told()->stop_time);
    CHECK(pdu_session_told()->_5_g_multicast_service &&
            pdu_session_told()->_5_g_multicast_service->m_bs_session_id_list->count == 1);

    chf_answers(OGS_SBI_HTTP_STATUS_CREATED, CREATED);
    CHECK(chf.count == 2 && sent_to(CHARGING_DATA_REF "/update"));
    CHECK(chf.data->invocation_sequence_number == 2 && event_told() == OpenAPI_trigger_type_JOIN_MULTICAST);
    CHECK(!chf.data->multiple_unit_usage && !chf.data->notify_uri);
    chf_answers(OGS_SBI_HTTP_STATUS_OK, CHF_RESPONSE(""));
    CHECK(chf.count == 2);

    /* the volume is known when the UPF has removed the rules */
    requested(sess, LEAVE, SERVICE_ID);
    CHECK(answer.count == 1 && chf.count == 2);
    upf_answers_with_usage(sess, octets, 2);
    CHECK(chf.count == 3 && sent_to(CHARGING_DATA_REF "/update"));
    CHECK(chf.data->invocation_sequence_number == 3 && event_told() == OpenAPI_trigger_type_LEAVE_MULTICAST);
    CHECK(is_used(0, SERVICE_ID, OpenAPI_mbs_delivery_method_INDIVIDUAL, OpenAPI_trigger_type_LEAVE_MULTICAST) && !used(1));
    CHECK(used(0) && used(0)->is_downlink_volume && used(0)->downlink_volume == 75000);
    CHECK(!pdu_session_told()->_5_g_multicast_service);
    chf_answers(OGS_SBI_HTTP_STATUS_OK, CHF_RESPONSE(""));

    /* it joins again, and the PDU session ends */
    joined_without_mbs_in_ran(sess, mbs_sess, qfi, NEW_TUNNEL);
    CHECK(chf.count == 4 && event_told() == OpenAPI_trigger_type_JOIN_MULTICAST);
    chf_answers(OGS_SBI_HTTP_STATUS_OK, CHF_RESPONSE(""));
    upf_answers_the_deletion(sess, 1234);
    remove_pdu_session(sess);
    CHECK(chf.count == 5 && sent_to(CHARGING_DATA_REF "/release"));
    CHECK(chf.data->invocation_sequence_number == 5 && event_told() == OpenAPI_trigger_type__FINAL);
    CHECK(is_used(0, SERVICE_ID, OpenAPI_mbs_delivery_method_INDIVIDUAL, OpenAPI_trigger_type__FINAL) && !used(1));
    CHECK(used(0) && used(0)->downlink_volume == 1234 && pdu_session_told()->stop_time);
    chf_answers(OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL);
    CHECK(chf.count == 5);

    end();
    charging_off();
}

/* TS 32.255 V19.7.0 clause 5.2.1.4: “MBS delivery method change”. The counts of each method are apart, and those of 5GC Shared MBS
 * traffic delivery have no volume. */
static void test_charging_of_a_change_of_delivery_method(void)
{
    const uint64_t octets[2] = { 100, 20 };
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    uint8_t qfi[2];

    charging_on(CHF);
    joined_without_mbs_in_ran(sess, mbs_sess, qfi, NEW_TUNNEL);
    chf_answers(OGS_SBI_HTTP_STATUS_CREATED, CREATED);
    chf_answers(OGS_SBI_HTTP_STATUS_OK, CHF_RESPONSE(""));

    path_switched(sess, WITH_MBS, "127.0.0.22", qfi, 2);
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);
    ran_modifies(sess, WITH_MBS, NULL, 0, NULL, 0);
    CHECK(chf.count == 2);
    upf_answers_with_usage(sess, octets, 2);
    CHECK(chf.count == 3 && event_told() == OpenAPI_trigger_type_MBS_DELIVERY_METHOD_CHANGE);
    CHECK(is_used(0, SERVICE_ID, OpenAPI_mbs_delivery_method_INDIVIDUAL, OpenAPI_trigger_type_MBS_DELIVERY_METHOD_CHANGE));
    CHECK(used(0) && used(0)->downlink_volume == 120 && !used(1));
    chf_answers(OGS_SBI_HTTP_STATUS_OK, CHF_RESPONSE(""));

    path_switched(sess, WITHOUT_MBS, "127.0.0.23", qfi, 2);
    upf_answers(sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, SAME_TUNNEL, 0);
    CHECK(chf.count == 4 && event_told() == OpenAPI_trigger_type_MBS_DELIVERY_METHOD_CHANGE);
    CHECK(is_used(0, SERVICE_ID, OpenAPI_mbs_delivery_method_SHARED, OpenAPI_trigger_type_MBS_DELIVERY_METHOD_CHANGE));
    CHECK(used(0) && !used(0)->is_downlink_volume);
    chf_answers(OGS_SBI_HTTP_STATUS_OK, CHF_RESPONSE(""));

    remove_pdu_session(sess);
    chf_answers(OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL);
    end();
    charging_off();
}

/* One charging session for the PDU session; the requests do not cross: what happens meanwhile goes with the next one */
static void test_charging_of_two_mbs_sessions(void)
{
    smf_sess_t *sess = pdu_session(1), *other = pdu_session(2);

    mbs_session(SERVICE_ID);
    mbs_session(OTHER_SERVICE_ID);
    charging_on(CHF);
    requested(sess, JOIN, SERVICE_ID);
    ran_modifies(sess, WITH_MBS, NULL, 0, NULL, 0);
    requested(sess, JOIN, OTHER_SERVICE_ID);
    ran_modifies(sess, WITH_MBS, NULL, 0, NULL, 0);
    CHECK(chf.count == 1);
    chf_answers(OGS_SBI_HTTP_STATUS_CREATED, CREATED);
    CHECK(chf.count == 2 && event_told() == OpenAPI_trigger_type_JOIN_MULTICAST);
    CHECK(pdu_session_told()->_5_g_multicast_service->m_bs_session_id_list->count == 2);

    requested(sess, LEAVE, SERVICE_ID);
    requested(sess, LEAVE, OTHER_SERVICE_ID);
    CHECK(chf.count == 2);
    chf_answers(OGS_SBI_HTTP_STATUS_OK, CHF_RESPONSE(""));
    CHECK(chf.count == 3 && event_told() == OpenAPI_trigger_type_LEAVE_MULTICAST);
    CHECK(is_used(0, SERVICE_ID, OpenAPI_mbs_delivery_method_SHARED, OpenAPI_trigger_type_LEAVE_MULTICAST));
    CHECK(is_used(1, OTHER_SERVICE_ID, OpenAPI_mbs_delivery_method_SHARED, OpenAPI_trigger_type_LEAVE_MULTICAST));
    CHECK(used(1) && used(1)->local_sequence_number == used(0)->local_sequence_number + 1);
    chf_answers(OGS_SBI_HTTP_STATUS_OK, CHF_RESPONSE(""));

    /* that of another UE is its own, and is opened although the PDU session ends before the answer */
    requested(other, JOIN, SERVICE_ID);
    CHECK(chf.count == 4 && sent_to("/nchf-convergedcharging/v3/chargingdata"));
    CHECK(!strcmp(chf.data->subscriber_identifier, "imsi-001011234567802"));
    remove_pdu_session(other);
    CHECK(chf.count == 4);
    chf_answers(OGS_SBI_HTTP_STATUS_CREATED, CREATED);
    CHECK(chf.count == 5 && sent_to(CHARGING_DATA_REF "/release") && used(0) != NULL);
    chf_answers(OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL);

    remove_pdu_session(sess);
    CHECK(chf.count == 6 && sent_to(CHARGING_DATA_REF "/release") && !used(0));
    chf_answers(OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL);
    end();
    charging_off();
}

/* TS 32.290 V19.5.0 clause 5.4.5: “The omitted triggers in the Triggers element shall be interpreted by the NF consumer as disabled.” A
 * deferred one is reported with the next request. */
static void test_charging_with_the_triggers_of_the_chf(void)
{
    smf_sess_t *sess = pdu_session(1);

    mbs_session(SERVICE_ID);
    charging_on(CHF);
    requested(sess, JOIN, SERVICE_ID);
    ran_modifies(sess, WITH_MBS, NULL, 0, NULL, 0);
    chf_answers(OGS_SBI_HTTP_STATUS_CREATED, CREATED);
    chf_answers(OGS_SBI_HTTP_STATUS_OK, CHF_RESPONSE(
                ",\"triggers\":[{\"triggerType\":\"LEAVE_MULTICAST\",\"triggerCategory\":\"DEFERRED_REPORT\"}]"));

    requested(sess, LEAVE, SERVICE_ID);
    CHECK(chf.count == 2);
    requested(sess, JOIN, SERVICE_ID);
    ran_modifies(sess, WITH_MBS, NULL, 0, NULL, 0);
    CHECK(chf.count == 2);
    remove_pdu_session(sess);
    CHECK(chf.count == 3 && sent_to(CHARGING_DATA_REF "/release"));
    CHECK(is_used(0, SERVICE_ID, OpenAPI_mbs_delivery_method_SHARED, OpenAPI_trigger_type_LEAVE_MULTICAST));
    CHECK(is_used(1, SERVICE_ID, OpenAPI_mbs_delivery_method_SHARED, OpenAPI_trigger_type__FINAL));
    chf_answers(OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL);
    end();
    charging_off();
}

/* The counts that the CHF did not take go with the next request, and the MBS session goes on */
static void test_charging_when_the_chf_fails(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    ogs_time_t wait = ogs_local_conf()->time.message.sbi.client_wait_duration;
    ogs_sbi_client_cb_f late_cb = NULL;
    void *late_cb_data = NULL;

    charging_on(CHF);
    requested(sess, JOIN, SERVICE_ID);
    ran_modifies(sess, WITH_MBS, NULL, 0, NULL, 0);
    chf_answers(OGS_SBI_HTTP_STATUS_CREATED, CREATED);
    chf_answers(OGS_SBI_HTTP_STATUS_OK, CHF_RESPONSE(""));

    /* no answer in time, and one that comes late */
    ogs_local_conf()->time.message.sbi.client_wait_duration = ogs_time_from_msec(20);
    requested(sess, LEAVE, SERVICE_ID);
    CHECK(chf.count == 3 && used(0) && !used(1));
    late_cb = chf.cb;
    late_cb_data = chf.cb_data;
    requested(sess, JOIN, SERVICE_ID);
    ran_modifies(sess, WITH_MBS, NULL, 0, NULL, 0);
    CHECK(chf.count == 3);
    ogs_msleep(40);
    run_timers();
    ogs_local_conf()->time.message.sbi.client_wait_duration = wait;
    CHECK(chf.count == 4 && event_told() == OpenAPI_trigger_type_JOIN_MULTICAST);
    CHECK(is_used(0, SERVICE_ID, OpenAPI_mbs_delivery_method_SHARED, OpenAPI_trigger_type_LEAVE_MULTICAST) && !used(1));

    late_cb(OGS_ERROR, NULL, late_cb_data);
    run_timers();
    requested(sess, LEAVE, SERVICE_ID);
    CHECK(chf.count == 4);

    /* an error, with the next counts behind */
    chf_answers(OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE, NULL);
    CHECK(chf.count == 5 && used(0) && used(1) && !used(2));
    CHECK(used(1) && used(0)->local_sequence_number < used(1)->local_sequence_number);

    /* TS 32.291: the CHF does not know the charging session */
    chf_answers(OGS_SBI_HTTP_STATUS_NOT_FOUND, NULL);
    requested(sess, JOIN, SERVICE_ID);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK && smf_mbs_sess_has_joined_ue(mbs_sess, sess->id));
    CHECK(chf.count == 5);
    remove_pdu_session(sess);
    CHECK(chf.count == 5);
    end();
    charging_off();
}

/* The multicast service goes on without charging, and the CHF is not asked again for the PDU session */
static void test_charging_when_the_chf_refuses(void)
{
    int i;

    for (i = 0; i < 4; i++) {
        smf_sess_t *sess = pdu_session(1);
        smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
        int count = 1;

        charging_on(CHF);
        chf.refuse_to_send = i == 2;
        requested(sess, JOIN, SERVICE_ID);
        CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK && smf_mbs_sess_has_joined_ue(mbs_sess, sess->id));
        if (i == 0) {
            chf_answers(OGS_SBI_HTTP_STATUS_FORBIDDEN, NULL);
        } else if (i == 1) {
            chf_answers(0, NULL);
        } else if (i == 2) {
            run_timers();
            count = 0;
        } else {
            /* TS 32.291 V19.7.0 table 6.1.8-1: a CHF without 5MBS_CH does not know the events of multicast */
            chf_answers(OGS_SBI_HTTP_STATUS_CREATED, CHF_RESPONSE(",\"supportedFeatures\":\"1\""));
            CHECK(chf.count == 2 && sent_to(CHARGING_DATA_REF "/release") && !used(0));
            chf_answers(OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL);
            count = 2;
        }
        chf.refuse_to_send = false;
        requested(sess, LEAVE, SERVICE_ID);
        requested(sess, JOIN, SERVICE_ID);
        CHECK(smf_mbs_sess_has_joined_ue(mbs_sess, sess->id));
        remove_pdu_session(sess);
        CHECK(chf.count == count);
        end();
        charging_off();
    }
}

static int chf_notifies(const char *id, const char *type)
{
    char *body = ogs_msprintf("{\"notificationType\":\"%s\"}", type);
    cJSON *item = cJSON_Parse(body);
    ogs_sbi_message_t message;

    ogs_assert(item);
    memset(&message, 0, sizeof(message));
    message.h.resource.component[1] = (char *)id;
    message.ChargingNotifyRequest = OpenAPI_charging_notify_request_parseFromJSON(item);
    ogs_assert(message.ChargingNotifyRequest);
    forget_messages();
    smf_pdu_charging_handle_notify(STREAM, &message);
    OpenAPI_charging_notify_request_free(message.ChargingNotifyRequest);
    cJSON_Delete(item);
    ogs_free(body);
    return answer.status;
}

/* TS 32.290 V19.5.0 clause 5.4.1: “The NF Service Consumer may receive a Charging Notify Request while not waiting for any Charging Data Response from the CHF. In this case the NF Service Consumer shall send a new Charging Data Request.”
 *
 * TS 32.290 V19.5.0 clause 5.4.4: “On reception of an abort notification, the NF consumer shall terminate the associated charging session by sending a Nchf_ConvergedCharging_Release.” */
static void test_charging_after_a_notification_of_the_chf(void)
{
    smf_sess_t *sess = pdu_session(1);
    smf_mbs_sess_t *mbs_sess = mbs_session(SERVICE_ID);
    char id[16] = "";

    charging_on(CHF);
    requested(sess, JOIN, SERVICE_ID);
    ran_modifies(sess, WITH_MBS, NULL, 0, NULL, 0);
    ogs_cpystrn(id, strrchr(chf.data->notify_uri, '/') + 1, sizeof(id));
    chf_answers(OGS_SBI_HTTP_STATUS_CREATED, CREATED);

    /* while a request is on its way none is sent */
    CHECK(chf_notifies(id, "REAUTHORIZATION") == OGS_SBI_HTTP_STATUS_NO_CONTENT && chf.count == 2);
    chf_answers(OGS_SBI_HTTP_STATUS_OK, CHF_RESPONSE(""));
    CHECK(chf.count == 2);
    CHECK(chf_notifies(id, "REAUTHORIZATION") == OGS_SBI_HTTP_STATUS_NO_CONTENT && chf.count == 3);
    CHECK(event_told() == OpenAPI_trigger_type_FORCED_REAUTHORISATION);
    CHECK(is_used(0, SERVICE_ID, OpenAPI_mbs_delivery_method_SHARED, OpenAPI_trigger_type_FORCED_REAUTHORISATION));
    chf_answers(OGS_SBI_HTTP_STATUS_OK, CHF_RESPONSE(""));

    CHECK(chf_notifies("999999", "ABORT_CHARGING") == OGS_SBI_HTTP_STATUS_NOT_FOUND && chf.count == 3);
    CHECK(chf_notifies(id, "ABORT_CHARGING") == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(chf.count == 4 && sent_to(CHARGING_DATA_REF "/release") && used(0) && !used(1));
    /* what happens until the answer is not charged */
    requested(sess, LEAVE, SERVICE_ID);
    requested(sess, JOIN, SERVICE_ID);
    chf_answers(OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL);
    CHECK(chf.count == 4 && smf_mbs_sess_has_joined_ue(mbs_sess, sess->id));
    CHECK(chf_notifies(id, "REAUTHORIZATION") == OGS_SBI_HTTP_STATUS_NOT_FOUND);

    remove_pdu_session(sess);
    CHECK(chf.count == 4);
    end();
    charging_off();
}

/* Without the URI of the CHF it is discovered at the NRF; the other requests go where its Location says */
static void test_charging_with_a_chf_of_the_nrf(void)
{
    smf_sess_t *sess = pdu_session(1);
    ogs_sbi_message_t message;
    cJSON *item = cJSON_Parse(CREATED);

    ogs_assert(item);
    mbs_session(SERVICE_ID);
    charging_on(NULL);
    requested(sess, JOIN, SERVICE_ID);
    CHECK(chf.count == 1 && chf.discovered == 1);

    memset(&message, 0, sizeof(message));
    message.res_status = OGS_SBI_HTTP_STATUS_CREATED;
    message.http.location = (char *)CHARGING_DATA_REF;
    message.ChargingDataResponse = OpenAPI_charging_data_response_parseFromJSON(item);
    smf_pdu_charging_create_answered(sess, &message);
    OpenAPI_charging_data_response_free(message.ChargingDataResponse);
    cJSON_Delete(item);
    CHECK(chf.count == 2 && chf.discovered == 1 && sent_to(CHARGING_DATA_REF "/update"));
    CHECK(event_told() == OpenAPI_trigger_type_JOIN_MULTICAST);
    chf_answers(OGS_SBI_HTTP_STATUS_OK, CHF_RESPONSE(""));

    remove_pdu_session(sess);
    chf_answers(OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL);
    end();
    charging_off();
}

static void test_charging_configuration(void)
{
    smf_sess_t *sess = NULL;

    CHECK(!smf_pdu_charging_configure(NULL, CHF));
    CHECK(!smf_pdu_charging_configure("0", CHF));
    CHECK(!smf_pdu_charging_configure("-1", CHF));
    CHECK(!smf_pdu_charging_configure("4294967296", CHF));
    CHECK(!smf_pdu_charging_configure("1x", CHF));
    CHECK(!smf_pdu_charging_configure("1", "127.0.0.21:7777"));
    CHECK(!smf_pdu_charging_configure("1", "http://"));
    CHECK(!smf_pdu_charging_configure("1", CHF "/chf"));

    /* off: nothing is sent */
    chf.count = 0;
    sess = pdu_session(1);
    mbs_session(SERVICE_ID);
    requested(sess, JOIN, SERVICE_ID);
    CHECK(chf.count == 0 && !sess->pdu_charging);
    remove_pdu_session(sess);
    end();
}

int main(void)
{
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }
    stream_init();

    test_join_gives_the_ue_and_the_ran_qos_flows();
    test_ran_without_mbs_starts_the_individual_delivery();
    test_leave_ends_the_individual_delivery();
    test_release_of_the_mbs_session_ends_the_individual_delivery();
    test_ran_refuses_the_leave();
    test_ran_refuses_the_removal();
    test_ran_with_mbs_gets_the_shared_delivery();
    test_qos_flow_refused_by_the_ran_gets_no_rules();
    test_two_mbs_sessions();
    test_many_associated_qos_flows();
    test_multicast_transport_over_n19mb();
    test_new_low_layer_ssm_after_a_relocation();
    test_nid_of_the_mbs_session();
    test_nid_of_an_mbs_session_with_the_same_tmgi();
    test_join_with_a_tmgi_without_the_plmn();
    test_rules_refused_by_the_upf();
    test_error_indication_on_the_n19mb_tunnel();
    test_another_n19mb_tunnel_of_the_same_upf();
    test_restoration_of_the_upf();
    test_deactivation_and_activation();
    test_n19mb_kept_while_inactive();
    test_join_of_an_inactive_mbs_session();
    test_change_of_the_qos_of_the_mbs_session();
    test_change_of_the_qos_refused_by_the_ran();
    test_user_plane_activation();
    test_xn_handover();
    test_xn_handover_between_nodes_with_mbs();
    test_n2_handover();
    test_n2_handover_refused_for_the_pdu_session();
    test_requests_that_are_not_handled();
    test_indirect_data_forwarding_without_pdrs();
    test_data_forwarding_is_of_one_handover();
    test_s5u_address_replaced();
    test_join_with_the_establishment();
    test_establishment_without_the_subscription_data();
    test_establishment_refused_by_the_ran();
    test_join_before_the_start_time();
    test_keys_go_to_the_ues_that_joined();
    test_mbs_assistance_information();
    test_mbs_assistance_information_that_comes_after_the_join();
    test_local_mbs_session_follows_the_area_of_interest();
    test_ue_goes_out_during_a_cancelled_handover();
    test_location_dependent_mbs_session_changes_part();
    test_grace_period_out_of_the_area();
    test_update_of_the_mbs_service_area();
    test_refused_subscription_to_the_new_area();
    test_location_without_the_subscription();
    test_subscription_of_another_amf_and_its_expiry();
    test_return_to_the_area_without_user_plane();
    test_move_to_eps_with_n26();
    test_pending_removal_of_a_ue_that_moves_to_eps();
    test_join_with_a_pending_removal();
    test_command_without_an_answer();
    test_command_that_ends();
    test_join_that_collides_with_a_command();
    test_move_to_eps_without_n26();
    test_without_the_policy_nothing_is_prepared();
    test_activation_tells_the_amf_where_to_page();
    test_release_for_an_mbsr_that_is_not_authorized();
    test_charging_of_the_individual_delivery();
    test_charging_of_a_change_of_delivery_method();
    test_charging_of_two_mbs_sessions();
    test_charging_with_the_triggers_of_the_chf();
    test_charging_when_the_chf_fails();
    test_charging_when_the_chf_refuses();
    test_charging_after_a_notification_of_the_chf();
    test_charging_with_a_chf_of_the_nrf();
    test_charging_configuration();

    printf("smf-individual: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
