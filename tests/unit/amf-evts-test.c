/*
 * Unit tests of the AMF (src/amf) as producer of Namf_EventExposure: presence in an Area Of Interest and location. The
 * requests are the JSON of a consumer, the notifications are read as they are sent to it, and the NGAP messages from the
 * write queue of the gNB.
 * Runs on its own with `meson test amf-evts`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "event.h"
#include "namf-evts.h"
#include "namf-handler.h"
#include "ngap-handler.h"
#include "gmm-handler.h"
#include "mbsr.h"
#include "metrics.h"
#include "bounded.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

/* What the consumer supports */
static const char *consumer_features = "0";

static const char *test_config =
    "logger:\n"
    "  level: error\n"
    "global:\n"
    "  max:\n"
    "    ue: 64\n"
    "amf:\n"
    "  sbi:\n"
    "    server:\n"
    "      - address: 127.0.0.5\n"
    "        port: 7777\n"
    "    client:\n"
    "      nrf:\n"
    "        - uri: http://127.0.0.201:7777\n"
    "  ngap:\n"
    "    server:\n"
    "      - address: 127.0.0.5\n"
    "  guami:\n"
    "    - plmn_id:\n"
    "        mcc: 999\n"
    "        mnc: 70\n"
    "      amf_id:\n"
    "        region: 2\n"
    "        set: 1\n"
    "  tai:\n"
    "    - plmn_id:\n"
    "        mcc: 999\n"
    "        mnc: 70\n"
    "      tac: [ 1, 2 ]\n"
    "  plmn_support:\n"
    "    - plmn_id:\n"
    "        mcc: 999\n"
    "        mnc: 70\n"
    "      s_nssai:\n"
    "        - sst: 1\n"
    "  security:\n"
    "    integrity_order : [ NIA2, NIA1, NIA0 ]\n"
    "    ciphering_order : [ NEA0, NEA1, NEA2 ]\n"
    "  network_name:\n"
    "    full: Open5GS\n"
    "  amf_name: open5gs-amf-test\n"
    "  time:\n"
    "    t3512:\n"
    "      value: 540\n";

static int amf_context_setup(void)
{
    char dir[] = "/tmp/amf-evts-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "amf-evts", "-c", path, NULL };

    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/amf.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs(test_config, fp);
    fclose(fp);

    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    unlink(path);
    rmdir(dir);

    if (ogs_app_parse_local_conf("amf") != OGS_OK) return OGS_ERROR;
    amf_metrics_init();
    ogs_sbi_context_init(OpenAPI_nf_type_AMF);
    amf_context_init();
    if (ogs_sbi_context_parse_config("amf", "nrf", "scp") != OGS_OK) return OGS_ERROR;
    if (amf_context_parse_config() != OGS_OK) return OGS_ERROR;
    return OGS_OK;
}

#define SUPI_1 "imsi-999700000000001"
#define SUPI_2 "imsi-999700000000002"
#define TAI(tac) "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"" tac "\"}"
#define NCGI(cell) "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"nrCellId\":\"" cell "\"}"
#define TAC_1 "000001"
#define TAC_2 "000002"
#define TAC_9 "000009"
#define AREA(tac) "{\"presenceInfo\":{\"praId\":\"" tac "\",\"trackingAreaList\":[" TAI(tac) "]}}"
#define PRESENCE(tac, flags) "{\"type\":\"PRESENCE_IN_AOI_REPORT\"," flags "\"areaList\":[" AREA(tac) "]}"
#define LOCATION(flags) "{\"type\":\"LOCATION_REPORT\"" flags "}"
#define NOW "\"immediateFlag\":true,"
#define ONE(supi) "\"supi\":\"" supi "\""
#define CONTINUOUS "\"options\":{\"trigger\":\"CONTINUOUS\",\"maxReports\":100}"
#define ONE_TIME "\"options\":{\"trigger\":\"ONE_TIME\"}"

static void set_tac(amf_gnb_t *gnb, uint32_t tac)
{
    gnb->num_of_supported_ta_list = 1;
    gnb->supported_ta_list[0].tac.v = tac;
    gnb->supported_ta_list[0].num_of_bplmn_list = 1;
    ogs_plmn_id_build(&gnb->supported_ta_list[0].bplmn_list[0].plmn_id, 999, 70, 2);
}

static amf_gnb_t *add_gnb(uint16_t port)
{
    ogs_sockaddr_t *addr = ogs_calloc(1, sizeof(*addr));
    amf_gnb_t *gnb = NULL;

    ogs_assert(addr);
    addr->ogs_sa_family = AF_INET;
    addr->ogs_sin_port = htobe16(port);
    gnb = amf_gnb_add(ogs_sock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP), addr);
    ogs_assert(gnb);
    gnb->max_num_of_ostreams = 2;
    set_tac(gnb, 1);
    return gnb;
}

/* A UE in the state it has once registered, with its context in the gNB, in the TA \p tac and the cell \p cell */
static amf_ue_t *add_ue(amf_gnb_t *gnb, uint64_t ran_ue_ngap_id, const char *supi, uint32_t tac, uint64_t cell)
{
    ran_ue_t *ran_ue = ran_ue_add(gnb, ran_ue_ngap_id);
    amf_ue_t *amf_ue = amf_ue_add(ran_ue);

    ogs_assert(amf_ue);
    amf_ue_associate_ran_ue(amf_ue, ran_ue);
    amf_ue_set_supi(amf_ue, (char *)supi);
    ran_ue->initial_context_setup_response_received = true;
    ogs_plmn_id_build(&amf_ue->nr_tai.plmn_id, 999, 70, 2);
    amf_ue->nr_tai.tac.v = tac;
    amf_ue->nr_cgi.plmn_id = amf_ue->nr_tai.plmn_id;
    amf_ue->nr_cgi.cell_id = cell;
    amf_ue->nr_cgi_gnb_id_length = 24;
    amf_ue->ue_location_timestamp = ogs_time_now();
    amf_ue->sm.state = (ogs_fsm_handler_t)gmm_state_registered;
    return amf_ue;
}

static void remove_ue(amf_ue_t *amf_ue)
{
    ran_ue_t *ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);

    amf_ue_remove(amf_ue);
    if (ran_ue)
        ran_ue_remove(ran_ue);
}

/* The UE goes to CM-IDLE */
static void release_ue(amf_ue_t *amf_ue)
{
    ran_ue_t *ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);

    amf_ue_deassociate_ran_ue(amf_ue, ran_ue);
    ran_ue_remove(ran_ue);
}

/* === The consumer === */

static struct {
    ogs_sbi_stream_common_t common;
} test_stream;
static ogs_sbi_server_t test_server;
static ogs_sbi_server_actions_t test_server_actions;
static int test_status;
static cJSON *answer;
static char subscription_id[64];

static bool test_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    const char *location = ogs_sbi_header_get(response->http.headers, "Location");

    test_status = response->status;
    cJSON_Delete(answer);
    answer = response->http.content ? cJSON_Parse(response->http.content) : NULL;
    if (location && strrchr(location, '/'))
        ogs_cpystrn(subscription_id, strrchr(location, '/') + 1, sizeof(subscription_id));
    ogs_sbi_response_free(response);
    return true;
}

static ogs_sbi_stream_t *test_stream_init(void)
{
    memset(&test_server_actions, 0, sizeof(test_server_actions));
    test_server_actions.send_response = test_send_response;
    memset(&test_server, 0, sizeof(test_server));
    test_server.actions = &test_server_actions;
    test_server.scheme = OpenAPI_uri_scheme_http;
    test_server.node.addr = ogs_list_empty(&ogs_sbi_self()->server_list) ? NULL :
        ((ogs_sbi_server_t *)ogs_list_first(&ogs_sbi_self()->server_list))->node.addr;
    memset(&test_stream, 0, sizeof(test_stream));
    test_stream.common.server = &test_server;
    test_status = 0;
    return (ogs_sbi_stream_t *)&test_stream;
}

static int request(const char *method, const char *id, const char *type, const char *body)
{
    ogs_sbi_request_t *http = ogs_sbi_request_new();
    ogs_sbi_stream_t *stream = test_stream_init();
    ogs_sbi_message_t message;

    http->h.method = ogs_strdup(method);
    http->h.uri = ogs_msprintf("/namf-evts/v1/subscriptions%s%s", id ? "/" : "", id ? id : "");
    if (body) {
        ogs_sbi_header_set(http->http.headers, OGS_SBI_CONTENT_TYPE, type);
        http->http.content = ogs_strdup(body);
        http->http.content_length = strlen(body);
    }
    ogs_assert(ogs_sbi_parse_request(&message, http) == OGS_OK);
    if (!strcmp(method, OGS_SBI_HTTP_METHOD_POST))
        amf_namf_evts_handle_create(stream, &message);
    else if (!strcmp(method, OGS_SBI_HTTP_METHOD_PATCH))
        amf_namf_evts_handle_update(stream, &message);
    else
        amf_namf_evts_handle_delete(stream, &message);
    ogs_sbi_message_free(&message);
    ogs_sbi_request_free(http);
    return test_status;
}

/* \p more: other attributes of the AmfEventSubscription */
static int subscribe(const char *target, const char *events, const char *more)
{
    char body[4096];

    ogs_snprintf(body, sizeof(body), "{\"subscription\":{\"eventList\":[%s],"
            "\"eventNotifyUri\":\"http://127.0.0.4:7777/notify\",\"notifyCorrelationId\":\"corr\","
            "\"nfId\":\"e8dd3f8c-0000-41f0-8f3d-000000000001\",%s%s%s},\"supportedFeatures\":\"%s\"}",
            events, target, more ? "," : "", more ? more : "", consumer_features);
    subscription_id[0] = '\0';
    return request(OGS_SBI_HTTP_METHOD_POST, NULL, OGS_SBI_CONTENT_JSON_TYPE, body);
}

static int patch(const char *body)
{
    return request(OGS_SBI_HTTP_METHOD_PATCH, subscription_id, OGS_SBI_CONTENT_PATCH_TYPE, body);
}

static int unsubscribe(void)
{
    return request(OGS_SBI_HTTP_METHOD_DELETE, subscription_id, NULL, NULL);
}

/* The notifications sent: how many, the last one, and the last one that told the id of a subscription */
static int num_notified;
static cJSON *notified;
static cJSON *changed;
static ogs_sbi_client_cb_f notified_cb;
static void *notified_data;

bool __wrap_ogs_sbi_send_request_to_client(
        ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb, ogs_sbi_request_t *request, void *data);
bool __wrap_ogs_sbi_send_request_to_client(
        ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb, ogs_sbi_request_t *request, void *data)
{
    num_notified++;
    cJSON_Delete(notified);
    notified = cJSON_Parse(request->http.content);
    if (cJSON_GetObjectItem(cJSON_GetArrayItem(cJSON_GetObjectItem(notified, "reportList"), 0), "subscriptionId")) {
        cJSON_Delete(changed);
        changed = cJSON_Duplicate(notified, true);
    }
    notified_cb = client_cb;
    notified_data = data;
    return true;
}

/* The consumer answers the last notification */
static void answer_notification(int status, const char *cause)
{
    ogs_sbi_message_t message;
    OpenAPI_problem_details_t problem;
    ogs_sbi_response_t *response = NULL;

    memset(&problem, 0, sizeof(problem));
    problem.cause = (char *)cause;
    memset(&message, 0, sizeof(message));
    if (cause) {
        message.http.content_type = (char *)"application/problem+json";
        message.ProblemDetails = &problem;
    }
    response = ogs_sbi_build_response(&message, status);
    response->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_POST);
    response->h.uri = ogs_strdup("http://127.0.0.4:7777/notify");
    notified_cb(OGS_OK, response, notified_data);
}

static cJSON *report(cJSON *json, int index)
{
    return cJSON_GetArrayItem(cJSON_GetObjectItem(json, "reportList"), index);
}

static int num_of_reports(cJSON *json)
{
    return json ? cJSON_GetArraySize(cJSON_GetObjectItem(json, "reportList")) : 0;
}

static bool is(cJSON *json, const char *name, const char *value)
{
    const char *string = cJSON_GetStringValue(cJSON_GetObjectItem(json, name));

    return string && strcmp(string, value) == 0;
}

/* The state of the area \p area of the report */
static bool presence_is(cJSON *report, int area, const char *state)
{
    return is(cJSON_GetObjectItem(cJSON_GetArrayItem(cJSON_GetObjectItem(report, "areaList"), area), "presenceInfo"),
            "presenceState", state);
}

static cJSON *nr_location(cJSON *report)
{
    return cJSON_GetObjectItem(cJSON_GetObjectItem(report, "location"), "nrLocation");
}

static int remaining(cJSON *report)
{
    cJSON *item = cJSON_GetObjectItem(cJSON_GetObjectItem(report, "state"), "remainReports");

    return item ? item->valueint : -1;
}

static int age(cJSON *report)
{
    cJSON *item = cJSON_GetObjectItem(nr_location(report), "ageOfLocationInformation");

    return item ? item->valueint : -1;
}

/* The time of the subscriptions passes: \p ms, at most, until something is notified */
static void wait_timers(int ms)
{
    int before = num_notified;

    for (; ms > 0 && num_notified == before; ms -= 10) {
        amf_event_t *e = NULL;

        ogs_msleep(10);
        ogs_timer_mgr_expire(ogs_app()->timer_mgr);
        while (ogs_queue_trypop(ogs_app()->queue, (void **)&e) == OGS_OK && e) {
            if (e->h.id == AMF_EVENT_EVTS_TIMER)
                amf_evts_timer_expired(e->evts_subscription_id);
            ogs_event_free(e);
            e = NULL;
        }
    }
}

/* === The gNB === */

/* The next LOCATION REPORTING CONTROL sent to the gNB; its Event Type, or -1 */
static NGAP_LocationReportingRequestType_t *location_request;
static ogs_ngap_message_t location_control;

static long next_location_request(amf_gnb_t *gnb)
{
    ogs_pkbuf_t *pkbuf = NULL;
    int i;

    if (location_request)
        ogs_ngap_free(&location_control);
    location_request = NULL;

    while ((pkbuf = ogs_list_first(&gnb->sctp.write_queue)) != NULL) {
        ogs_list_remove(&gnb->sctp.write_queue, pkbuf);
        memset(&location_control, 0, sizeof(location_control));
        ogs_assert(ogs_ngap_decode(&location_control, pkbuf) == OGS_OK);
        ogs_pkbuf_free(pkbuf);
        if (location_control.present == NGAP_NGAP_PDU_PR_initiatingMessage &&
                location_control.choice.initiatingMessage->procedureCode ==
                    NGAP_ProcedureCode_id_LocationReportingControl) {
            NGAP_LocationReportingControl_t *control =
                location_control.choice.initiatingMessage->value.choice.LocationReportingControl;

            for (i = 0; i < OGS_ASN_LIST_COUNT(control->protocolIEs); i++) {
                NGAP_LocationReportingControlIEs_t *ie = OGS_ASN_LIST_GET(control->protocolIEs, i);

                if (ie->id == NGAP_ProtocolIE_ID_id_LocationReportingRequestType)
                    location_request = ie->value.choice.LocationReportingRequestType;
            }
            ogs_assert(location_request);
            return location_request->eventType;
        }
        ogs_ngap_free(&location_control);
    }

    return -1;
}

static bool paging_sent(amf_gnb_t *gnb)
{
    ogs_pkbuf_t *pkbuf = ogs_list_first(&gnb->sctp.write_queue);
    ogs_ngap_message_t pdu;
    bool paging = false;

    if (!pkbuf)
        return false;
    ogs_list_remove(&gnb->sctp.write_queue, pkbuf);
    memset(&pdu, 0, sizeof(pdu));
    if (ogs_ngap_decode(&pdu, pkbuf) == OGS_OK)
        paging = pdu.present == NGAP_NGAP_PDU_PR_initiatingMessage &&
            pdu.choice.initiatingMessage->procedureCode == NGAP_ProcedureCode_id_Paging;
    ogs_ngap_free(&pdu);
    ogs_pkbuf_free(pkbuf);
    return paging;
}

/* Where the MBSR that serves the UE is, in the next LOCATION REPORT: its TAC and cell; 0: no MBSR */
static uint32_t mbsr_tac;
static uint64_t mbsr_cell;

static void add_location_of_mbsr(NGAP_UserLocationInformationNR_t *nr, ogs_5gs_tai_t tai, ogs_nr_cgi_t cgi)
{
    NGAP_ProtocolExtensionContainer_14713P459_t *extensions = CALLOC(1, sizeof(*extensions));
    NGAP_UserLocationInformationNR_ExtIEs_t *ie = CALLOC(1, sizeof(*ie));
    NGAP_MobileIAB_MTUserLocationInformation_t *location = CALLOC(1, sizeof(*location));

    tai.tac.v = mbsr_tac;
    cgi.cell_id = mbsr_cell;
    location->nRCGI = CALLOC(1, sizeof(*location->nRCGI));
    ogs_ngap_nr_cgi_to_ASN(&cgi, location->nRCGI);
    location->tAI = CALLOC(1, sizeof(*location->tAI));
    ogs_ngap_5gs_tai_to_ASN(&tai, location->tAI);
    ie->id = NGAP_ProtocolIE_ID_id_MobileIAB_MTUserLocationInformation;
    ie->criticality = NGAP_Criticality_ignore;
    ie->extensionValue.present =
        NGAP_UserLocationInformationNR_ExtIEs__extensionValue_PR_MobileIAB_MTUserLocationInformation;
    ie->extensionValue.choice.MobileIAB_MTUserLocationInformation = location;
    ASN_SEQUENCE_ADD(&extensions->list, ie);
    nr->iE_Extensions = (struct NGAP_ProtocolExtensionContainer *)extensions;
}

/* A LOCATION REPORT of the gNB, with the presence \p presence in the area \p ref_id if this is not 0 */
static void location_report(amf_gnb_t *gnb, amf_ue_t *amf_ue, uint32_t tac, uint64_t cell, long ref_id, long presence)
{
    ran_ue_t *ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    ogs_ngap_message_t pdu;
    NGAP_LocationReport_t *message = CALLOC(1, sizeof(*message));
    NGAP_LocationReportIEs_t *ie = NULL;
    NGAP_UserLocationInformationNR_t *nr = CALLOC(1, sizeof(*nr));
    ogs_5gs_tai_t tai = amf_ue->nr_tai;
    ogs_nr_cgi_t cgi = amf_ue->nr_cgi;

    tai.tac.v = tac;
    cgi.cell_id = cell;
    memset(&pdu, 0, sizeof(pdu));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = CALLOC(1, sizeof(NGAP_InitiatingMessage_t));
    pdu.choice.initiatingMessage->procedureCode = NGAP_ProcedureCode_id_LocationReport;
    pdu.choice.initiatingMessage->value.present = NGAP_InitiatingMessage__value_PR_LocationReport;
    pdu.choice.initiatingMessage->value.choice.LocationReport = message;
    message->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_LocationReport);

    ie = CALLOC(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID;
    ie->value.present = NGAP_LocationReportIEs__value_PR_AMF_UE_NGAP_ID;
    ie->value.choice.AMF_UE_NGAP_ID = CALLOC(1, sizeof(NGAP_AMF_UE_NGAP_ID_t));
    asn_uint642INTEGER(ie->value.choice.AMF_UE_NGAP_ID, ran_ue->amf_ue_ngap_id);
    ie = CALLOC(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID;
    ie->value.present = NGAP_LocationReportIEs__value_PR_RAN_UE_NGAP_ID;
    ie->value.choice.RAN_UE_NGAP_ID = CALLOC(1, sizeof(NGAP_RAN_UE_NGAP_ID_t));
    *ie->value.choice.RAN_UE_NGAP_ID = ran_ue->ran_ue_ngap_id;
    ie = CALLOC(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_UserLocationInformation;
    ie->value.present = NGAP_LocationReportIEs__value_PR_UserLocationInformation;
    ie->value.choice.UserLocationInformation = CALLOC(1, sizeof(NGAP_UserLocationInformation_t));
    ie->value.choice.UserLocationInformation->present = NGAP_UserLocationInformation_PR_userLocationInformationNR;
    ie->value.choice.UserLocationInformation->choice.userLocationInformationNR = nr;
    nr->nR_CGI = CALLOC(1, sizeof(*nr->nR_CGI));
    ogs_ngap_nr_cgi_to_ASN(&cgi, nr->nR_CGI);
    nr->tAI = CALLOC(1, sizeof(*nr->tAI));
    ogs_ngap_5gs_tai_to_ASN(&tai, nr->tAI);
    if (mbsr_tac)
        add_location_of_mbsr(nr, tai, cgi);
    if (ref_id) {
        NGAP_UEPresenceInAreaOfInterestItem_t *item = CALLOC(1, sizeof(*item));

        ie = CALLOC(1, sizeof(*ie));
        ASN_SEQUENCE_ADD(message->protocolIEs, ie);
        ie->id = NGAP_ProtocolIE_ID_id_UEPresenceInAreaOfInterestList;
        ie->value.present = NGAP_LocationReportIEs__value_PR_UEPresenceInAreaOfInterestList;
        ie->value.choice.UEPresenceInAreaOfInterestList = CALLOC(1, sizeof(NGAP_UEPresenceInAreaOfInterestList_t));
        item->locationReportingReferenceID = ref_id;
        item->uEPresence = presence;
        ASN_SEQUENCE_ADD(&ie->value.choice.UEPresenceInAreaOfInterestList->list, item);
    }

    ngap_handle_location_report(gnb, &pdu);
    ogs_ngap_free(&pdu);
}

/* The UE CONTEXT RELEASE COMPLETE of \p ran_ue, with the location of the UE \p age seconds ago */
static void release_complete(amf_gnb_t *gnb, ran_ue_t *ran_ue, ogs_5gs_tai_t tai, uint32_t tac, uint64_t cell, int age)
{
    ogs_ngap_message_t pdu;
    NGAP_UEContextReleaseComplete_t *message = CALLOC(1, sizeof(*message));
    NGAP_UEContextReleaseComplete_IEs_t *ie = NULL;
    NGAP_UserLocationInformationNR_t *nr = CALLOC(1, sizeof(*nr));
    ogs_nr_cgi_t cgi;

    memset(&cgi, 0, sizeof(cgi));
    cgi.plmn_id = tai.plmn_id;
    cgi.cell_id = cell;
    tai.tac.v = tac;
    memset(&pdu, 0, sizeof(pdu));
    pdu.present = NGAP_NGAP_PDU_PR_successfulOutcome;
    pdu.choice.successfulOutcome = CALLOC(1, sizeof(NGAP_SuccessfulOutcome_t));
    pdu.choice.successfulOutcome->procedureCode = NGAP_ProcedureCode_id_UEContextRelease;
    pdu.choice.successfulOutcome->value.present = NGAP_SuccessfulOutcome__value_PR_UEContextReleaseComplete;
    pdu.choice.successfulOutcome->value.choice.UEContextReleaseComplete = message;
    message->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_UEContextReleaseComplete);

    ie = CALLOC(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID;
    ie->value.present = NGAP_UEContextReleaseComplete_IEs__value_PR_AMF_UE_NGAP_ID;
    ie->value.choice.AMF_UE_NGAP_ID = CALLOC(1, sizeof(NGAP_AMF_UE_NGAP_ID_t));
    asn_uint642INTEGER(ie->value.choice.AMF_UE_NGAP_ID, ran_ue->amf_ue_ngap_id);
    ie = CALLOC(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_UserLocationInformation;
    ie->value.present = NGAP_UEContextReleaseComplete_IEs__value_PR_UserLocationInformation;
    ie->value.choice.UserLocationInformation = CALLOC(1, sizeof(NGAP_UserLocationInformation_t));
    ie->value.choice.UserLocationInformation->present = NGAP_UserLocationInformation_PR_userLocationInformationNR;
    ie->value.choice.UserLocationInformation->choice.userLocationInformationNR = nr;
    nr->nR_CGI = CALLOC(1, sizeof(*nr->nR_CGI));
    ogs_ngap_nr_cgi_to_ASN(&cgi, nr->nR_CGI);
    nr->tAI = CALLOC(1, sizeof(*nr->tAI));
    ogs_ngap_5gs_tai_to_ASN(&tai, nr->tAI);
    if (age) {
        uint32_t seconds = htobe32(ogs_time_ntp32_now() - age);

        nr->timeStamp = CALLOC(1, sizeof(*nr->timeStamp));
        ogs_asn_buffer_to_OCTET_STRING(&seconds, sizeof(seconds), nr->timeStamp);
    }

    ngap_handle_ue_context_release_complete(gnb, &pdu);
    ogs_ngap_free(&pdu);
}

static void location_failure(amf_gnb_t *gnb, amf_ue_t *amf_ue)
{
    ran_ue_t *ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    ogs_ngap_message_t pdu;
    NGAP_LocationReportingFailureIndication_t *message = CALLOC(1, sizeof(*message));
    NGAP_LocationReportingFailureIndicationIEs_t *ie = NULL;

    memset(&pdu, 0, sizeof(pdu));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = CALLOC(1, sizeof(NGAP_InitiatingMessage_t));
    pdu.choice.initiatingMessage->procedureCode = NGAP_ProcedureCode_id_LocationReportingFailureIndication;
    pdu.choice.initiatingMessage->value.present = NGAP_InitiatingMessage__value_PR_LocationReportingFailureIndication;
    pdu.choice.initiatingMessage->value.choice.LocationReportingFailureIndication = message;
    message->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_LocationReportingFailureIndication);
    ie = CALLOC(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID;
    ie->value.present = NGAP_LocationReportingFailureIndicationIEs__value_PR_AMF_UE_NGAP_ID;
    ie->value.choice.AMF_UE_NGAP_ID = CALLOC(1, sizeof(NGAP_AMF_UE_NGAP_ID_t));
    asn_uint642INTEGER(ie->value.choice.AMF_UE_NGAP_ID, ran_ue->amf_ue_ngap_id);
    ie = CALLOC(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID;
    ie->value.present = NGAP_LocationReportingFailureIndicationIEs__value_PR_RAN_UE_NGAP_ID;
    ie->value.choice.RAN_UE_NGAP_ID = CALLOC(1, sizeof(NGAP_RAN_UE_NGAP_ID_t));
    *ie->value.choice.RAN_UE_NGAP_ID = ran_ue->ran_ue_ngap_id;

    ngap_handle_location_reporting_failure_indication(gnb, &pdu);
    ogs_ngap_free(&pdu);
}

/* === Tests === */

/* TS 29.518 V19.8.0 clause 5.3.2.2.2 and table 6.2.7.3-1 */
static void test_rejected_subscriptions(amf_gnb_t *gnb)
{
    amf_ue_t *amf_ue = add_ue(gnb, 1, SUPI_1, 1, 0x100);

    CHECK(subscribe(ONE(SUPI_2), PRESENCE(TAC_1, NOW), CONTINUOUS) == OGS_SBI_HTTP_STATUS_FORBIDDEN);
    CHECK(is(answer, "cause", "UE_NOT_SERVED_BY_AMF"));
    CHECK(subscribe(ONE(SUPI_1), "{\"type\":\"TIMEZONE_REPORT\"}", CONTINUOUS) == OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED);
    CHECK(is(answer, "cause", "UNSUPPORTED_EVENT_TYPE"));
    CHECK(subscribe(ONE(SUPI_1) ",\"anyUE\":true", PRESENCE(TAC_1, NOW), CONTINUOUS) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(subscribe(ONE(SUPI_1), PRESENCE(TAC_1, NOW), "\"options\":{\"trigger\":\"CONTINUOUS\"}") ==
            OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(is(answer, "cause", "MANDATORY_IE_MISSING"));
    CHECK(subscribe(ONE(SUPI_1), LOCATION(""), "\"options\":{\"trigger\":\"PERIODIC\"}") ==
            OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(subscribe(ONE(SUPI_1), LOCATION(""), "\"options\":{\"trigger\":\"CONTINUOUS\","
                "\"expiry\":\"2020-01-01T00:00:00Z\"}") == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(subscribe(ONE(SUPI_1), "{\"type\":\"PRESENCE_IN_AOI_REPORT\"}", CONTINUOUS) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(num_notified == 0);

    /* of several events, those that can be subscribed are */
    CHECK(subscribe(ONE(SUPI_1), "{\"type\":\"TIMEZONE_REPORT\"}," PRESENCE(TAC_1, NOW), CONTINUOUS) ==
            OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItem(cJSON_GetObjectItem(answer, "subscription"), "eventList")) == 1);
    CHECK(is(answer, "supportedFeatures", "0"));
    CHECK(subscription_id[0]);
    CHECK(unsubscribe() == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(unsubscribe() == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK(is(answer, "cause", "SUBSCRIPTION_NOT_FOUND"));

    /* the features of both: ES3XX is the 4th one and IERSR the 5th one */
    consumer_features = "10000000F";
    CHECK(subscribe(ONE(SUPI_1), PRESENCE(TAC_1, NOW), CONTINUOUS) == OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(is(answer, "supportedFeatures", "8"));
    CHECK(unsubscribe() == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    consumer_features = "0";

    remove_ue(amf_ue);
}

/* The immediate report, and then a notification each time the UE enters or leaves the area */
static void test_presence_of_a_ue(amf_gnb_t *gnb)
{
    amf_ue_t *amf_ue = add_ue(gnb, 1, SUPI_1, 1, 0x100);

    num_notified = 0;
    CHECK(subscribe(ONE(SUPI_1), PRESENCE(TAC_1, NOW "\"refId\":3,"), CONTINUOUS) == OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(num_of_reports(answer) == 1);
    CHECK(presence_is(report(answer, 0), 0, "IN_AREA"));
    CHECK(is(report(answer, 0), "supi", SUPI_1));
    CHECK(cJSON_GetObjectItem(report(answer, 0), "refId") && cJSON_GetObjectItem(report(answer, 0), "refId")->valueint == 3);
    CHECK(num_notified == 0);

    amf_evts_ue_changed(amf_ue);                /* nothing new */
    CHECK(num_notified == 0);
    amf_ue->nr_tai.tac.v = 2;
    amf_evts_ue_changed(amf_ue);
    CHECK(num_notified == 1);
    CHECK(is(notified, "notifyCorrelationId", "corr"));
    CHECK(presence_is(report(notified, 0), 0, "OUT_OF_AREA"));
    amf_ue->nr_tai.tac.v = 1;
    amf_evts_ue_changed(amf_ue);
    CHECK(num_notified == 2 && presence_is(report(notified, 0), 0, "IN_AREA"));

    /* in CM-IDLE, the area is a part of the Registration Area */
    release_ue(amf_ue);
    CHECK(num_notified == 3 && presence_is(report(notified, 0), 0, "UNKNOWN"));

    /* the UE context goes away, and the subscription with it */
    remove_ue(amf_ue);
    CHECK(num_notified == 3);
    CHECK(unsubscribe() == OGS_SBI_HTTP_STATUS_NOT_FOUND);
}

/* TS 23.502 V19.10.0 clause D.1: in CM-IDLE, by the Registration Area */
static void test_presence_in_cm_idle(amf_gnb_t *gnb)
{
    amf_ue_t *amf_ue = add_ue(gnb, 1, SUPI_1, 1, 0x100);

    release_ue(amf_ue);
    num_notified = 0;
    CHECK(subscribe(ONE(SUPI_1), "{\"type\":\"PRESENCE_IN_AOI_REPORT\"," NOW "\"areaList\":["
                "{\"presenceInfo\":{\"trackingAreaList\":[" TAI(TAC_1) "," TAI(TAC_2) "]}}," AREA(TAC_9) "," AREA(TAC_1)
                "]}", CONTINUOUS) == OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(presence_is(report(answer, 0), 0, "IN_AREA"));
    CHECK(presence_is(report(answer, 0), 1, "OUT_OF_AREA"));
    CHECK(presence_is(report(answer, 0), 2, "UNKNOWN"));

    /* deregistered: nothing is known; only what changes is reported */
    amf_ue->sm.state = (ogs_fsm_handler_t)gmm_state_de_registered;
    amf_evts_ue_changed(amf_ue);
    CHECK(num_notified == 1);
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItem(report(notified, 0), "areaList")) == 2);
    CHECK(presence_is(report(notified, 0), 0, "UNKNOWN") && presence_is(report(notified, 0), 1, "UNKNOWN"));

    remove_ue(amf_ue);
}

/* Without the immediateFlag the first report is notified. ONE_TIME, maxReports and the answers of the consumer end the
 * subscription. */
static void test_end_of_the_reports(amf_gnb_t *gnb)
{
    amf_ue_t *amf_ue = add_ue(gnb, 1, SUPI_1, 1, 0x100);

    num_notified = 0;
    CHECK(subscribe(ONE(SUPI_1), PRESENCE(TAC_1, ""), ONE_TIME) == OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(num_of_reports(answer) == 0);
    CHECK(num_notified == 1 && presence_is(report(notified, 0), 0, "IN_AREA"));
    CHECK(cJSON_IsFalse(cJSON_GetObjectItem(cJSON_GetObjectItem(report(notified, 0), "state"), "active")));
    CHECK(unsubscribe() == OGS_SBI_HTTP_STATUS_NOT_FOUND);

    /* in the answer: no more reports, and an immediate expiry */
    CHECK(subscribe(ONE(SUPI_1), PRESENCE(TAC_1, NOW), NULL) == OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(num_of_reports(answer) == 1);
    CHECK(cJSON_GetObjectItem(cJSON_GetObjectItem(cJSON_GetObjectItem(answer, "subscription"), "options"), "expiry"));
    CHECK(num_notified == 1);
    CHECK(unsubscribe() == OGS_SBI_HTTP_STATUS_NOT_FOUND);

    CHECK(subscribe(ONE(SUPI_1), PRESENCE(TAC_1, NOW),
                "\"options\":{\"trigger\":\"CONTINUOUS\",\"maxReports\":2}") == OGS_SBI_HTTP_STATUS_CREATED);
    amf_ue->nr_tai.tac.v = 2;
    amf_evts_ue_changed(amf_ue);
    CHECK(num_notified == 2);
    amf_ue->nr_tai.tac.v = 1;
    amf_evts_ue_changed(amf_ue);
    CHECK(num_notified == 2);
    CHECK(unsubscribe() == OGS_SBI_HTTP_STATUS_NOT_FOUND);

    /* TS 29.518 V19.8.0 clause 5.3.2.4.1 */
    CHECK(subscribe(ONE(SUPI_1), PRESENCE(TAC_1, ""), CONTINUOUS) == OGS_SBI_HTTP_STATUS_CREATED);
    answer_notification(OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, NULL);
    CHECK(unsubscribe() == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(subscribe(ONE(SUPI_1), PRESENCE(TAC_1, ""), CONTINUOUS) == OGS_SBI_HTTP_STATUS_CREATED);
    answer_notification(OGS_SBI_HTTP_STATUS_BAD_REQUEST, "RESOURCE_CONTEXT_NOT_FOUND");
    CHECK(unsubscribe() == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK(subscribe(ONE(SUPI_1), PRESENCE(TAC_1, ""), CONTINUOUS) == OGS_SBI_HTTP_STATUS_CREATED);
    answer_notification(OGS_SBI_HTTP_STATUS_NOT_FOUND, NULL);
    CHECK(unsubscribe() == OGS_SBI_HTTP_STATUS_NOT_FOUND);

    remove_ue(amf_ue);
}

/* TS 29.518 V19.8.0 clause 5.3.1.2: of any UE, those in the area and then the changes; of a group, all its members */
static void test_presence_of_several_ues(amf_gnb_t *gnb)
{
    amf_ue_t *first = add_ue(gnb, 1, SUPI_1, 1, 0x100), *second = add_ue(gnb, 2, SUPI_2, 2, 0x100);

    num_notified = 0;
    CHECK(subscribe("\"anyUE\":true", PRESENCE(TAC_1, NOW), CONTINUOUS) == OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(num_of_reports(answer) == 1);
    CHECK(is(report(answer, 0), "supi", SUPI_1) && cJSON_IsTrue(cJSON_GetObjectItem(report(answer, 0), "anyUe")));
    amf_evts_ue_changed(second);
    CHECK(num_notified == 0);
    second->nr_tai.tac.v = 1;
    amf_evts_ue_changed(second);
    CHECK(num_notified == 1 && num_of_reports(notified) == 1);
    CHECK(is(report(notified, 0), "supi", SUPI_2) && presence_is(report(notified, 0), 0, "IN_AREA"));
    CHECK(unsubscribe() == OGS_SBI_HTTP_STATUS_NO_CONTENT);

    /* nobody in the area */
    CHECK(subscribe("\"anyUE\":true", PRESENCE(TAC_9, NOW), CONTINUOUS) == OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(num_of_reports(answer) == 1 && presence_is(report(answer, 0), 0, "IN_AREA"));
    CHECK(cJSON_IsTrue(cJSON_GetObjectItem(report(answer, 0), "anyUe")) &&
            !cJSON_GetObjectItem(report(answer, 0), "supi"));
    CHECK(unsubscribe() == OGS_SBI_HTTP_STATUS_NO_CONTENT);

    /* a group without members here, and with them */
    second->nr_tai.tac.v = 2;
    CHECK(subscribe("\"groupId\":\"00000001-999-70-0A\"", PRESENCE(TAC_1, NOW), CONTINUOUS) ==
            OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(num_of_reports(answer) == 0);
    CHECK(unsubscribe() == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    first->internal_group_id[first->num_of_internal_group_id++] = ogs_strdup("00000001-999-70-0A");
    second->internal_group_id[second->num_of_internal_group_id++] = ogs_strdup("00000001-999-70-0A");
    CHECK(subscribe("\"groupId\":\"00000001-999-70-0A\"", PRESENCE(TAC_1, NOW), CONTINUOUS) ==
            OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(num_of_reports(answer) == 2);
    CHECK(unsubscribe() == OGS_SBI_HTTP_STATUS_NO_CONTENT);

    remove_ue(first);
    remove_ue(second);
}

/* The indexes that are not of the eventList; the first one leaves the list without what it removes later */
static bool wrong_indexes(void)
{
    static const char *const operations[] = {
        "{\"op\":\"remove\",\"path\":\"/eventList/0\"},{\"op\":\"remove\",\"path\":\"/eventList/4294967295\"},"
            "{\"op\":\"add\",\"path\":\"/eventList/-\",\"value\":" PRESENCE(TAC_1, "") "},"
            "{\"op\":\"add\",\"path\":\"/eventList/-\",\"value\":" PRESENCE(TAC_1, "") "}",
        "{\"op\":\"replace\",\"path\":\"/eventList/4294967296\",\"value\":" PRESENCE(TAC_2, "") "}",
        "{\"op\":\"replace\",\"path\":\"/eventList/00\",\"value\":" PRESENCE(TAC_2, "") "}",
        "{\"op\":\"replace\",\"path\":\"/eventList/1\",\"value\":" PRESENCE(TAC_2, "") "}",
        "{\"op\":\"replace\",\"path\":\"/eventList/\",\"value\":" PRESENCE(TAC_2, "") "}",
    };
    int i;

    for (i = 0; i < (int)OGS_ARRAY_SIZE(operations); i++) {
        char *body = ogs_msprintf("[%s]", operations[i]);

        CHECK(patch(body) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
        ogs_free(body);
    }
    CHECK(patch("[{\"op\":\"add\",\"path\":\"/eventList/1\",\"value\":" PRESENCE(TAC_1, "") "}]") == OGS_SBI_HTTP_STATUS_OK);
    return !failures;
}

/* The PATCH of the events and of the expiry */
static void test_update(amf_gnb_t *gnb)
{
    amf_ue_t *amf_ue = add_ue(gnb, 1, SUPI_1, 1, 0x100);

    num_notified = 0;
    CHECK(subscribe(ONE(SUPI_1), PRESENCE(TAC_1, NOW), CONTINUOUS) == OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(patch("[{\"op\":\"replace\",\"path\":\"/eventList/0\",\"value\":" PRESENCE(TAC_2, NOW) "}]") ==
            OGS_SBI_HTTP_STATUS_OK);
    CHECK(num_of_reports(answer) == 1 && presence_is(report(answer, 0), 0, "OUT_OF_AREA"));
    amf_ue->nr_tai.tac.v = 2;
    amf_evts_ue_changed(amf_ue);
    CHECK(num_notified == 1 && num_of_reports(notified) == 1 && presence_is(report(notified, 0), 0, "IN_AREA"));

    CHECK(patch("[{\"op\":\"add\",\"path\":\"/eventList/-\",\"value\":" PRESENCE(TAC_1, "") "}]") ==
            OGS_SBI_HTTP_STATUS_OK);
    CHECK(num_of_reports(answer) == 0);
    CHECK(num_notified == 2 && num_of_reports(notified) == 1 && presence_is(report(notified, 0), 0, "OUT_OF_AREA"));
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItem(cJSON_GetObjectItem(answer, "subscription"), "eventList")) == 2);
    CHECK(patch("[{\"op\":\"remove\",\"path\":\"/eventList/0\"}]") == OGS_SBI_HTTP_STATUS_OK);
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItem(cJSON_GetObjectItem(answer, "subscription"), "eventList")) == 1);

    CHECK(is_bounded(wrong_indexes));
    /* nothing of a wrong patch is applied */
    CHECK(patch("[{\"op\":\"remove\",\"path\":\"/eventList/0\"}]") == OGS_SBI_HTTP_STATUS_FORBIDDEN);
    CHECK(patch("[{\"op\":\"replace\",\"path\":\"/eventList/7\",\"value\":" PRESENCE(TAC_2, NOW) "}]") ==
            OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(patch("[{\"op\":\"replace\",\"path\":\"/eventList/0\",\"value\":{\"type\":\"TIMEZONE_REPORT\"}}]") ==
            OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED);
    amf_ue->nr_tai.tac.v = 1;
    amf_evts_ue_changed(amf_ue);
    CHECK(num_notified == 3 && num_of_reports(notified) == 1 && presence_is(report(notified, 0), 0, "IN_AREA"));

    CHECK(patch("[{\"op\":\"replace\",\"path\":\"/options/expiry\",\"value\":\"2099-01-01T00:00:00Z\"}]") ==
            OGS_SBI_HTTP_STATUS_OK);
    CHECK(is(cJSON_GetObjectItem(cJSON_GetObjectItem(answer, "subscription"), "options"), "expiry",
                "2099-01-01T00:00:00Z"));
    CHECK(unsubscribe() == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(patch("[{\"op\":\"remove\",\"path\":\"/eventList/0\"}]") == OGS_SBI_HTTP_STATUS_NOT_FOUND);

    remove_ue(amf_ue);
}

/* TS 23.502 V19.10.0 clause 4.10: the gNB follows the UE in an area whose border it can cross without the AMF knowing */
static void test_ng_ran_reports_the_presence(amf_gnb_t *gnb)
{
    amf_ue_t *amf_ue = add_ue(gnb, 1, SUPI_1, 1, 0x100);
    long first, second;

    while (next_location_request(gnb) != -1)
        ;
    num_notified = 0;

    /* the Registration Area decides: nothing is asked */
    CHECK(subscribe(ONE(SUPI_1), PRESENCE(TAC_9, NOW), CONTINUOUS) == OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(next_location_request(gnb) == -1);
    CHECK(unsubscribe() == OGS_SBI_HTTP_STATUS_NO_CONTENT);

    CHECK(subscribe(ONE(SUPI_1), "{\"type\":\"PRESENCE_IN_AOI_REPORT\"," NOW "\"areaList\":["
                "{\"presenceInfo\":{\"trackingAreaList\":[" TAI(TAC_1) "," TAI(TAC_9) "]}},"
                "{\"presenceInfo\":{\"ncgiList\":[" NCGI("000000200") "]}}]}", CONTINUOUS) == OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(next_location_request(gnb) == NGAP_EventType_ue_presence_in_area_of_interest);
    CHECK(location_request && location_request->areaOfInterestList && location_request->areaOfInterestList->list.count == 2);
    if (!location_request || !location_request->areaOfInterestList)
        return;
    CHECK(location_request->areaOfInterestList->list.array[0]->areaOfInterest->areaOfInterestTAIList->list.count == 1);
    CHECK(location_request->areaOfInterestList->list.array[1]->areaOfInterest->areaOfInterestCellList->list.count == 1);
    first = location_request->areaOfInterestList->list.array[0]->locationReportingReferenceID;
    second = location_request->areaOfInterestList->list.array[1]->locationReportingReferenceID;
    CHECK(first != second);
    amf_evts_ue_changed(amf_ue);
    CHECK(next_location_request(gnb) == -1);

    location_report(gnb, amf_ue, 1, 0x200, second, NGAP_UEPresence_in);
    CHECK(num_notified == 1);
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItem(report(notified, 0), "areaList")) == 1);
    CHECK(presence_is(report(notified, 0), 0, "IN_AREA"));
    CHECK(is(cJSON_GetObjectItem(nr_location(report(notified, 0)), "ncgi"), "nrCellId", "000000200"));
    location_report(gnb, amf_ue, 1, 0x200, second, NGAP_UEPresence_unknown);
    CHECK(num_notified == 2 && presence_is(report(notified, 0), 0, "UNKNOWN"));

    /* the gNB refuses: back to the location the AMF knows, and nothing else is asked */
    location_failure(gnb, amf_ue);
    CHECK(num_notified == 3 && presence_is(report(notified, 0), 0, "IN_AREA"));
    CHECK(next_location_request(gnb) == -1);
    CHECK(unsubscribe() == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(next_location_request(gnb) == -1);
    remove_ue(amf_ue);

    /* it stops with the subscription, all the areas at once */
    amf_ue = add_ue(gnb, 1, SUPI_1, 1, 0x100);
    CHECK(subscribe(ONE(SUPI_1), "{\"type\":\"PRESENCE_IN_AOI_REPORT\"," NOW "\"areaList\":[" AREA(TAC_1) "," AREA(TAC_2)
                "]}", CONTINUOUS) == OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(next_location_request(gnb) == NGAP_EventType_ue_presence_in_area_of_interest);
    CHECK(unsubscribe() == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(next_location_request(gnb) == NGAP_EventType_stop_ue_presence_in_area_of_interest);
    CHECK(location_request && location_request->locationReportingReferenceIDToBeCancelled &&
            location_request->iE_Extensions);
    remove_ue(amf_ue);
}

/* TS 23.502 V19.10.0 clause D.1: “In the case the UE is served by a MBSR, the AMF may consider the additional ULI provided by the NG-RAN node (as defined in clause 5.35A.6 of TS 23.501 [2]) when determining the UE presence in Area of Interest.” */
static void test_presence_of_a_ue_that_an_mbsr_serves(amf_gnb_t *gnb)
{
    amf_ue_t *amf_ue = add_ue(gnb, 1, SUPI_1, 1, 0x100);
    int of_the_mbsr;

    for (of_the_mbsr = 0; of_the_mbsr < 2; of_the_mbsr++) {
        amf_self()->mbsr.locates_its_ues = of_the_mbsr;
        location_report(gnb, amf_ue, 1, 0x100, 0, 0);
        CHECK(subscribe(ONE(SUPI_1), "{\"type\":\"PRESENCE_IN_AOI_REPORT\"," NOW "\"areaList\":[" AREA(TAC_2) ","
                    "{\"presenceInfo\":{\"ncgiList\":[" NCGI("000000200") "]}}," AREA(TAC_1) "]}", CONTINUOUS) ==
                OGS_SBI_HTTP_STATUS_CREATED);
        CHECK(presence_is(report(answer, 0), 0, "OUT_OF_AREA") && presence_is(report(answer, 0), 1, "OUT_OF_AREA"));
        CHECK(presence_is(report(answer, 0), 2, "IN_AREA"));

        /* the MBSR gets into the TA of the first area, and into the cell of the second one */
        num_notified = 0;
        mbsr_tac = 2;
        mbsr_cell = 0x300;
        location_report(gnb, amf_ue, 1, 0x100, 0, 0);
        CHECK(num_notified == of_the_mbsr);
        CHECK(!of_the_mbsr || (presence_is(report(notified, 0), 0, "IN_AREA") &&
                    cJSON_GetArraySize(cJSON_GetObjectItem(report(notified, 0), "areaList")) == 1));
        mbsr_tac = 3;
        mbsr_cell = 0x200;
        location_report(gnb, amf_ue, 1, 0x100, 0, 0);
        CHECK(num_notified == 2 * of_the_mbsr);
        CHECK(!of_the_mbsr || (presence_is(report(notified, 0), 0, "OUT_OF_AREA") &&
                    presence_is(report(notified, 0), 1, "IN_AREA")));

        /* the UE leaves the MBSR */
        mbsr_tac = 0;
        location_report(gnb, amf_ue, 1, 0x100, 0, 0);
        CHECK(num_notified == 3 * of_the_mbsr);
        CHECK(!of_the_mbsr || presence_is(report(notified, 0), 0, "OUT_OF_AREA"));
        CHECK(unsubscribe() == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    }
    amf_self()->mbsr.locates_its_ues = false;
    while (next_location_request(gnb) >= 0)
        ;
    remove_ue(amf_ue);
}

/* TS 29.518 V19.8.0 clause 5.3.2.2.2: the immediate report has the last known location; without the immediateFlag the
 * current one is notified, asked from the gNB or, in CM-IDLE, with paging */
static void test_location_of_a_ue(amf_gnb_t *gnb)
{
    amf_ue_t *amf_ue = add_ue(gnb, 1, SUPI_1, 1, 0x100);

    next_location_request(gnb);
    num_notified = 0;
    amf_ue->ue_location_timestamp -= ogs_time_from_sec(300);

    CHECK(subscribe(ONE(SUPI_1), LOCATION(",\"immediateFlag\":true"), NULL) == OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(age(report(answer, 0)) == 5);
    CHECK(next_location_request(gnb) == -1);

    CHECK(subscribe(ONE(SUPI_1), LOCATION(""), ONE_TIME) == OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(num_of_reports(answer) == 0 && num_notified == 0);
    CHECK(next_location_request(gnb) == NGAP_EventType_direct);
    location_report(gnb, amf_ue, 2, 0x300, 0, 0);
    CHECK(num_notified == 1 && age(report(notified, 0)) == 0);
    CHECK(is(cJSON_GetObjectItem(nr_location(report(notified, 0)), "ncgi"), "nrCellId", "000000300"));
    CHECK(unsubscribe() == OGS_SBI_HTTP_STATUS_NOT_FOUND);

    /* each change of cell, not less than minInterval after the last report */
    CHECK(subscribe(ONE(SUPI_1), LOCATION(",\"immediateFlag\":true,\"minInterval\":1,\"locationFilterList\":[\"CELL_ID\"]"),
                CONTINUOUS) == OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(next_location_request(gnb) == NGAP_EventType_change_of_serve_cell);
    location_report(gnb, amf_ue, 2, 0x300, 0, 0);
    CHECK(num_notified == 1);
    location_report(gnb, amf_ue, 2, 0x400, 0, 0);
    CHECK(num_notified == 1);
    wait_timers(3000);
    CHECK(num_notified == 2);
    CHECK(is(cJSON_GetObjectItem(nr_location(report(notified, 0)), "ncgi"), "nrCellId", "000000400"));
    CHECK(unsubscribe() == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(next_location_request(gnb) == NGAP_EventType_stop_change_of_serve_cell);

    /* in CM-IDLE the UE is paged; it does not answer */
    release_ue(amf_ue);
    num_notified = 0;
    CHECK(subscribe(ONE(SUPI_1), LOCATION(""), ONE_TIME) == OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(paging_sent(gnb) && num_notified == 0);
    amf_evts_ue_not_located(amf_ue);
    CHECK(num_notified == 1 && age(report(notified, 0)) > 0);
    CHECK(unsubscribe() == OGS_SBI_HTTP_STATUS_NOT_FOUND);

    remove_ue(amf_ue);
}

/* TS 23.502 V19.10.0 clause 4.2.6: the N2 UE Context Release Complete has the location of the UE and its age */
static void test_location_at_the_release(amf_gnb_t *gnb)
{
    amf_ue_t *amf_ue = add_ue(gnb, 1, SUPI_1, 1, 0x100);
    ran_ue_t *ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id), *old_ran_ue = NULL;

    num_notified = 0;
    CHECK(subscribe(ONE(SUPI_1), PRESENCE(TAC_1, NOW), CONTINUOUS) == OGS_SBI_HTTP_STATUS_CREATED);
    ran_ue->ue_ctx_rel_action = NGAP_UE_CTX_REL_NG_REMOVE_AND_UNLINK;
    release_complete(gnb, ran_ue, amf_ue->nr_tai, 2, 0x500, 0);
    CHECK(amf_ue->ran_ue_id == OGS_INVALID_POOL_ID);
    CHECK(amf_ue->nr_tai.tac.v == 2 && amf_ue->nr_cgi.cell_id == 0x500);
    CHECK(num_notified >= 1);
    CHECK(unsubscribe() == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    remove_ue(amf_ue);

    /* the last known one, of an hour ago */
    amf_ue = add_ue(gnb, 1, SUPI_1, 1, 0x100);
    ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    ran_ue->ue_ctx_rel_action = NGAP_UE_CTX_REL_NG_REMOVE_AND_UNLINK;
    release_complete(gnb, ran_ue, amf_ue->nr_tai, 2, 0x500, 3600);
    CHECK(amf_ue->nr_cgi.cell_id == 0x500);
    CHECK(ogs_time_now() - amf_ue->ue_location_timestamp >= ogs_time_from_sec(3599) &&
            ogs_time_now() - amf_ue->ue_location_timestamp <= ogs_time_from_sec(3602));
    remove_ue(amf_ue);

    /* a TAI that the AMF does not serve, which does not stop the release */
    amf_ue = add_ue(gnb, 1, SUPI_1, 1, 0x100);
    ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    ran_ue->ue_ctx_rel_action = NGAP_UE_CTX_REL_NG_REMOVE_AND_UNLINK;
    release_complete(gnb, ran_ue, amf_ue->nr_tai, 0x777, 0x500, 0);
    CHECK(amf_ue->ran_ue_id == OGS_INVALID_POOL_ID);
    CHECK(amf_ue->nr_tai.tac.v == 1 && amf_ue->nr_cgi.cell_id == 0x100);
    remove_ue(amf_ue);

    /* the NG connection that the UE has left */
    amf_ue = add_ue(gnb, 1, SUPI_1, 1, 0x100);
    old_ran_ue = ran_ue_add(gnb, 77);
    ogs_assert(old_ran_ue);
    old_ran_ue->amf_ue_id = amf_ue->id;
    old_ran_ue->ue_ctx_rel_action = NGAP_UE_CTX_REL_NG_CONTEXT_REMOVE;
    release_complete(gnb, old_ran_ue, amf_ue->nr_tai, 2, 0x500, 0);
    CHECK(amf_ue->nr_tai.tac.v == 1 && amf_ue->nr_cgi.cell_id == 0x100);
    remove_ue(amf_ue);
}

/* PERIODIC, and the expiry of the subscription */
static void test_periodic_location(amf_gnb_t *gnb)
{
    amf_ue_t *amf_ue = add_ue(gnb, 1, SUPI_1, 1, 0x100);
    char options[128], *expiry = NULL;
    ogs_time_t start = ogs_time_now();

    num_notified = 0;
    CHECK(subscribe(ONE(SUPI_1), LOCATION(",\"immediateFlag\":true"),
                "\"options\":{\"trigger\":\"PERIODIC\",\"repPeriod\":1,\"maxReports\":3}") == OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(num_of_reports(answer) == 1);
    wait_timers(3000);
    CHECK(num_notified == 1 && ogs_time_now() - start >= ogs_time_from_sec(1));
    CHECK(num_of_reports(notified) == 1);
    wait_timers(3000);
    CHECK(num_notified == 2 && ogs_time_now() - start >= ogs_time_from_sec(2));
    CHECK(unsubscribe() == OGS_SBI_HTTP_STATUS_NOT_FOUND);

    expiry = ogs_sbi_gmtime_string(ogs_time_now() + ogs_time_from_sec(1));
    ogs_snprintf(options, sizeof(options), "\"options\":{\"trigger\":\"CONTINUOUS\",\"expiry\":\"%s\"}", expiry);
    ogs_free(expiry);
    CHECK(subscribe(ONE(SUPI_1), PRESENCE(TAC_1, NOW), options) == OGS_SBI_HTTP_STATUS_CREATED);
    wait_timers(1500);
    CHECK(num_notified == 2);
    CHECK(unsubscribe() == OGS_SBI_HTTP_STATUS_NOT_FOUND);

    remove_ue(amf_ue);
}

/* === Change of AMF === */

static int comm_request(const char *supi, const char *operation, const char *body)
{
    ogs_sbi_request_t *http = ogs_sbi_request_new();
    ogs_sbi_stream_t *stream = test_stream_init();
    ogs_sbi_message_t message;

    http->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_POST);
    http->h.uri = ogs_msprintf("/namf-comm/v1/ue-contexts/%s/%s", supi, operation);
    ogs_sbi_header_set(http->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    http->http.content = ogs_strdup(body);
    http->http.content_length = strlen(body);
    ogs_assert(ogs_sbi_parse_request(&message, http) == OGS_OK);
    if (!strcmp(operation, OGS_SBI_RESOURCE_NAME_TRANSFER))
        amf_namf_comm_handle_ue_context_transfer_request(stream, &message);
    else
        amf_namf_comm_handle_registration_status_update_request(stream, &message);
    ogs_sbi_message_free(&message);
    ogs_sbi_request_free(http);
    return test_status;
}

/* The old AMF transfers the context of the UE and forgets the UE. What it answered. */
static char *leave(amf_ue_t *amf_ue)
{
    char *context = NULL, supi[OGS_MAX_IMSI_BCD_LEN + 16];

    ogs_cpystrn(supi, amf_ue->supi, sizeof(supi));
    amf_ue->nas.access_type = OpenAPI_access_type_3GPP_ACCESS;
    CHECK(comm_request(supi, OGS_SBI_RESOURCE_NAME_TRANSFER,
                "{\"reason\":\"MOBI_REG\",\"accessType\":\"3GPP_ACCESS\"}") == OGS_SBI_HTTP_STATUS_OK);
    context = cJSON_PrintUnformatted(answer);
    CHECK(comm_request(supi, OGS_SBI_RESOURCE_NAME_TRANSFER_UPDATE,
                "{\"transferStatus\":\"TRANSFERRED\"}") == OGS_SBI_HTTP_STATUS_OK);
    amf_ue->sm.state = (ogs_fsm_handler_t)gmm_state_registered;
    return context;
}

/* The UE registers in the new AMF, in the TA \p tac, with the context that the old one transferred */
static amf_ue_t *arrive(amf_gnb_t *gnb, uint64_t ran_ue_ngap_id, char *context, uint32_t tac, const char *group_id)
{
    ran_ue_t *ran_ue = ran_ue_add(gnb, ran_ue_ngap_id);
    amf_ue_t *amf_ue = amf_ue_add(ran_ue);
    ogs_sbi_response_t *response = ogs_sbi_response_new();
    ogs_sbi_message_t message;
    amf_event_t e;

    ogs_assert(amf_ue);
    amf_ue_associate_ran_ue(amf_ue, ran_ue);
    ran_ue->initial_context_setup_response_received = true;

    response->status = OGS_SBI_HTTP_STATUS_OK;
    response->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_POST);
    response->h.uri = ogs_strdup("http://127.0.0.4:7777/namf-comm/v1/ue-contexts/x/transfer");
    ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    response->http.content = ogs_strdup(context);
    response->http.content_length = strlen(context);
    cJSON_free(context);
    ogs_assert(ogs_sbi_parse_response(&message, response) == OGS_OK);
    CHECK(amf_namf_comm_handle_ue_context_transfer_response(&message, amf_ue) == OGS_OK);
    ogs_sbi_message_free(&message);
    ogs_sbi_response_free(response);

    ogs_plmn_id_build(&amf_ue->nr_tai.plmn_id, 999, 70, 2);
    amf_ue->nr_tai.tac.v = tac;
    amf_ue->nr_cgi.plmn_id = amf_ue->nr_tai.plmn_id;
    amf_ue->nr_cgi.cell_id = 0x100;
    amf_ue->nr_cgi_gnb_id_length = 24;
    amf_ue->ue_location_timestamp = ogs_time_now();
    if (group_id)
        amf_ue->internal_group_id[amf_ue->num_of_internal_group_id++] = ogs_strdup(group_id);

    memset(&e, 0, sizeof(e));
    e.h.id = OGS_FSM_ENTRY_SIG;
    e.amf_ue_id = amf_ue->id;
    amf_ue->sm.state = (ogs_fsm_handler_t)gmm_state_registered;
    gmm_state_registered(&amf_ue->sm, &e);
    return amf_ue;
}

/* TS 29.518 V19.8.0 clause 5.2.2.2.1.1: the subscription to a UE has a new id in the new AMF, which tells the consumer */
static void test_subscription_of_a_ue_goes_to_the_new_amf(amf_gnb_t *gnb)
{
    amf_ue_t *amf_ue = add_ue(gnb, 1, SUPI_1, 1, 0x100);
    char old_id[sizeof(subscription_id)], *context = NULL;
    const char *uri = NULL;
    cJSON *list = NULL;

    CHECK(subscribe(ONE(SUPI_1), PRESENCE(TAC_1, NOW) "," LOCATION(",\"immediateFlag\":true,\"maxReports\":2"),
                "\"options\":{\"trigger\":\"CONTINUOUS\",\"maxReports\":4},"
                "\"subsChangeNotifyUri\":\"http://127.0.0.4:7777/changed\"") == OGS_SBI_HTTP_STATUS_CREATED);
    ogs_cpystrn(old_id, subscription_id, sizeof(old_id));
    num_notified = 0;
    amf_ue->nr_tai.tac.v = 2;
    amf_evts_ue_changed(amf_ue);
    CHECK(num_notified == 1 && num_of_reports(notified) == 2);
    amf_ue->nr_tai.tac.v = 3;
    amf_evts_ue_changed(amf_ue);
    CHECK(num_notified == 2 && num_of_reports(notified) == 1 && is(report(notified, 0), "type", "LOCATION_REPORT"));

    context = leave(amf_ue);
    amf_evts_ue_changed(amf_ue);
    CHECK(num_notified == 2);
    CHECK(unsubscribe() == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    remove_ue(amf_ue);
    CHECK(num_notified == 2);

    list = cJSON_Parse(context);
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItem(cJSON_GetObjectItem(list, "ueContext"), "eventSubscriptionList")) == 1);
    cJSON_Delete(list);

    /* the id and the current status, one after the other */
    amf_ue = arrive(gnb, 2, context, 1, NULL);
    CHECK(num_notified == 4);
    CHECK(num_of_reports(changed) == 1 && is(report(changed, 0), "type", "SUBSCRIPTION_ID_CHANGE"));
    CHECK(is(report(changed, 0), "supi", SUPI_1) && is(changed, "notifyCorrelationId", "corr"));
    CHECK(cJSON_IsTrue(cJSON_GetObjectItem(cJSON_GetObjectItem(report(changed, 0), "state"), "active")));
    uri = cJSON_GetStringValue(cJSON_GetObjectItem(report(changed, 0), "subscriptionId"));
    CHECK(uri && strncmp(uri, "http://", 7) == 0 && strstr(uri, "/namf-evts/v1/subscriptions/"));
    CHECK(uri && !strstr(uri, old_id));
    if (uri)
        ogs_cpystrn(subscription_id, strrchr(uri, '/') + 1, sizeof(subscription_id));
    CHECK(num_of_reports(notified) == 2 && presence_is(report(notified, 0), 0, "IN_AREA"));
    /* four of each at most, with two of the presence and three of the location before */
    CHECK(remaining(report(notified, 0)) == 1 && remaining(report(notified, 1)) == 0);

    amf_ue->nr_tai.tac.v = 2;
    amf_evts_ue_changed(amf_ue);
    CHECK(num_notified == 5 && num_of_reports(notified) == 1 && presence_is(report(notified, 0), 0, "OUT_OF_AREA"));
    CHECK(unsubscribe() == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    remove_ue(amf_ue);
}

/* TS 23.502 V19.10.0 clause 4.2.2.2.2: the UE did not authenticate in the new AMF, and the old one goes on as if nothing was
 * asked */
static void test_old_amf_goes_on_without_the_transfer(amf_gnb_t *gnb)
{
    amf_ue_t *amf_ue = add_ue(gnb, 1, SUPI_1, 1, 0x100);

    amf_ue->nas.access_type = OpenAPI_access_type_3GPP_ACCESS;
    CHECK(subscribe(ONE(SUPI_1), PRESENCE(TAC_1, NOW), CONTINUOUS) == OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(comm_request(SUPI_1, OGS_SBI_RESOURCE_NAME_TRANSFER,
                "{\"reason\":\"MOBI_REG\",\"accessType\":\"3GPP_ACCESS\"}") == OGS_SBI_HTTP_STATUS_OK);
    CHECK(comm_request(SUPI_1, OGS_SBI_RESOURCE_NAME_TRANSFER_UPDATE,
                "{\"transferStatus\":\"NOT_TRANSFERRED\"}") == OGS_SBI_HTTP_STATUS_OK);
    num_notified = 0;
    amf_ue->nr_tai.tac.v = 2;
    amf_evts_ue_changed(amf_ue);
    CHECK(num_notified == 1 && presence_is(report(notified, 0), 0, "OUT_OF_AREA"));
    CHECK(unsubscribe() == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    remove_ue(amf_ue);
}

#define GROUP "00000001-999-70-0A"

/* TS 29.518 V19.8.0 table 6.1.6.2.25-1: the DRX parameters, in octets 1 to 3 of the IE of NAS, and the groups of the UE */
static void test_transferred_context_has_the_drx_and_the_groups(amf_gnb_t *gnb)
{
    amf_ue_t *amf_ue = add_ue(gnb, 1, SUPI_1, 1, 0x100);
    char *context = NULL;
    cJSON *json = NULL, *ue_context = NULL;

    amf_ue->internal_group_id[amf_ue->num_of_internal_group_id++] = ogs_strdup(GROUP);
    amf_ue->drx.value = 2;
    context = leave(amf_ue);
    json = cJSON_Parse(context);
    ue_context = cJSON_GetObjectItem(json, "ueContext");
    CHECK(is(ue_context, "drxParameter", "UQEC"));      /* 51 01 02 */
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItem(ue_context, "groupList")) == 1 && strcmp(GROUP,
                cJSON_GetStringValue(cJSON_GetArrayItem(cJSON_GetObjectItem(ue_context, "groupList"), 0))) == 0);
    cJSON_Delete(json);
    cJSON_free(context);
    remove_ue(amf_ue);
}

/* TS 29.518 V19.8.0 table 6.1.6.2.25-1: “Indicates whether the subscriber is allowed for MBSR operation as specified in clause 5.35A.4 of TS 23.501 [2], optionally, with corresponding location and time period.” */
static void test_transferred_context_has_the_mbsr_operation(amf_gnb_t *gnb)
{
    static const char mbsr[] = "{\"mbsrOperationAllowedInd\":true,\"mbsrLocationInfo\":{\"mbsrLocation\":[" TAI(TAC_2) "]}}";
    amf_ue_t *amf_ue = add_ue(gnb, 1, SUPI_1, 1, 0x100);
    cJSON *json = cJSON_Parse(mbsr), *context_json = NULL;
    char *context = NULL;
    ogs_5gs_tai_t tai;

    amf_ue->mbsr.subscription = OpenAPI_mbsr_operation_allowed_parseFromJSON(json);
    context = leave(amf_ue);
    context_json = cJSON_Parse(context);
    CHECK(cJSON_Compare(json, cJSON_GetObjectItem(
                    cJSON_GetObjectItem(context_json, "ueContext"), "mbsrOperationAllowed"), true));
    cJSON_Delete(context_json);
    cJSON_Delete(json);
    remove_ue(amf_ue);

    amf_ue = arrive(gnb, 2, context, 1, NULL);
    tai = amf_ue->nr_tai;
    CHECK(!amf_mbsr_allowed(amf_ue->mbsr.subscription, &tai, ogs_time_now(), NULL));
    tai.tac.v = 2;
    CHECK(amf_mbsr_allowed(amf_ue->mbsr.subscription, &tai, ogs_time_now(), NULL));
    remove_ue(amf_ue);

    /* one without it does not have it */
    amf_ue = add_ue(gnb, 1, SUPI_1, 1, 0x100);
    context = leave(amf_ue);
    CHECK(!strstr(context, "mbsrOperationAllowed"));
    cJSON_free(context);
    remove_ue(amf_ue);
}

/* TS 29.518 V19.8.0 clause 5.2.2.2.1.1: the subscription to a group is created with its first UE only, and each UE has its
 * own reports left */
static void test_subscription_of_a_group_goes_to_the_new_amf(amf_gnb_t *gnb)
{
    amf_ue_t *first = add_ue(gnb, 1, SUPI_1, 1, 0x100), *second = add_ue(gnb, 2, SUPI_2, 1, 0x100);
    char *context_1 = NULL, *context_2 = NULL;
    const char *uri = NULL;

    num_notified = 0;
    first->internal_group_id[first->num_of_internal_group_id++] = ogs_strdup(GROUP);
    second->internal_group_id[second->num_of_internal_group_id++] = ogs_strdup(GROUP);
    CHECK(subscribe("\"groupId\":\"" GROUP "\"", PRESENCE(TAC_1, NOW),
                "\"options\":{\"trigger\":\"CONTINUOUS\",\"maxReports\":3,\"expiry\":\"2099-01-01T00:00:00Z\"},"
                "\"subsChangeNotifyUri\":\"http://127.0.0.4:7777/changed\","
                "\"subsChangeNotifyCorrelationId\":\"change\"") == OGS_SBI_HTTP_STATUS_CREATED);
    /* without the feature IERSR and with that URI, the first reports are notified */
    CHECK(num_of_reports(answer) == 0 && num_notified == 1 && num_of_reports(notified) == 2);
    num_notified = 0;
    first->nr_tai.tac.v = 2;
    amf_evts_ue_changed(first);
    CHECK(num_notified == 1);

    /* the old AMF keeps the subscription without its last UE, and says nothing more of them */
    context_1 = leave(first);
    context_2 = leave(second);
    amf_evts_ue_changed(second);
    remove_ue(first);
    remove_ue(second);
    CHECK(num_notified == 1);
    CHECK(unsubscribe() == OGS_SBI_HTTP_STATUS_NO_CONTENT);

    first = arrive(gnb, 3, context_1, 1, GROUP);
    CHECK(num_notified == 3);
    CHECK(num_of_reports(changed) == 1 && is(report(changed, 0), "type", "SUBSCRIPTION_ID_ADDITION"));
    CHECK(is(changed, "subsChangeNotifyCorrelationId", "change") && !cJSON_GetObjectItem(changed, "notifyCorrelationId"));
    CHECK(cJSON_GetObjectItem(report(changed, 0), "expiry"));
    CHECK(is(report(notified, 0), "supi", SUPI_1));
    CHECK(remaining(report(notified, 0)) == 0);

    /* no other subscription, only the first report of the second UE, which has one more left */
    second = arrive(gnb, 4, context_2, 1, GROUP);
    CHECK(num_notified == 4 && is(report(notified, 0), "supi", SUPI_2));
    CHECK(remaining(report(notified, 0)) == 1);

    uri = cJSON_GetStringValue(cJSON_GetObjectItem(report(changed, 0), "subscriptionId"));
    if (uri)
        ogs_cpystrn(subscription_id, strrchr(uri, '/') + 1, sizeof(subscription_id));
    CHECK(unsubscribe() == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    remove_ue(first);
    remove_ue(second);
}

/* TS 29.518 V19.8.0 clause 5.2.2.2.2.1: “remove the individual ueContext resource” */
static void test_transferred_ue_is_removed(amf_gnb_t *gnb)
{
    ogs_time_t duration = ogs_local_conf()->time.message.sbi.client_wait_duration;
    amf_ue_t *amf_ue = add_ue(gnb, 1, SUPI_1, 1, 0x100);
    ogs_pool_id_t id = amf_ue->id;
    char *context = NULL;
    int ms;

    ogs_local_conf()->time.message.sbi.client_wait_duration = ogs_time_from_msec(50);
    release_ue(amf_ue);
    context = leave(amf_ue);
    CHECK(amf_ue_find_by_id(id) == amf_ue);
    for (ms = 0; ms < 1000 && amf_ue_find_by_id(id); ms += 10) {
        amf_event_t *e = NULL;

        ogs_msleep(10);
        ogs_timer_mgr_expire(ogs_app()->timer_mgr);
        while (ogs_queue_trypop(ogs_app()->queue, (void **)&e) == OGS_OK && e) {
            ogs_fsm_t sm;

            memset(&sm, 0, sizeof(sm));
            amf_state_operational(&sm, e);
            ogs_event_free(e);
            e = NULL;
        }
    }
    CHECK(!amf_ue_find_by_id(id));
    ogs_local_conf()->time.message.sbi.client_wait_duration = duration;
    cJSON_free(context);
    if (amf_ue_find_by_id(id))
        remove_ue(amf_ue);
}

/* The report of this type in the last notification, NULL if there is none */
static cJSON *report_of(const char *type)
{
    int i;

    for (i = 0; i < num_of_reports(notified); i++)
        if (is(report(notified, i), "type", type))
            return report(notified, i);
    return NULL;
}

/* TS 29.518 V19.8.0 table 6.2.6.2.3-1: “If the group subscription has not expired and all reports have been sent already for this event, the remaining number of reports shall be set to "0".” */
static void test_group_goes_to_the_new_amf_with_an_event_that_a_ue_has_ended(amf_gnb_t *gnb)
{
#define BY_CELL ",\"locationFilterList\":[\"CELL_ID\"]"
    static const char *const options[] = {
        "\"options\":{\"trigger\":\"CONTINUOUS\",\"maxReports\":2,\"expiry\":\"2099-01-01T00:00:00Z\"}",
        "\"options\":{\"trigger\":\"CONTINUOUS\",\"expiry\":\"2099-01-01T00:00:00Z\"}",
    };
    static const char *const events[] = {
        PRESENCE(TAC_1, NOW) "," LOCATION(BY_CELL),
        PRESENCE(TAC_1, NOW "\"maxReports\":2,") "," LOCATION(BY_CELL ",\"maxReports\":2"),
    };
    amf_ue_t *first, *second, *third;
    char *context_1 = NULL, *context_2 = NULL;
    const char *uri = NULL;
    int i;

    for (i = 0; i < (int)OGS_ARRAY_SIZE(options); i++) {
        first = add_ue(gnb, 1, SUPI_1, 1, 0x100);
        second = add_ue(gnb, 2, SUPI_2, 1, 0x100);
        first->internal_group_id[first->num_of_internal_group_id++] = ogs_strdup(GROUP);
        second->internal_group_id[second->num_of_internal_group_id++] = ogs_strdup(GROUP);
        CHECK(subscribe("\"groupId\":\"" GROUP "\"", events[i], options[i]) == OGS_SBI_HTTP_STATUS_CREATED);
        CHECK(num_of_reports(answer) == 2);
        first->nr_tai.tac.v = 2;
        amf_evts_ue_changed(first);
        CHECK(remaining(report_of("PRESENCE_IN_AOI_REPORT")) == 0 && !report_of("LOCATION_REPORT"));
        context_1 = leave(first);
        context_2 = leave(second);
        remove_ue(first);
        remove_ue(second);
        CHECK(unsubscribe() == OGS_SBI_HTTP_STATUS_NO_CONTENT);

        /* the first one brings the subscription, without any report of its presence */
        first = arrive(gnb, 3, context_1, 1, GROUP);
        CHECK(is(report(notified, 0), "supi", SUPI_1) && !report_of("PRESENCE_IN_AOI_REPORT"));
        CHECK(remaining(report_of("LOCATION_REPORT")) == 0);
        /* the others have both events, with the reports of each one */
        second = arrive(gnb, 4, context_2, 1, GROUP);
        CHECK(is(report(notified, 0), "supi", SUPI_2));
        CHECK(remaining(report_of("PRESENCE_IN_AOI_REPORT")) == 0 && remaining(report_of("LOCATION_REPORT")) == 0);
        third = add_ue(gnb, 5, "imsi-999700000000003", 1, 0x100);
        third->internal_group_id[third->num_of_internal_group_id++] = ogs_strdup(GROUP);
        amf_evts_ue_changed(third);
        CHECK(is(report(notified, 0), "supi", "imsi-999700000000003"));
        CHECK(remaining(report_of("PRESENCE_IN_AOI_REPORT")) == 1 && remaining(report_of("LOCATION_REPORT")) == 1);

        uri = cJSON_GetStringValue(cJSON_GetObjectItem(report(changed, 0), "subscriptionId"));
        if (uri)
            ogs_cpystrn(subscription_id, strrchr(uri, '/') + 1, sizeof(subscription_id));
        CHECK(unsubscribe() == OGS_SBI_HTTP_STATUS_NO_CONTENT);
        remove_ue(first);
        remove_ue(second);
        remove_ue(third);
    }
}

int main(void)
{
    amf_gnb_t *gnb = NULL;

    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }

    gnb = add_gnb(1001);
    test_rejected_subscriptions(gnb);
    test_presence_of_a_ue(gnb);
    test_presence_in_cm_idle(gnb);
    test_end_of_the_reports(gnb);
    test_presence_of_several_ues(gnb);
    test_update(gnb);
    test_ng_ran_reports_the_presence(gnb);
    test_presence_of_a_ue_that_an_mbsr_serves(gnb);
    test_location_of_a_ue(gnb);
    test_location_at_the_release(gnb);
    test_periodic_location(gnb);
    test_subscription_of_a_ue_goes_to_the_new_amf(gnb);
    test_old_amf_goes_on_without_the_transfer(gnb);
    test_subscription_of_a_group_goes_to_the_new_amf(gnb);
    test_group_goes_to_the_new_amf_with_an_event_that_a_ue_has_ended(gnb);
    test_transferred_ue_is_removed(gnb);
    test_transferred_context_has_the_drx_and_the_groups(gnb);
    test_transferred_context_has_the_mbsr_operation(gnb);

    next_location_request(gnb);
    cJSON_Delete(answer);
    cJSON_Delete(notified);
    cJSON_Delete(changed);
    amf_gnb_remove(gnb);
    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-evts: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
