/*
 * Unit tests of the control of the access of a UE with the CAG (Closed Access Group) information, which is also the control of
 * the access of a UE through an MBSR: the CAG Identifier(s) of the cell (NPN Access Information of the Initial UE Message), the
 * CAG information of the subscription (cagData of the Access and Mobility Subscription Data, with its time validity), the
 * rejection of the NAS request and the release of the NAS signalling connection, and the CAG information list that the AMF
 * gives to the UE.
 *
 * Case of board 84 (card 526): 93b28d4a5e21 (may), TS 23.501 clause 5.35A.7. The 5GC enforces the Allowed CAG list that the
 * clause names with the mechanism of clause 5.30.3.
 *
 * Self-contained (its own main): `meson test amf-mbsr-cag`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "event.h"
#include "cag.h"
#include "gmm-build.h"
#include "gmm-handler.h"
#include "ngap-handler.h"
#include "ngap-build.h"
#include "nudm-handler.h"
#include "metrics.h"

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
    "      tac: 1\n"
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
    "    short: Next\n"
    "  amf_name: open5gs-amf-test\n"
    "  time:\n"
    "    t3512:\n"
    "      value: 540\n";

static int amf_context_setup(void)
{
    const char *tmp = getenv("TMPDIR");
    char dir[256];
    char path[300];
    FILE *fp;
    const char *argv[] = { "amf-mbsr-cag", "-c", path, NULL };

    snprintf(dir, sizeof(dir), "%s/amf-mbsr-cag-XXXXXX", tmp ? tmp : "/tmp");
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

/* An NG-RAN node connected to the AMF, with its own association */
static amf_gnb_t *add_gnb(uint32_t gnb_id, uint16_t port)
{
    ogs_sockaddr_t *addr = ogs_calloc(1, sizeof(*addr));
    amf_gnb_t *gnb;

    addr->ogs_sa_family = AF_INET;
    addr->ogs_sin_port = htobe16(port);
    gnb = amf_gnb_add(ogs_sock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP), addr);
    ogs_assert(gnb);
    gnb->max_num_of_ostreams = 4;
    ogs_plmn_id_build(&gnb->plmn_id, 999, 70, 2);
    gnb->gnb_id = gnb_id;
    return gnb;
}

static void drain(amf_gnb_t *gnb)
{
    ogs_pkbuf_t *pkbuf;

    while ((pkbuf = ogs_list_first(&gnb->sctp.write_queue)) != NULL) {
        ogs_list_remove(&gnb->sctp.write_queue, pkbuf);
        ogs_pkbuf_free(pkbuf);
    }
}

/* The events that the handlers have queued for the 5GMM state machine are not run here */
static void drain_events(void)
{
    amf_event_t *e = NULL;

    while (ogs_queue_trypop(ogs_app()->queue, (void **)&e) == OGS_OK && e) {
        ogs_pkbuf_free(e->pkbuf);
        ogs_event_free(e);
        e = NULL;
    }
}

/* An INITIAL UE MESSAGE of the NG-RAN node \p gnb as the AMF receives it: encoded and decoded, then handed to the handler of
 * the NGAP state machine. The NAS PDU is the header of a plain REGISTRATION REQUEST. The NPN Access Information IE carries
 * the \p num_of_cag_id CAG Identifiers of the cell (none: the IE is not there, the cell is not a CAG cell). */
static void receive_initial_ue_message(amf_gnb_t *gnb, uint64_t ran_ue_ngap_id, const uint32_t *cag_id, int num_of_cag_id)
{
    static const uint8_t nas_pdu[] = { 0x7e, 0x00, 0x41, 0x79, 0x00, 0x00 };
    ogs_ngap_message_t pdu, decoded;
    NGAP_InitiatingMessage_t *initiating;
    NGAP_InitialUEMessage_t *message;
    NGAP_InitialUEMessage_IEs_t *ie;
    NGAP_UserLocationInformationNR_t *nr;
    ogs_nr_cgi_t cgi;
    ogs_5gs_tai_t tai;
    ogs_pkbuf_t *pkbuf;
    int i;

    memset(&pdu, 0, sizeof(pdu));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = ogs_calloc(1, sizeof(NGAP_InitiatingMessage_t));
    initiating = pdu.choice.initiatingMessage;
    initiating->procedureCode = NGAP_ProcedureCode_id_InitialUEMessage;
    initiating->criticality = NGAP_Criticality_ignore;
    initiating->value.present = NGAP_InitiatingMessage__value_PR_InitialUEMessage;
    message = ogs_calloc(1, sizeof(*message));
    initiating->value.choice.InitialUEMessage = message;
    message->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_InitialUEMessage);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_InitialUEMessage_IEs__value_PR_RAN_UE_NGAP_ID;
    ie->value.choice.RAN_UE_NGAP_ID = ogs_calloc(1, sizeof(NGAP_RAN_UE_NGAP_ID_t));
    *ie->value.choice.RAN_UE_NGAP_ID = ran_ue_ngap_id;

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_NAS_PDU;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_InitialUEMessage_IEs__value_PR_NAS_PDU;
    ie->value.choice.NAS_PDU = ogs_calloc(1, sizeof(NGAP_NAS_PDU_t));
    ogs_asn_buffer_to_OCTET_STRING((void *)nas_pdu, sizeof(nas_pdu), ie->value.choice.NAS_PDU);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_UserLocationInformation;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_InitialUEMessage_IEs__value_PR_UserLocationInformation;
    ie->value.choice.UserLocationInformation = ogs_calloc(1, sizeof(NGAP_UserLocationInformation_t));
    ie->value.choice.UserLocationInformation->present = NGAP_UserLocationInformation_PR_userLocationInformationNR;
    nr = ogs_calloc(1, sizeof(*nr));
    ie->value.choice.UserLocationInformation->choice.userLocationInformationNR = nr;
    nr->nR_CGI = ogs_calloc(1, sizeof(NGAP_NR_CGI_t));
    nr->tAI = ogs_calloc(1, sizeof(NGAP_TAI_t));
    memset(&cgi, 0, sizeof(cgi));
    ogs_plmn_id_build(&cgi.plmn_id, 999, 70, 2);
    cgi.cell_id = 0x1234;
    ogs_ngap_nr_cgi_to_ASN(&cgi, nr->nR_CGI);
    memset(&tai, 0, sizeof(tai));
    ogs_plmn_id_build(&tai.plmn_id, 999, 70, 2);
    tai.tac.v = 1;
    ogs_ngap_5gs_tai_to_ASN(&tai, nr->tAI);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_RRCEstablishmentCause;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_InitialUEMessage_IEs__value_PR_RRCEstablishmentCause;
    ie->value.choice.RRCEstablishmentCause = ogs_calloc(1, sizeof(NGAP_RRCEstablishmentCause_t));
    *ie->value.choice.RRCEstablishmentCause = NGAP_RRCEstablishmentCause_mo_Signalling;

    if (num_of_cag_id > 0) {
        NGAP_NPN_AccessInformation_t *npn;
        NGAP_CellCAGList_t *list;

        ie = ogs_calloc(1, sizeof(*ie));
        ASN_SEQUENCE_ADD(message->protocolIEs, ie);
        ie->id = NGAP_ProtocolIE_ID_id_NPN_AccessInformation;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present = NGAP_InitialUEMessage_IEs__value_PR_NPN_AccessInformation;
        npn = ogs_calloc(1, sizeof(*npn));
        ie->value.choice.NPN_AccessInformation = npn;
        npn->present = NGAP_NPN_AccessInformation_PR_pNI_NPN_Access_Information;
        list = ogs_calloc(1, sizeof(*list));
        npn->choice.pNI_NPN_Access_Information = list;
        for (i = 0; i < num_of_cag_id; i++) {
            NGAP_CAG_ID_t *id = ogs_calloc(1, sizeof(*id));

            ogs_asn_uint32_to_BIT_STRING(cag_id[i], 32, id);
            ASN_SEQUENCE_ADD(&list->list, id);
        }
    }

    pkbuf = ogs_ngap_encode(&pdu);
    CHECK(pkbuf != NULL);
    if (!pkbuf)
        return;
    memset(&decoded, 0, sizeof(decoded));
    CHECK(ogs_ngap_decode(&decoded, pkbuf) == OGS_OK);
    ogs_pkbuf_free(pkbuf);

    ngap_handle_initial_ue_message(gnb, &decoded);
    ogs_ngap_free(&decoded);
    drain_events();
}

/*
 * A UE whose registration request has been received through a cell with the given CAG Identifiers (a non-CAG cell without any),
 * with the 5GS registration type, and the CAG capability that its 5GMM Capability IE indicates. What the registration accept
 * builder reads of the UE is set: a slice, and the null security algorithms.
 */
static amf_ue_t *register_ue(amf_gnb_t *gnb, uint64_t ran_ue_ngap_id, const uint32_t *cag_id, int num_of_cag_id,
        uint8_t registration_type, bool cag_capable, const char *supi)
{
    ran_ue_t *ran_ue;
    amf_ue_t *amf_ue;
    ogs_nas_5gs_registration_request_t request;
    ogs_nas_security_header_type_t h;
    ogs_nas_5gs_mobile_identity_guti_t guti;
    ogs_nas_5gmm_cause_t cause;

    receive_initial_ue_message(gnb, ran_ue_ngap_id, cag_id, num_of_cag_id);
    ran_ue = ran_ue_find_by_ran_ue_ngap_id(gnb, ran_ue_ngap_id);
    CHECK(ran_ue != NULL);
    if (!ran_ue)
        return NULL;

    amf_ue = amf_ue_add(ran_ue);
    ogs_assert(amf_ue);
    amf_ue_associate_ran_ue(amf_ue, ran_ue);

    memset(&request, 0, sizeof(request));
    memset(&h, 0, sizeof(h));
    memset(&guti, 0, sizeof(guti));
    guti.h.type = OGS_NAS_5GS_MOBILE_IDENTITY_GUTI;
    request.registration_type.value = registration_type;
    request.registration_type.ksi = OGS_NAS_KSI_NO_KEY_IS_AVAILABLE;
    request.mobile_identity.length = sizeof(guti);
    request.mobile_identity.buffer = &guti;
    request.presencemask |= OGS_NAS_5GS_REGISTRATION_REQUEST_UE_SECURITY_CAPABILITY_PRESENT;
    request.ue_security_capability.length = 2;
    request.ue_security_capability.nr_ea = 0xe0;
    request.ue_security_capability.nr_ia = 0x60;
    cause = gmm_handle_registration_request(amf_ue, h, NGAP_ProcedureCode_id_InitialUEMessage, &request);
    CHECK(cause == OGS_5GMM_CAUSE_REQUEST_ACCEPTED);
    /* the registration update is the step that follows the authentication and the security mode control: it handles the
     * Registration Request of the NAS message container, with the IEs that are not in clear text (the 5GMM Capability) */
    request.presencemask |= OGS_NAS_5GS_REGISTRATION_REQUEST_5GMM_CAPABILITY_PRESENT;
    request.gmm_capability.length = 4;
    request.gmm_capability.closed_access_group_capability = cag_capable ? 1 : 0;
    memcpy(&amf_ue->nr_tai, &ran_ue->saved.nr_tai, sizeof(amf_ue->nr_tai));
    cause = gmm_handle_registration_update(ran_ue, amf_ue, &request);
    CHECK(cause == OGS_5GMM_CAUSE_REQUEST_ACCEPTED);

    amf_ue_set_supi(amf_ue, (char *)supi);
    amf_ue->nas.message_type = OGS_NAS_5GS_REGISTRATION_REQUEST;
    amf_ue->allowed_nssai.num_of_s_nssai = 1;
    amf_ue->allowed_nssai.s_nssai[0].sst = 1;
    amf_ue->selected_enc_algorithm = 0;
    amf_ue->selected_int_algorithm = 0;
    return amf_ue;
}

static void remove_ue(amf_ue_t *amf_ue)
{
    ran_ue_t *ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);

    if (ran_ue)
        ran_ue_remove(ran_ue);
    amf_ue_remove(amf_ue);
}

/* The cagData of a subscription, as the UDM sends it */
static OpenAPI_cag_data_t *cag_data(const char *json)
{
    cJSON *item = cJSON_Parse(json);
    OpenAPI_cag_data_t *data = NULL;

    CHECK(item != NULL);
    if (!item)
        return NULL;
    data = OpenAPI_cag_data_parseFromJSON(item);
    cJSON_Delete(item);
    CHECK(data != NULL);
    return data;
}

static ogs_time_t at(const char *date_time)
{
    ogs_time_t time = 0;

    CHECK(ogs_sbi_time_from_string(&time, (char *)date_time) == true);
    return time;
}

/* The NAS PDU of the first DOWNLINK NAS TRANSPORT in what the AMF has queued for the NG-RAN node (removed from the queue) */
static ogs_pkbuf_t *take_downlink_nas_pdu(amf_gnb_t *gnb)
{
    ogs_pkbuf_t *queued = ogs_list_first(&gnb->sctp.write_queue), *nas = NULL;
    ogs_ngap_message_t decoded;
    NGAP_DownlinkNASTransport_t *message = NULL;
    int i;

    if (!queued)
        return NULL;
    ogs_list_remove(&gnb->sctp.write_queue, queued);
    memset(&decoded, 0, sizeof(decoded));
    CHECK(ogs_ngap_decode(&decoded, queued) == OGS_OK);
    CHECK(decoded.present == NGAP_NGAP_PDU_PR_initiatingMessage &&
            decoded.choice.initiatingMessage->procedureCode == NGAP_ProcedureCode_id_DownlinkNASTransport);
    message = decoded.choice.initiatingMessage->value.choice.DownlinkNASTransport;
    for (i = 0; message && i < OGS_ASN_LIST_COUNT(message->protocolIEs); i++) {
        NGAP_DownlinkNASTransport_IEs_t *ie = OGS_ASN_LIST_GET(message->protocolIEs, i);

        if (ie->id == NGAP_ProtocolIE_ID_id_NAS_PDU) {
            nas = ogs_pkbuf_alloc(NULL, ie->value.choice.NAS_PDU->size);
            ogs_pkbuf_put_data(nas, ie->value.choice.NAS_PDU->buf, ie->value.choice.NAS_PDU->size);
        }
    }
    ogs_ngap_free(&decoded);
    ogs_pkbuf_free(queued);
    return nas;
}

/* The am-data that the UDM answers, with the cagData of \p cag_json (NULL: none) */
static int udm_gives_the_subscription(amf_ue_t *amf_ue, const char *cag_json)
{
    ogs_sbi_message_t recvmsg;
    cJSON *item = cJSON_CreateObject();
    cJSON *cag = cag_json ? cJSON_Parse(cag_json) : NULL;
    int rv;

    if (cag)
        cJSON_AddItemToObject(item, "cagData", cag);
    memset(&recvmsg, 0, sizeof(recvmsg));
    recvmsg.h.resource.component[1] = (char *)OGS_SBI_RESOURCE_NAME_AM_DATA;
    recvmsg.AccessAndMobilitySubscriptionData = OpenAPI_access_and_mobility_subscription_data_parseFromJSON(item);
    cJSON_Delete(item);
    CHECK(recvmsg.AccessAndMobilitySubscriptionData != NULL);
    rv = amf_nudm_sdm_handle_provisioned(amf_ue, 0, &recvmsg);
    OpenAPI_access_and_mobility_subscription_data_free(recvmsg.AccessAndMobilitySubscriptionData);
    return rv;
}

#define PLMN_999_70 "999-70"

/*
 * TS 23.501 V19.9.0 clause 5.30.3.4: “NOTE 2: It is assumed that the AMF is made aware of the supported CAG Identifier(s) of the
 * CAG cell by the NG-RAN.”
 *
 * TS 23.501 V19.9.0 clause 5.30.3.4: “The CAG cell shall broadcast information such that only UEs supporting CAG are accessing
 * the cell (see TS 38.300 [27], TS 38.304 [50]);”
 */
static void test_93b28d4a5e21_the_cag_identifiers_of_the_cell_are_those_of_the_npn_access_information(void)
{
    static const uint32_t cag_id[] = { 0x0000000a, 0xdeadbeef };
    amf_gnb_t *gnb = add_gnb(0x00cc01, 41001);
    ran_ue_t *ran_ue;

    /* a CAG cell */
    receive_initial_ue_message(gnb, 1, cag_id, 2);
    ran_ue = ran_ue_find_by_ran_ue_ngap_id(gnb, 1);
    CHECK(ran_ue != NULL);
    if (ran_ue) {
        CHECK(ran_ue->saved.num_of_cag_id == 2);
        CHECK(ran_ue->saved.cag_id[0] == 0x0000000a);
        CHECK(ran_ue->saved.cag_id[1] == 0xdeadbeef);
    }

    /* a cell that is not a CAG cell: the message has no NPN Access Information */
    receive_initial_ue_message(gnb, 2, NULL, 0);
    ran_ue = ran_ue_find_by_ran_ue_ngap_id(gnb, 2);
    CHECK(ran_ue != NULL);
    if (ran_ue)
        CHECK(ran_ue->saved.num_of_cag_id == 0);

    drain(gnb);
}

/*
 * TS 29.503 V19.7.0 clause 6.1.6.2.94: “When present, this IE shall include a single time period, common for all the CAG IDs
 * indicated in the "allowedCagList" attribute, indicating when the UE can access those CAG cells.”
 *
 * TS 29.503 V19.7.0 clause 6.1.6.2.94: “A map (list of key-value pairs) where CAG ID serves as key, and the value is an array
 * of time periods associated with the CAG ID.”
 *
 * TS 29.503 V19.7.0 clause 6.1.6.2.94: “If a CAG ID is not associated to any validity time period(s) (i.e. neither the
 * "validTimePeriod" attribute is present nor the corresponding CAG ID is present in the "cagSpecificValidTimePeriodList"
 * attribute), the CAG shall be permanently allowed, and hence should be conveyed within the (unconditional) cagInfos IE within
 * CagData.”
 *
 * TS 23.501 V19.9.0 clause 5.35A.7: “Time validity information may be provided together with the CAG Identifier(s) for the
 * MBSR(s) that the UE can access.”
 */
static void test_93b28d4a5e21_the_cag_information_of_the_subscription_has_its_time_validity(void)
{
    amf_gnb_t *gnb = add_gnb(0x00cc02, 41002);
    amf_ue_t *amf_ue = register_ue(gnb, 3, NULL, 0, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, true, "imsi-999700000000021");
    OpenAPI_cag_data_t *data;
    ogs_plmn_id_t plmn, other;

    if (!amf_ue)
        return;
    ogs_plmn_id_build(&plmn, 999, 70, 2);
    ogs_plmn_id_build(&other, 1, 1, 2);

    /* 0a: permanently allowed; 0b: during June 2026 (one period, common); 0c: two periods of its own; 0d: in the list of the
     * conditional information, but with no time period of its own (the list has periods for 0c only) */
    data = cag_data("{\"cagInfos\": {\"" PLMN_999_70 "\": {\"allowedCagList\": [\"0000000a\"]}},"
            "\"conditionalCagInfos\": {"
            "\"" PLMN_999_70 "\": {\"allowedCagList\": [\"0000000b\"],"
            " \"validTimePeriod\": {\"startTime\": \"2026-06-01T00:00:00Z\", \"endTime\": \"2026-06-30T23:59:59Z\"}},"
            "\"001-01\": {\"allowedCagList\": [\"0000000c\", \"0000000d\"],"
            " \"cagSpecificValidTimePeriodList\": {\"0000000c\": ["
            "{\"startTime\": \"2026-07-01T00:00:00Z\", \"endTime\": \"2026-07-31T23:59:59Z\"},"
            "{\"startTime\": \"2026-09-01T00:00:00Z\"}]}}}}");
    amf_ue_set_cag_data(amf_ue, data);
    OpenAPI_cag_data_free(data);

    /* the CAG information is kept per PLMN, the Allowed CAG list is the one of the PLMN */
    CHECK(amf_ue_cag_id_is_allowed(amf_ue, &plmn, 0x0a, at("2026-01-01T00:00:00Z")));
    CHECK(amf_ue_cag_id_is_allowed(amf_ue, &plmn, 0x0a, at("2030-01-01T00:00:00Z")));
    CHECK(!amf_ue_cag_id_is_allowed(amf_ue, &other, 0x0a, at("2026-06-15T12:00:00Z")));
    CHECK(!amf_ue_cag_id_is_allowed(amf_ue, &plmn, 0x0f, at("2026-06-15T12:00:00Z")));

    /* the single time period common to the CAG IDs */
    CHECK(!amf_ue_cag_id_is_allowed(amf_ue, &plmn, 0x0b, at("2026-05-31T23:59:59Z")));
    CHECK(amf_ue_cag_id_is_allowed(amf_ue, &plmn, 0x0b, at("2026-06-01T00:00:00Z")));
    CHECK(amf_ue_cag_id_is_allowed(amf_ue, &plmn, 0x0b, at("2026-06-30T23:59:59Z")));
    CHECK(!amf_ue_cag_id_is_allowed(amf_ue, &plmn, 0x0b, at("2026-07-01T00:00:00Z")));

    /* the time periods of the CAG ID: an array, the last one open ended */
    CHECK(!amf_ue_cag_id_is_allowed(amf_ue, &other, 0x0c, at("2026-06-15T12:00:00Z")));
    CHECK(amf_ue_cag_id_is_allowed(amf_ue, &other, 0x0c, at("2026-07-15T12:00:00Z")));
    CHECK(!amf_ue_cag_id_is_allowed(amf_ue, &other, 0x0c, at("2026-08-15T12:00:00Z")));
    CHECK(amf_ue_cag_id_is_allowed(amf_ue, &other, 0x0c, at("2031-01-01T00:00:00Z")));

    /* a CAG ID that has no time period is permanently allowed */
    CHECK(amf_ue_cag_id_is_allowed(amf_ue, &other, 0x0d, at("2026-08-15T12:00:00Z")));

    /* the next subscription replaces it: none, then the CAG information is gone */
    amf_ue_set_cag_data(amf_ue, NULL);
    CHECK(amf_ue->cag_data == NULL);
    CHECK(!amf_ue_cag_id_is_allowed(amf_ue, &plmn, 0x0a, at("2026-06-15T12:00:00Z")));

    remove_ue(amf_ue);
    drain(gnb);
}

/*
 * TS 23.501 V19.9.0 clause 5.30.3.4: “If the UE is accessing the 5GS via a CAG cell and if at least one of the CAG Identifier(s)
 * received from the NG-RAN is part of the UE's Allowed CAG list (for entries with time validity information if any, the
 * evaluation of the condition is true), then the AMF accepts the NAS request;”
 *
 * TS 23.501 V19.9.0 clause 5.30.3.4: “If the UE is accessing the 5GS via a CAG cell and if none of the CAG Identifier(s)
 * received from the NG-RAN are part of the UE's Allowed CAG list (for entries with time validity information if any, the
 * evaluation of the condition is true), then the AMF rejects the NAS request and the AMF should include CAG information in the
 * NAS reject message.”
 *
 * TS 23.501 V19.9.0 clause 5.30.3.4: “If the UE is accessing the 5GS via a non-CAG cell and the UE's subscription contains an
 * indication that the UE is only allowed to access CAG cells, then the AMF rejects the NAS request and the AMF should include
 * CAG information in the NAS reject message.”
 */
static void test_93b28d4a5e21_the_access_is_verified_with_the_allowed_cag_list(void)
{
    static const uint32_t cell_a[] = { 0x00000001, 0x0000000a };    /* 0a is allowed */
    static const uint32_t cell_b[] = { 0x00000001, 0x00000002 };    /* none is allowed */
    static const uint32_t cell_c[] = { 0x0000000b };                /* allowed until the end of June 2026 */
    amf_gnb_t *gnb = add_gnb(0x00cc03, 41003);
    amf_ue_t *amf_ue;
    ran_ue_t *ran_ue;
    OpenAPI_cag_data_t *data;
    const ogs_nas_5gmm_cause_t refused = OGS_5GMM_CAUSE_NOT_AUTHORIZED_FOR_THIS_CAG_OR_AUITHORIZED_FOR_CAG_CELLS_ONLY;

    data = cag_data("{\"cagInfos\": {\"" PLMN_999_70 "\": {\"allowedCagList\": [\"0000000a\"]}},"
            "\"conditionalCagInfos\": {\"" PLMN_999_70 "\": {\"allowedCagList\": [\"0000000b\"],"
            " \"validTimePeriod\": {\"startTime\": \"2026-06-01T00:00:00Z\", \"endTime\": \"2026-06-30T23:59:59Z\"}}}}");

    /* a CAG cell with an allowed CAG Identifier */
    amf_ue = register_ue(gnb, 4, cell_a, 2, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, true, "imsi-999700000000022");
    if (!amf_ue)
        return;
    ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    amf_ue_set_cag_data(amf_ue, data);
    CHECK(amf_ue_check_cag_access(amf_ue, ran_ue, at("2026-06-15T12:00:00Z")) == OGS_5GMM_CAUSE_REQUEST_ACCEPTED);
    remove_ue(amf_ue);

    /* a CAG cell with none of the CAG Identifiers allowed: the UE supports CAG, cause #76 */
    amf_ue = register_ue(gnb, 5, cell_b, 2, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, true, "imsi-999700000000023");
    ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    amf_ue_set_cag_data(amf_ue, data);
    CHECK(amf_ue_check_cag_access(amf_ue, ran_ue, at("2026-06-15T12:00:00Z")) == refused);
    /* the UE has no CAG information: no CAG Identifier is allowed */
    amf_ue_set_cag_data(amf_ue, NULL);
    CHECK(amf_ue_check_cag_access(amf_ue, ran_ue, at("2026-06-15T12:00:00Z")) == refused);
    remove_ue(amf_ue);

    /* the validity of the entry is evaluated when the UE accesses */
    amf_ue = register_ue(gnb, 6, cell_c, 1, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, true, "imsi-999700000000024");
    ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    amf_ue_set_cag_data(amf_ue, data);
    CHECK(amf_ue_check_cag_access(amf_ue, ran_ue, at("2026-06-30T23:59:59Z")) == OGS_5GMM_CAUSE_REQUEST_ACCEPTED);
    CHECK(amf_ue_check_cag_access(amf_ue, ran_ue, at("2026-07-01T00:00:00Z")) == refused);
    remove_ue(amf_ue);

    /* a non-CAG cell: allowed unless the UE is only allowed to access 5GS via CAG cells */
    amf_ue = register_ue(gnb, 7, NULL, 0, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, true, "imsi-999700000000025");
    ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    amf_ue_set_cag_data(amf_ue, data);
    CHECK(amf_ue_check_cag_access(amf_ue, ran_ue, at("2026-06-15T12:00:00Z")) == OGS_5GMM_CAUSE_REQUEST_ACCEPTED);
    CHECK(!amf_ue_cag_only(amf_ue, &ran_ue->saved.nr_tai.plmn_id));
    OpenAPI_cag_data_free(data);
    data = cag_data("{\"cagInfos\": {\"" PLMN_999_70 "\": {\"allowedCagList\": [\"0000000a\"], \"cagOnlyIndicator\": true}}}");
    amf_ue_set_cag_data(amf_ue, data);
    CHECK(amf_ue_cag_only(amf_ue, &ran_ue->saved.nr_tai.plmn_id));
    CHECK(amf_ue_check_cag_access(amf_ue, ran_ue, at("2026-06-15T12:00:00Z")) == refused);
    /* the CAG-only indication of another PLMN does not restrict the access in this PLMN */
    OpenAPI_cag_data_free(data);
    data = cag_data("{\"cagInfos\": {\"001-01\": {\"allowedCagList\": [], \"cagOnlyIndicator\": true}}}");
    amf_ue_set_cag_data(amf_ue, data);
    CHECK(amf_ue_check_cag_access(amf_ue, ran_ue, at("2026-06-15T12:00:00Z")) == OGS_5GMM_CAUSE_REQUEST_ACCEPTED);
    remove_ue(amf_ue);

    OpenAPI_cag_data_free(data);
    drain(gnb);
}

/*
 * TS 23.501 V19.9.0 clause 5.16.4.3: “When Emergency Services are supported and local regulation requires IMS Emergency Sessions
 * to be provided regardless of Mobility Restrictions or Access Restrictions, the Mobility Restrictions or Access Restrictions
 * (see clause 5.3.4.1) should not be applied to UEs receiving Emergency Services.”
 */
static void test_93b28d4a5e21_a_registration_for_emergency_services_is_not_restricted(void)
{
    static const uint32_t cell[] = { 0x00000001 };
    amf_gnb_t *gnb = add_gnb(0x00cc04, 41004);
    amf_ue_t *amf_ue = register_ue(gnb, 8, cell, 1, OGS_NAS_5GS_REGISTRATION_TYPE_EMERGENCY, true, "imsi-999700000000026");
    ran_ue_t *ran_ue;

    if (!amf_ue)
        return;
    ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    CHECK(amf_ue_check_cag_access(amf_ue, ran_ue, at("2026-06-15T12:00:00Z")) == OGS_5GMM_CAUSE_REQUEST_ACCEPTED);

    /* the same UE registering for another purpose is refused: no CAG Identifier is allowed */
    amf_ue->nas.registration.value = OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL;
    CHECK(amf_ue_check_cag_access(amf_ue, ran_ue, at("2026-06-15T12:00:00Z")) != OGS_5GMM_CAUSE_REQUEST_ACCEPTED);

    remove_ue(amf_ue);
    drain(gnb);
}

/* The contents of the CAG information list IE of the Registration Reject that the AMF has queued, or NULL */
static ogs_pkbuf_t *registration_reject_of(amf_gnb_t *gnb, ogs_nas_5gs_message_t *decoded)
{
    ogs_pkbuf_t *nas = take_downlink_nas_pdu(gnb);

    CHECK(nas != NULL);
    if (!nas)
        return NULL;
    memset(decoded, 0, sizeof(*decoded));
    CHECK(ogs_nas_5gmm_decode(decoded, nas) == OGS_OK);
    CHECK(decoded->gmm.h.message_type == OGS_NAS_5GS_REGISTRATION_REJECT);
    return nas;
}

/* The CAG information of the expected contents: for 999-70 CAG-only with the CAG Identifier 0a, for 001-01 two CAG Identifiers */
static const uint8_t expected_cag_information[] = {
    0x08, 0x99, 0xf9, 0x07, 0x01, 0x00, 0x00, 0x00, 0x0a,
    0x0c, 0x00, 0xf1, 0x10, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x02,
};

#define COMPLETE_CAG_DATA \
    "{\"cagInfos\": {\"" PLMN_999_70 "\": {\"allowedCagList\": [\"0000000a\"], \"cagOnlyIndicator\": true}," \
    "\"001-01\": {\"allowedCagList\": [\"00000001\", \"00000002\"]}}," \
    "\"provisioningTime\": \"2026-06-15T12:00:00Z\"}"

/*
 * TS 23.501 V19.9.0 clause 5.30.3.4: “The AMF shall then release the NAS signalling connection for the UE by triggering the AN
 * release procedure; and”
 *
 * TS 24.501 V19.9.0 clause 5.5.1.2.5: “If the initial registration request from a UE supporting CAG is rejected due to CAG
 * restrictions, the network shall set the 5GMM cause value to #76 "Not authorized for this CAG or authorized for CAG cells
 * only" and should include the "CAG information list" in the CAG information list IE or the Extended CAG information list IE
 * in the REGISTRATION REJECT message.”
 *
 * TS 29.503 V19.7.0 clause 6.1.6.2.36: “Presence of this attribute indicates that the AMF needs to update the UE with the
 * complete map of CagInfo.”
 *
 * TS 24.501 V19.9.0 clause 9.11.3.18A: “The Length of entry contents shall be 4 if there is no allowed CAG-ID for the PLMN.”
 */
static void test_93b28d4a5e21_the_registration_is_rejected_for_the_cag_restrictions_with_the_cag_information(void)
{
    static const uint32_t cell[] = { 0x0000000b };      /* not allowed */
    amf_gnb_t *gnb = add_gnb(0x00cc05, 41005);
    amf_ue_t *amf_ue;
    ogs_nas_5gs_message_t decoded;
    ogs_pkbuf_t *nas;
    ogs_nas_cag_information_list_t *list;

    /* the UDM gives the complete CAG information (provisioningTime): the CAG information list is in the Registration Reject */
    amf_ue = register_ue(gnb, 9, cell, 1, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, true, "imsi-999700000000027");
    if (!amf_ue)
        return;
    CHECK(udm_gives_the_subscription(amf_ue, COMPLETE_CAG_DATA) == OGS_ERROR);
    nas = registration_reject_of(gnb, &decoded);
    if (nas) {
        list = &decoded.gmm.registration_reject.cag_information_list;
        CHECK(decoded.gmm.registration_reject.gmm_cause ==
                OGS_5GMM_CAUSE_NOT_AUTHORIZED_FOR_THIS_CAG_OR_AUITHORIZED_FOR_CAG_CELLS_ONLY);
        CHECK(decoded.gmm.registration_reject.presencemask & OGS_NAS_5GS_REGISTRATION_REJECT_CAG_INFORMATION_LIST_PRESENT);
        CHECK(list->length == sizeof(expected_cag_information));
        CHECK(list->length == sizeof(expected_cag_information) &&
                !memcmp(list->buffer, expected_cag_information, sizeof(expected_cag_information)));
        ogs_pkbuf_free(nas);
    }
    CHECK(ogs_list_first(&gnb->sctp.write_queue) == NULL);
    remove_ue(amf_ue);

    /* the UDM has not indicated a change: what the AMF holds may be only what concerns the serving PLMN, it is not given */
    amf_ue = register_ue(gnb, 10, cell, 1, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, true, "imsi-999700000000028");
    CHECK(udm_gives_the_subscription(amf_ue, "{\"cagInfos\": {\"" PLMN_999_70 "\": {\"allowedCagList\": [\"0000000a\"]}}}") ==
            OGS_ERROR);
    nas = registration_reject_of(gnb, &decoded);
    if (nas) {
        CHECK(decoded.gmm.registration_reject.gmm_cause ==
                OGS_5GMM_CAUSE_NOT_AUTHORIZED_FOR_THIS_CAG_OR_AUITHORIZED_FOR_CAG_CELLS_ONLY);
        CHECK(!(decoded.gmm.registration_reject.presencemask & OGS_NAS_5GS_REGISTRATION_REJECT_CAG_INFORMATION_LIST_PRESENT));
        ogs_pkbuf_free(nas);
    }
    remove_ue(amf_ue);

    /* the UE has no CAG information at all */
    amf_ue = register_ue(gnb, 11, cell, 1, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, true, "imsi-999700000000029");
    CHECK(udm_gives_the_subscription(amf_ue, NULL) == OGS_ERROR);
    nas = registration_reject_of(gnb, &decoded);
    if (nas) {
        CHECK(decoded.gmm.registration_reject.gmm_cause ==
                OGS_5GMM_CAUSE_NOT_AUTHORIZED_FOR_THIS_CAG_OR_AUITHORIZED_FOR_CAG_CELLS_ONLY);
        ogs_pkbuf_free(nas);
    }
    remove_ue(amf_ue);

    drain(gnb);
}

/*
 * TS 24.501 V19.9.0 clause 5.5.1.2.8: “Based on operator policy, if the initial registration request from a UE not supporting
 * CAG is rejected due to CAG restrictions, the network shall reject the initial registration with a 5GMM cause value other than
 * the 5GMM cause #76 (Not authorized for this CAG or authorized for CAG cells only).”
 */
static void test_93b28d4a5e21_a_ue_that_does_not_support_cag_is_not_rejected_with_the_cause_76(void)
{
    static const uint32_t cell[] = { 0x0000000b };
    amf_gnb_t *gnb = add_gnb(0x00cc06, 41006);
    amf_ue_t *amf_ue = register_ue(gnb, 12, cell, 1, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, false, "imsi-999700000000030");
    ogs_nas_5gs_message_t decoded;
    ogs_pkbuf_t *nas;

    if (!amf_ue)
        return;
    CHECK(udm_gives_the_subscription(amf_ue, COMPLETE_CAG_DATA) == OGS_ERROR);
    nas = registration_reject_of(gnb, &decoded);
    if (nas) {
        CHECK(decoded.gmm.registration_reject.gmm_cause != OGS_5GMM_CAUSE_NOT_AUTHORIZED_FOR_THIS_CAG_OR_AUITHORIZED_FOR_CAG_CELLS_ONLY);
        CHECK(decoded.gmm.registration_reject.gmm_cause == OGS_5GMM_CAUSE_5GS_SERVICES_NOT_ALLOWED);
        /* a UE that does not support CAG is not given CAG information */
        CHECK(!(decoded.gmm.registration_reject.presencemask & OGS_NAS_5GS_REGISTRATION_REJECT_CAG_INFORMATION_LIST_PRESENT));
        ogs_pkbuf_free(nas);
    }
    remove_ue(amf_ue);
    drain(gnb);
}

/*
 * TS 23.501 V19.9.0 clause 5.30.3.3: “The AMF shall provide the UE with the CAG information when the UDM indicates that the CAG
 * information within the Access and Mobility Subscription data has been changed.”
 *
 * TS 23.501 V19.9.0 clause 5.30.3.3: “The AMF may update the UE using either the UE Configuration Update procedure after
 * registration procedure is completed, or by including the new CAG information in the Registration Accept or in the
 * Registration Reject or in the Deregistration Request or in the Service Reject.”
 *
 * TS 23.501 V19.9.0 clause 5.30.3.3: “NOTE 2: If the UE supports CAG but not CAG with validity information and there are
 * entries of the Allowed CAG list that are associated with time validity information in the subscription data, the CAG
 * Identifier of the corresponding entry in subscription data can be provided to the UE without time validity information when
 * the validity condition is evaluated as true and removed when the evaluation changes to false.”
 */
static void test_93b28d4a5e21_the_registration_accept_gives_the_cag_information_when_the_udm_indicates_a_change(void)
{
    amf_gnb_t *gnb = add_gnb(0x00cc07, 41007);
    amf_ue_t *amf_ue = register_ue(gnb, 13, NULL, 0, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, true, "imsi-999700000000031");
    OpenAPI_cag_data_t *data;
    ogs_nas_5gs_message_t decoded;
    ogs_pkbuf_t *pkbuf;
    uint8_t buf[256];
    int length;

    if (!amf_ue)
        return;

    /* what is given at the time: the CAG Identifier with a time validity that holds (0b), not the one that does not (0c) */
    data = cag_data("{\"cagInfos\": {\"" PLMN_999_70 "\": {\"allowedCagList\": [\"0000000a\"]}},"
            "\"conditionalCagInfos\": {\"" PLMN_999_70 "\": {\"allowedCagList\": [\"0000000b\", \"0000000c\"],"
            " \"cagSpecificValidTimePeriodList\": {"
            "\"0000000b\": [{\"startTime\": \"2026-06-01T00:00:00Z\", \"endTime\": \"2026-06-30T23:59:59Z\"}],"
            "\"0000000c\": [{\"startTime\": \"2026-07-01T00:00:00Z\"}]}}},"
            "\"provisioningTime\": \"2026-06-15T12:00:00Z\"}");
    amf_ue_set_cag_data(amf_ue, data);
    OpenAPI_cag_data_free(data);
    length = amf_ue_build_cag_information_list(amf_ue, at("2026-06-15T12:00:00Z"), buf, sizeof(buf));
    {
        static const uint8_t expected[] = { 0x0c, 0x99, 0xf9, 0x07, 0x00, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x0b };

        CHECK(length == sizeof(expected));
        CHECK(length == sizeof(expected) && !memcmp(buf, expected, sizeof(expected)));
    }
    length = amf_ue_build_cag_information_list(amf_ue, at("2026-07-15T12:00:00Z"), buf, sizeof(buf));
    {
        static const uint8_t expected[] = { 0x0c, 0x99, 0xf9, 0x07, 0x00, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x0c };

        CHECK(length == sizeof(expected));
        CHECK(length == sizeof(expected) && !memcmp(buf, expected, sizeof(expected)));
    }
    /* the contents do not fit */
    CHECK(amf_ue_build_cag_information_list(amf_ue, at("2026-06-15T12:00:00Z"), buf, 8) == -1);

    /* the Registration Accept carries it */
    data = cag_data(COMPLETE_CAG_DATA);
    amf_ue_set_cag_data(amf_ue, data);
    OpenAPI_cag_data_free(data);
    pkbuf = gmm_build_registration_accept(amf_ue);
    CHECK(pkbuf != NULL);
    if (pkbuf) {
        /* no ciphering and no integrity protection with the null algorithms: the security header is 7 octets */
        CHECK(ogs_pkbuf_pull(pkbuf, 7) != NULL);
        memset(&decoded, 0, sizeof(decoded));
        CHECK(ogs_nas_5gmm_decode(&decoded, pkbuf) == OGS_OK);
        CHECK(decoded.gmm.h.message_type == OGS_NAS_5GS_REGISTRATION_ACCEPT);
        CHECK(decoded.gmm.registration_accept.presencemask & OGS_NAS_5GS_REGISTRATION_ACCEPT_CAG_INFORMATION_LIST_PRESENT);
        CHECK(decoded.gmm.registration_accept.cag_information_list.length == sizeof(expected_cag_information));
        CHECK(decoded.gmm.registration_accept.cag_information_list.length == sizeof(expected_cag_information) &&
                !memcmp(decoded.gmm.registration_accept.cag_information_list.buffer, expected_cag_information,
                    sizeof(expected_cag_information)));
        ogs_pkbuf_free(pkbuf);
    }

    /* the UDM has not indicated a change: the Registration Accept has no CAG information list */
    data = cag_data("{\"cagInfos\": {\"" PLMN_999_70 "\": {\"allowedCagList\": [\"0000000a\"]}}}");
    amf_ue_set_cag_data(amf_ue, data);
    OpenAPI_cag_data_free(data);
    CHECK(amf_ue_build_cag_information_list(amf_ue, at("2026-06-15T12:00:00Z"), buf, sizeof(buf)) == -1);
    pkbuf = gmm_build_registration_accept(amf_ue);
    CHECK(pkbuf != NULL);
    if (pkbuf) {
        CHECK(ogs_pkbuf_pull(pkbuf, 7) != NULL);
        memset(&decoded, 0, sizeof(decoded));
        CHECK(ogs_nas_5gmm_decode(&decoded, pkbuf) == OGS_OK);
        CHECK(!(decoded.gmm.registration_accept.presencemask & OGS_NAS_5GS_REGISTRATION_ACCEPT_CAG_INFORMATION_LIST_PRESENT));
        ogs_pkbuf_free(pkbuf);
    }

    /* a UE that does not support CAG is not given any, even when the UDM indicates a change */
    data = cag_data(COMPLETE_CAG_DATA);
    amf_ue_set_cag_data(amf_ue, data);
    OpenAPI_cag_data_free(data);
    amf_ue->gmm_capability.closed_access_group = false;
    pkbuf = gmm_build_registration_accept(amf_ue);
    CHECK(pkbuf != NULL);
    if (pkbuf) {
        CHECK(ogs_pkbuf_pull(pkbuf, 7) != NULL);
        memset(&decoded, 0, sizeof(decoded));
        CHECK(ogs_nas_5gmm_decode(&decoded, pkbuf) == OGS_OK);
        CHECK(!(decoded.gmm.registration_accept.presencemask & OGS_NAS_5GS_REGISTRATION_ACCEPT_CAG_INFORMATION_LIST_PRESENT));
        ogs_pkbuf_free(pkbuf);
    }

    remove_ue(amf_ue);
    drain(gnb);
}

/*
 * TS 23.501 V19.9.0 clause 5.30.3.4: “The AMF shall then release the NAS signalling connection for the UE by triggering the AN
 * release procedure.”
 *
 * TS 23.501 V19.9.0 clause 5.30.3.3: “The AMF may update the UE using either the UE Configuration Update procedure after
 * registration procedure is completed, or by including the new CAG information in the Registration Accept or in the
 * Registration Reject or in the Deregistration Request or in the Service Reject.”
 */
static void test_93b28d4a5e21_the_service_request_is_rejected_and_the_nas_signalling_connection_is_released(void)
{
    static const uint32_t cell[] = { 0x0000000b };
    amf_gnb_t *gnb = add_gnb(0x00cc08, 41008);
    amf_ue_t *amf_ue = register_ue(gnb, 14, cell, 1, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, true, "imsi-999700000000032");
    OpenAPI_cag_data_t *data;
    ran_ue_t *ran_ue;
    ogs_nas_5gs_message_t decoded;
    ogs_pkbuf_t *nas, *queued;
    ogs_ngap_message_t ngap;
    int i, release_ies = 0;

    if (!amf_ue)
        return;
    ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    data = cag_data(COMPLETE_CAG_DATA);
    amf_ue_set_cag_data(amf_ue, data);
    OpenAPI_cag_data_free(data);
    amf_ue->nas.message_type = OGS_NAS_5GS_SERVICE_REQUEST;
    CHECK(amf_ue_check_cag_access(amf_ue, ran_ue, at("2026-06-15T12:00:00Z")) ==
            OGS_5GMM_CAUSE_NOT_AUTHORIZED_FOR_THIS_CAG_OR_AUITHORIZED_FOR_CAG_CELLS_ONLY);

    CHECK(amf_cag_reject_service_request(ran_ue, amf_ue,
                OGS_5GMM_CAUSE_NOT_AUTHORIZED_FOR_THIS_CAG_OR_AUITHORIZED_FOR_CAG_CELLS_ONLY) == OGS_OK);

    /* first the Service Reject with the cause and the CAG information list */
    nas = take_downlink_nas_pdu(gnb);
    CHECK(nas != NULL);
    if (nas) {
        memset(&decoded, 0, sizeof(decoded));
        CHECK(ogs_nas_5gmm_decode(&decoded, nas) == OGS_OK);
        CHECK(decoded.gmm.h.message_type == OGS_NAS_5GS_SERVICE_REJECT);
        CHECK(decoded.gmm.service_reject.gmm_cause ==
                OGS_5GMM_CAUSE_NOT_AUTHORIZED_FOR_THIS_CAG_OR_AUITHORIZED_FOR_CAG_CELLS_ONLY);
        CHECK(decoded.gmm.service_reject.presencemask & OGS_NAS_5GS_SERVICE_REJECT_CAG_INFORMATION_LIST_PRESENT);
        CHECK(decoded.gmm.service_reject.cag_information_list.length == sizeof(expected_cag_information));
        CHECK(decoded.gmm.service_reject.cag_information_list.length == sizeof(expected_cag_information) &&
                !memcmp(decoded.gmm.service_reject.cag_information_list.buffer, expected_cag_information,
                    sizeof(expected_cag_information)));
        ogs_pkbuf_free(nas);
    }

    /* then the release of the NAS signalling connection: the UE Context Release Command, for the NG context only */
    queued = ogs_list_first(&gnb->sctp.write_queue);
    CHECK(queued != NULL);
    if (queued) {
        ogs_list_remove(&gnb->sctp.write_queue, queued);
        memset(&ngap, 0, sizeof(ngap));
        CHECK(ogs_ngap_decode(&ngap, queued) == OGS_OK);
        CHECK(ngap.present == NGAP_NGAP_PDU_PR_initiatingMessage &&
                ngap.choice.initiatingMessage->procedureCode == NGAP_ProcedureCode_id_UEContextRelease);
        if (ngap.present == NGAP_NGAP_PDU_PR_initiatingMessage &&
                ngap.choice.initiatingMessage->procedureCode == NGAP_ProcedureCode_id_UEContextRelease) {
            NGAP_UEContextReleaseCommand_t *command =
                ngap.choice.initiatingMessage->value.choice.UEContextReleaseCommand;

            for (i = 0; command && i < OGS_ASN_LIST_COUNT(command->protocolIEs); i++) {
                NGAP_UEContextReleaseCommand_IEs_t *ie = OGS_ASN_LIST_GET(command->protocolIEs, i);

                if (ie->id == NGAP_ProtocolIE_ID_id_Cause) {
                    release_ies++;
                    CHECK(ie->value.choice.Cause->present == NGAP_Cause_PR_nas);
                    CHECK(ie->value.choice.Cause->choice.nas == NGAP_CauseNas_normal_release);
                }
            }
        }
        CHECK(release_ies == 1);
        ogs_ngap_free(&ngap);
        ogs_pkbuf_free(queued);
    }
    CHECK(ogs_list_first(&gnb->sctp.write_queue) == NULL);
    CHECK(ran_ue->ue_ctx_rel_action == NGAP_UE_CTX_REL_NG_CONTEXT_REMOVE);

    remove_ue(amf_ue);
    drain(gnb);
}

/* ---- the Allowed CAG list in the NGAP Mobility Restriction List ------------------------------------------------------------- */

/* The CAG information of a UE with the validity that holds now ("0000000b"), the one that ended ("0000000c") and a permanent
 * one ("0000000a"); the UE is only allowed to access CAG cells when \p cag_only */
static OpenAPI_cag_data_t *cag_data_for_the_ran(bool cag_only)
{
    return cag_data(cag_only ?
            "{\"cagInfos\": {\"" PLMN_999_70 "\": {\"allowedCagList\": [\"0000000a\"], \"cagOnlyIndicator\": true}},"
            "\"conditionalCagInfos\": {\"" PLMN_999_70 "\": {\"allowedCagList\": [\"0000000b\", \"0000000c\"],"
            " \"cagSpecificValidTimePeriodList\": {"
            "\"0000000b\": [{\"startTime\": \"2000-01-01T00:00:00Z\", \"endTime\": \"2099-12-31T23:59:59Z\"}],"
            "\"0000000c\": [{\"startTime\": \"2000-01-01T00:00:00Z\", \"endTime\": \"2001-01-01T00:00:00Z\"}]}}},"
            "\"provisioningTime\": \"2026-06-15T12:00:00Z\"}" :
            "{\"cagInfos\": {\"" PLMN_999_70 "\": {\"allowedCagList\": [\"0000000a\"]}},"
            "\"conditionalCagInfos\": {\"" PLMN_999_70 "\": {\"allowedCagList\": [\"0000000b\", \"0000000c\"],"
            " \"cagSpecificValidTimePeriodList\": {"
            "\"0000000b\": [{\"startTime\": \"2000-01-01T00:00:00Z\", \"endTime\": \"2099-12-31T23:59:59Z\"}],"
            "\"0000000c\": [{\"startTime\": \"2000-01-01T00:00:00Z\", \"endTime\": \"2001-01-01T00:00:00Z\"}]}}},"
            "\"provisioningTime\": \"2026-06-15T12:00:00Z\"}");
}

/* The Mobility Restriction List of an NGAP message (\p decoded, a message of the procedure \p code), NULL if it has none */
static NGAP_MobilityRestrictionList_t *mobility_restriction_list_of(ogs_ngap_message_t *decoded, long code)
{
    int i;

    if (decoded->present != NGAP_NGAP_PDU_PR_initiatingMessage || decoded->choice.initiatingMessage->procedureCode != code)
        return NULL;
    if (code == NGAP_ProcedureCode_id_InitialContextSetup) {
        NGAP_InitialContextSetupRequest_t *m = decoded->choice.initiatingMessage->value.choice.InitialContextSetupRequest;

        for (i = 0; m && i < OGS_ASN_LIST_COUNT(m->protocolIEs); i++) {
            NGAP_InitialContextSetupRequestIEs_t *ie = OGS_ASN_LIST_GET(m->protocolIEs, i);

            if (ie->id == NGAP_ProtocolIE_ID_id_MobilityRestrictionList) {
                CHECK(ie->criticality == NGAP_Criticality_ignore);
                return ie->value.choice.MobilityRestrictionList;
            }
        }
    } else if (code == NGAP_ProcedureCode_id_HandoverResourceAllocation) {
        NGAP_HandoverRequest_t *m = decoded->choice.initiatingMessage->value.choice.HandoverRequest;

        for (i = 0; m && i < OGS_ASN_LIST_COUNT(m->protocolIEs); i++) {
            NGAP_HandoverRequestIEs_t *ie = OGS_ASN_LIST_GET(m->protocolIEs, i);

            if (ie->id == NGAP_ProtocolIE_ID_id_MobilityRestrictionList) {
                CHECK(ie->criticality == NGAP_Criticality_ignore);
                return ie->value.choice.MobilityRestrictionList;
            }
        }
    } else if (code == NGAP_ProcedureCode_id_DownlinkNASTransport) {
        NGAP_DownlinkNASTransport_t *m = decoded->choice.initiatingMessage->value.choice.DownlinkNASTransport;

        for (i = 0; m && i < OGS_ASN_LIST_COUNT(m->protocolIEs); i++) {
            NGAP_DownlinkNASTransport_IEs_t *ie = OGS_ASN_LIST_GET(m->protocolIEs, i);

            if (ie->id == NGAP_ProtocolIE_ID_id_MobilityRestrictionList) {
                CHECK(ie->criticality == NGAP_Criticality_ignore);
                return ie->value.choice.MobilityRestrictionList;
            }
        }
    }
    return NULL;
}

/* Whether the Mobility Restriction List gives the Allowed PNI-NPN List of PLMN 999-70 with exactly the CAG Identifiers
 * \p ids and the PNI-NPN Restricted value \p restricted */
static bool allowed_cag_list_is(NGAP_MobilityRestrictionList_t *list, long restricted, const uint32_t *ids, int num_of_id)
{
    static const uint8_t plmn[] = { 0x99, 0xf9, 0x07 };
    NGAP_ProtocolExtensionContainer_14713P220_t *extensions;
    NGAP_MobilityRestrictionList_ExtIEs_t *extension;
    NGAP_NPN_MobilityInformation_t *npn;
    NGAP_Allowed_PNI_NPN_Item_t *item;
    int i;

    if (!list || list->servingPLMN.size != 3 || memcmp(list->servingPLMN.buf, plmn, 3))
        return false;
    extensions = (NGAP_ProtocolExtensionContainer_14713P220_t *)list->iE_Extensions;
    if (!extensions || extensions->list.count != 1)
        return false;
    extension = extensions->list.array[0];
    if (extension->id != NGAP_ProtocolIE_ID_id_NPN_MobilityInformation || extension->criticality != NGAP_Criticality_reject ||
            extension->extensionValue.present != NGAP_MobilityRestrictionList_ExtIEs__extensionValue_PR_NPN_MobilityInformation)
        return false;
    npn = extension->extensionValue.choice.NPN_MobilityInformation;
    if (!npn || npn->present != NGAP_NPN_MobilityInformation_PR_pNI_NPN_MobilityInformation ||
            !npn->choice.pNI_NPN_MobilityInformation || !npn->choice.pNI_NPN_MobilityInformation->allowed_PNI_NPI_List ||
            npn->choice.pNI_NPN_MobilityInformation->allowed_PNI_NPI_List->list.count != 1)
        return false;
    item = npn->choice.pNI_NPN_MobilityInformation->allowed_PNI_NPI_List->list.array[0];
    if (item->pLMNIdentity.size != 3 || memcmp(item->pLMNIdentity.buf, plmn, 3) || item->pNI_NPN_restricted != restricted ||
            !item->allowed_CAG_List_per_PLMN || item->allowed_CAG_List_per_PLMN->list.count != num_of_id)
        return false;
    for (i = 0; i < num_of_id; i++) {
        uint32_t id = 0;

        ogs_asn_BIT_STRING_to_uint32(item->allowed_CAG_List_per_PLMN->list.array[i], &id);
        if (id != ids[i])
            return false;
    }
    return true;
}

/*
 * TS 38.413 V19.4.0 clause 8.3.1.2: “The NG-RAN node shall consider that roaming or access to CAG cells is only allowed if the Allowed PNI-NPN List IE is contained in the INITIAL CONTEXT SETUP REQUEST message, as described in TS 23.501 [9].”
 *
 * TS 23.501 V19.9.0 clause 5.30.3.4: “The Mobility Restrictions shall be able to restrict the UE's mobility according to the Allowed CAG list (if configured in the subscription) and include an indication whether the UE is only allowed to access 5GS via CAG cells (if configured in the subscription) as described in clause 5.30.3.3;”
 */
static void test_93b28d4a5e21_the_initial_context_setup_request_carries_the_allowed_cag_list_in_the_mobility_restriction_list(void)
{
    static const uint32_t cell[] = { 0x0000000b };
    static const uint32_t allowed_now[] = { 0x0000000a, 0x0000000b };
    static const uint32_t cag_only_now[] = { 0x0000000a, 0x0000000b };
    amf_gnb_t *gnb = add_gnb(0x00cc11, 41011);
    amf_ue_t *amf_ue = register_ue(gnb, 21, cell, 1, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, true, "imsi-999700000000041");
    OpenAPI_cag_data_t *data;
    ogs_ngap_message_t decoded;
    ogs_pkbuf_t *pkbuf;

    if (!amf_ue)
        return;

    /* a subscription without CAG information: no Mobility Restriction List, the NG-RAN node allows no CAG cell */
    pkbuf = ngap_ue_build_initial_context_setup_request(amf_ue, NULL);
    CHECK(pkbuf != NULL);
    if (pkbuf) {
        memset(&decoded, 0, sizeof(decoded));
        CHECK(ogs_ngap_decode(&decoded, pkbuf) == OGS_OK);
        CHECK(mobility_restriction_list_of(&decoded, NGAP_ProcedureCode_id_InitialContextSetup) == NULL);
        ogs_ngap_free(&decoded);
        ogs_pkbuf_free(pkbuf);
    }

    /* the Allowed CAG list at the time: the permanent CAG Identifier and the one whose validity holds, not the one that ended */
    data = cag_data_for_the_ran(false);
    amf_ue_set_cag_data(amf_ue, data);
    OpenAPI_cag_data_free(data);
    /* the AMF evaluates the time validity again when it changes, from the time that the NG-RAN node is given the list */
    ogs_timer_stop(amf_ue->cag_validity.timer);
    pkbuf = ngap_ue_build_initial_context_setup_request(amf_ue, NULL);
    CHECK(amf_ue->cag_validity.timer->running);
    CHECK(pkbuf != NULL);
    if (pkbuf) {
        memset(&decoded, 0, sizeof(decoded));
        CHECK(ogs_ngap_decode(&decoded, pkbuf) == OGS_OK);
        CHECK(allowed_cag_list_is(mobility_restriction_list_of(&decoded, NGAP_ProcedureCode_id_InitialContextSetup),
                    NGAP_Allowed_PNI_NPN_Item__pNI_NPN_restricted_not_restricted, allowed_now, 2));
        ogs_ngap_free(&decoded);
        ogs_pkbuf_free(pkbuf);
    }

    /* the one of the service request that sets up PDU session resources has it too */
    {
        amf_sess_t *sess = amf_sess_add(amf_ue, 1);

        CHECK(sess != NULL);
        if (sess) {
            pkbuf = ngap_sess_build_initial_context_setup_request(ran_ue_find_by_id(amf_ue->ran_ue_id), sess, NULL, NULL);
            CHECK(pkbuf != NULL);
            if (pkbuf) {
                memset(&decoded, 0, sizeof(decoded));
                CHECK(ogs_ngap_decode(&decoded, pkbuf) == OGS_OK);
                CHECK(allowed_cag_list_is(mobility_restriction_list_of(&decoded, NGAP_ProcedureCode_id_InitialContextSetup),
                            NGAP_Allowed_PNI_NPN_Item__pNI_NPN_restricted_not_restricted, allowed_now, 2));
                ogs_ngap_free(&decoded);
                ogs_pkbuf_free(pkbuf);
            }
        }
    }

    /* the UE is only allowed to access 5GS via CAG cells: restricted */
    data = cag_data_for_the_ran(true);
    amf_ue_set_cag_data(amf_ue, data);
    OpenAPI_cag_data_free(data);
    pkbuf = ngap_ue_build_initial_context_setup_request(amf_ue, NULL);
    CHECK(pkbuf != NULL);
    if (pkbuf) {
        memset(&decoded, 0, sizeof(decoded));
        CHECK(ogs_ngap_decode(&decoded, pkbuf) == OGS_OK);
        CHECK(allowed_cag_list_is(mobility_restriction_list_of(&decoded, NGAP_ProcedureCode_id_InitialContextSetup),
                    NGAP_Allowed_PNI_NPN_Item__pNI_NPN_restricted_restricted, cag_only_now, 2));
        ogs_ngap_free(&decoded);
        ogs_pkbuf_free(pkbuf);
    }

    /* no CAG Identifier is allowed now: there is no Allowed CAG List per PLMN to give (it has at least one entry) */
    data = cag_data("{\"cagInfos\": {\"001-01\": {\"allowedCagList\": [\"0000000a\"]}},"
            "\"conditionalCagInfos\": {\"" PLMN_999_70 "\": {\"allowedCagList\": [\"0000000c\"],"
            " \"validTimePeriod\": {\"startTime\": \"2000-01-01T00:00:00Z\", \"endTime\": \"2001-01-01T00:00:00Z\"}}}}");
    amf_ue_set_cag_data(amf_ue, data);
    OpenAPI_cag_data_free(data);
    pkbuf = ngap_ue_build_initial_context_setup_request(amf_ue, NULL);
    CHECK(pkbuf != NULL);
    if (pkbuf) {
        memset(&decoded, 0, sizeof(decoded));
        CHECK(ogs_ngap_decode(&decoded, pkbuf) == OGS_OK);
        CHECK(mobility_restriction_list_of(&decoded, NGAP_ProcedureCode_id_InitialContextSetup) == NULL);
        ogs_ngap_free(&decoded);
        ogs_pkbuf_free(pkbuf);
    }

    remove_ue(amf_ue);
    drain(gnb);
}

/*
 * TS 38.413 V19.4.0 clause 8.4.2.2: “The NG-RAN node shall consider that roaming or access to CAG cells is only allowed if the Allowed PNI-NPN List IE is contained in the HANDOVER REQUEST message, as described in TS 23.501 [9].”
 */
static void test_93b28d4a5e21_the_handover_request_carries_the_allowed_cag_list_in_the_mobility_restriction_list(void)
{
    static const uint32_t cell[] = { 0x0000000b };
    static const uint32_t allowed_now[] = { 0x0000000a, 0x0000000b };
    amf_gnb_t *gnb = add_gnb(0x00cc12, 41012);
    amf_ue_t *amf_ue = register_ue(gnb, 22, cell, 1, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, true, "imsi-999700000000042");
    OpenAPI_cag_data_t *data;
    ran_ue_t *source_ue, *target_ue;
    uint8_t container[] = { 0x40 };
    ogs_ngap_message_t decoded;
    ogs_pkbuf_t *pkbuf;

    if (!amf_ue)
        return;
    source_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    target_ue = ran_ue_add(gnb, 23);
    ogs_assert(target_ue);
    source_ue_associate_target_ue(source_ue, target_ue);
    ogs_asn_buffer_to_OCTET_STRING(container, sizeof(container), &amf_ue->handover.container);
    amf_ue->handover.type = NGAP_HandoverType_intra5gs;
    amf_ue->handover.group = NGAP_Cause_PR_radioNetwork;
    amf_ue->handover.cause = NGAP_CauseRadioNetwork_handover_desirable_for_radio_reason;
    data = cag_data_for_the_ran(false);
    amf_ue_set_cag_data(amf_ue, data);
    OpenAPI_cag_data_free(data);

    pkbuf = ngap_build_handover_request(target_ue);
    CHECK(pkbuf != NULL);
    if (pkbuf) {
        memset(&decoded, 0, sizeof(decoded));
        CHECK(ogs_ngap_decode(&decoded, pkbuf) == OGS_OK);
        CHECK(allowed_cag_list_is(mobility_restriction_list_of(&decoded, NGAP_ProcedureCode_id_HandoverResourceAllocation),
                    NGAP_Allowed_PNI_NPN_Item__pNI_NPN_restricted_not_restricted, allowed_now, 2));
        ogs_ngap_free(&decoded);
        ogs_pkbuf_free(pkbuf);
    }

    source_ue_deassociate_target_ue(source_ue);
    ran_ue_remove(target_ue);
    remove_ue(amf_ue);
    drain(gnb);
}

/*
 * TS 38.413 V19.4.0 clause 8.6.2.2: “If the Mobility Restriction List IE is contained in the DOWNLINK NAS TRANSPORT message, the NG-RAN node shall overwrite any previously stored mobility restriction information in the UE context.”
 */
static void test_93b28d4a5e21_a_changed_allowed_cag_list_goes_to_the_ng_ran_node_with_the_downlink_nas_transport(void)
{
    static const uint32_t cell[] = { 0x0000000b };
    static const uint32_t allowed_now[] = { 0x0000000a, 0x0000000b };
    amf_gnb_t *gnb = add_gnb(0x00cc13, 41013);
    amf_ue_t *amf_ue = register_ue(gnb, 24, cell, 1, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, true, "imsi-999700000000043");
    OpenAPI_cag_data_t *data;
    ran_ue_t *ran_ue;
    ogs_ngap_message_t decoded;
    ogs_pkbuf_t *pkbuf;

    if (!amf_ue)
        return;
    ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    data = cag_data_for_the_ran(false);
    amf_ue_set_cag_data(amf_ue, data);
    OpenAPI_cag_data_free(data);

    /* nothing changed: the message has no Mobility Restriction List */
    pkbuf = ogs_pkbuf_alloc(NULL, 4);
    ogs_pkbuf_put_u32(pkbuf, 0);
    pkbuf = ngap_build_downlink_nas_transport(ran_ue, amf_ue, pkbuf, false, false);
    CHECK(pkbuf != NULL);
    if (pkbuf) {
        memset(&decoded, 0, sizeof(decoded));
        CHECK(ogs_ngap_decode(&decoded, pkbuf) == OGS_OK);
        CHECK(mobility_restriction_list_of(&decoded, NGAP_ProcedureCode_id_DownlinkNASTransport) == NULL);
        ogs_ngap_free(&decoded);
        ogs_pkbuf_free(pkbuf);
    }

    /* the Allowed CAG list changed: the next message carries it, once */
    amf_ue->cag_mrl_pending = true;
    pkbuf = ogs_pkbuf_alloc(NULL, 4);
    ogs_pkbuf_put_u32(pkbuf, 0);
    pkbuf = ngap_build_downlink_nas_transport(ran_ue, amf_ue, pkbuf, false, false);
    CHECK(pkbuf != NULL);
    if (pkbuf) {
        memset(&decoded, 0, sizeof(decoded));
        CHECK(ogs_ngap_decode(&decoded, pkbuf) == OGS_OK);
        CHECK(allowed_cag_list_is(mobility_restriction_list_of(&decoded, NGAP_ProcedureCode_id_DownlinkNASTransport),
                    NGAP_Allowed_PNI_NPN_Item__pNI_NPN_restricted_not_restricted, allowed_now, 2));
        ogs_ngap_free(&decoded);
        ogs_pkbuf_free(pkbuf);
    }
    CHECK(!amf_ue->cag_mrl_pending);

    remove_ue(amf_ue);
    drain(gnb);
}


/* ---- the UE Configuration Update with the CAG information, its acknowledgement, and the revoke of the access --------------- */

/* What the AMF sends to the UDM goes through the discovery of the NF: it is caught by wrapping the sending (ld --wrap), and the
 * answers of the AMF to the UDM are caught with the sending of the response */
static struct {
    int count;
    char *method;
    char *path;
    char *content;
} to_udm;
static int sent_status;

int __wrap_ogs_sbi_discover_and_send(ogs_sbi_xact_t *xact);
bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);

int __wrap_ogs_sbi_discover_and_send(ogs_sbi_xact_t *xact)
{
    ogs_sbi_request_t *request = xact->request;

    to_udm.count++;
    ogs_free(to_udm.method);
    ogs_free(to_udm.path);
    ogs_free(to_udm.content);
    to_udm.method = ogs_strdup(request->h.method);
    to_udm.path = ogs_msprintf("/%s/%s/%s/%s/%s", request->h.service.name, request->h.api.version,
            request->h.resource.component[0], request->h.resource.component[1],
            request->h.resource.component[2] ? request->h.resource.component[2] : "");
    to_udm.content = request->http.content ? ogs_strndup(request->http.content, request->http.content_length) : NULL;
    ogs_sbi_xact_remove(xact);
    return OGS_OK;
}

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    (void)stream;
    sent_status = response->status;
    ogs_sbi_response_free(response);
    return true;
}

static void forget_the_request_to_the_udm(void)
{
    ogs_free(to_udm.method);
    ogs_free(to_udm.path);
    ogs_free(to_udm.content);
    memset(&to_udm, 0, sizeof(to_udm));
}

/* The first DOWNLINK NAS TRANSPORT that the AMF has queued for the NG-RAN node (removed from the queue): its NAS PDU, and the NGAP
 * message in \p decoded (the caller frees it with ogs_ngap_free() when it returns a PDU) */
static ogs_pkbuf_t *take_downlink_nas_transport(amf_gnb_t *gnb, ogs_ngap_message_t *decoded)
{
    ogs_pkbuf_t *queued = ogs_list_first(&gnb->sctp.write_queue), *nas = NULL;
    NGAP_DownlinkNASTransport_t *message = NULL;
    int i;

    if (!queued)
        return NULL;
    ogs_list_remove(&gnb->sctp.write_queue, queued);
    memset(decoded, 0, sizeof(*decoded));
    CHECK(ogs_ngap_decode(decoded, queued) == OGS_OK);
    ogs_pkbuf_free(queued);
    if (decoded->present != NGAP_NGAP_PDU_PR_initiatingMessage ||
            decoded->choice.initiatingMessage->procedureCode != NGAP_ProcedureCode_id_DownlinkNASTransport) {
        CHECK(false);
        ogs_ngap_free(decoded);
        return NULL;
    }
    message = decoded->choice.initiatingMessage->value.choice.DownlinkNASTransport;
    for (i = 0; message && i < OGS_ASN_LIST_COUNT(message->protocolIEs); i++) {
        NGAP_DownlinkNASTransport_IEs_t *ie = OGS_ASN_LIST_GET(message->protocolIEs, i);

        if (ie->id == NGAP_ProtocolIE_ID_id_NAS_PDU) {
            nas = ogs_pkbuf_alloc(NULL, ie->value.choice.NAS_PDU->size);
            ogs_pkbuf_put_data(nas, ie->value.choice.NAS_PDU->buf, ie->value.choice.NAS_PDU->size);
        }
    }
    if (!nas)
        ogs_ngap_free(decoded);
    return nas;
}

/* The cause (NAS group) of the UE Context Release Command that the AMF has queued for the NG-RAN node (removed from the queue), -1
 * if there is none */
static int take_ue_context_release_nas_cause(amf_gnb_t *gnb)
{
    ogs_pkbuf_t *queued = ogs_list_first(&gnb->sctp.write_queue);
    ogs_ngap_message_t ngap;
    int cause = -1, i;

    if (!queued)
        return -1;
    ogs_list_remove(&gnb->sctp.write_queue, queued);
    memset(&ngap, 0, sizeof(ngap));
    CHECK(ogs_ngap_decode(&ngap, queued) == OGS_OK);
    if (ngap.present == NGAP_NGAP_PDU_PR_initiatingMessage &&
            ngap.choice.initiatingMessage->procedureCode == NGAP_ProcedureCode_id_UEContextRelease) {
        NGAP_UEContextReleaseCommand_t *command = ngap.choice.initiatingMessage->value.choice.UEContextReleaseCommand;

        for (i = 0; command && i < OGS_ASN_LIST_COUNT(command->protocolIEs); i++) {
            NGAP_UEContextReleaseCommand_IEs_t *ie = OGS_ASN_LIST_GET(command->protocolIEs, i);

            if (ie->id == NGAP_ProtocolIE_ID_id_Cause && ie->value.choice.Cause->present == NGAP_Cause_PR_nas)
                cause = ie->value.choice.Cause->choice.nas;
        }
    }
    ogs_ngap_free(&ngap);
    ogs_pkbuf_free(queued);
    return cause;
}

/* The UE Configuration Update Command that the AMF has sent: the NAS message, the NGAP message in \p ngap */
static bool take_configuration_update_command(amf_gnb_t *gnb, ogs_ngap_message_t *ngap, ogs_nas_5gs_message_t *command)
{
    ogs_pkbuf_t *nas = take_downlink_nas_transport(gnb, ngap);

    memset(command, 0, sizeof(*command));
    if (!nas)
        return false;
    /* integrity protected (the null algorithms are used): the security header is 7 octets */
    if (nas->len > 7 && (nas->data[1] & 0x0f) != 0)
        CHECK(ogs_pkbuf_pull(nas, 7) != NULL);
    CHECK(ogs_nas_5gmm_decode(command, nas) == OGS_OK);
    ogs_pkbuf_free(nas);
    CHECK(command->gmm.h.message_type == OGS_NAS_5GS_CONFIGURATION_UPDATE_COMMAND);
    return command->gmm.h.message_type == OGS_NAS_5GS_CONFIGURATION_UPDATE_COMMAND;
}

/* The UE Configuration Update Complete that the UE sends, handled by the 5GMM state machine of the registered UE */
static void ue_configuration_update_complete(amf_ue_t *amf_ue)
{
    amf_event_t *e = amf_event_new(AMF_EVENT_5GMM_MESSAGE);
    ogs_nas_5gs_message_t message;

    ogs_assert(e);
    memset(&message, 0, sizeof(message));
    message.gmm.h.message_type = OGS_NAS_5GS_CONFIGURATION_UPDATE_COMPLETE;
    e->amf_ue_id = amf_ue->id;
    e->nas.message = &message;
    amf_ue->sm.state = (ogs_fsm_handler_t)gmm_state_registered;
    gmm_state_registered(&amf_ue->sm, e);
    ogs_event_free(e);
}

/* The expiry of the timer of the time validity of the CAG information, handled by the state \p state of the 5GMM state machine */
static void expire_cag_validity_timer(amf_ue_t *amf_ue, void (*state)(ogs_fsm_t *, amf_event_t *))
{
    amf_event_t *e = amf_event_new(AMF_EVENT_5GMM_TIMER);

    ogs_assert(e);
    e->h.timer_id = AMF_TIMER_CAG_VALIDITY;
    e->amf_ue_id = amf_ue->id;
    amf_ue->sm.state = (ogs_fsm_handler_t)state;
    state(&amf_ue->sm, e);
    ogs_event_free(e);
}

static void set_cag_data(amf_ue_t *amf_ue, const char *json)
{
    OpenAPI_cag_data_t *data = cag_data(json);

    amf_ue_set_cag_data(amf_ue, data);
    if (data)
        OpenAPI_cag_data_free(data);
}

/* A registered UE (supporting CAG) that is given the CAG information \p json, without any message of the registration left */
static amf_ue_t *ue_with_cag_data(amf_gnb_t *gnb, uint64_t ran_ue_ngap_id, const char *supi, const char *json)
{
    static const uint32_t cell[] = { 0x0000000b };
    amf_ue_t *amf_ue = register_ue(gnb, ran_ue_ngap_id, cell, 1, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, true, supi);

    if (!amf_ue)
        return NULL;
    set_cag_data(amf_ue, json);
    drain(gnb);
    forget_the_request_to_the_udm();
    return amf_ue;
}

#define CAG_A_B_C_DATA_JSON \
    "{\"cagInfos\": {\"" PLMN_999_70 "\": {\"allowedCagList\": [\"0000000a\"]}}," \
    "\"conditionalCagInfos\": {\"" PLMN_999_70 "\": {\"allowedCagList\": [\"0000000b\", \"0000000c\"]," \
    " \"cagSpecificValidTimePeriodList\": {" \
    "\"0000000b\": [{\"startTime\": \"2000-01-01T00:00:00Z\", \"endTime\": \"2099-12-31T23:59:59Z\"}]," \
    "\"0000000c\": [{\"startTime\": \"2000-01-01T00:00:00Z\", \"endTime\": \"2001-01-01T00:00:00Z\"}]}}}," \
    "\"provisioningTime\": \"2026-06-15T12:00:00Z\"}"

#define CAG_A_ONLY_DATA_JSON \
    "{\"cagInfos\": {\"" PLMN_999_70 "\": {\"allowedCagList\": [\"0000000a\"]}}," \
    "\"provisioningTime\": \"2026-06-16T12:00:00Z\"}"

/*
 * TS 24.501 V19.9.0 clause 5.4.4.2: “If the AMF needs to update the "CAG information list", the AMF shall include the CAG information list IE or the Extended CAG information list IE in the CONFIGURATION UPDATE COMMAND message.”
 *
 * TS 23.502 V19.10.0 clause 4.2.4.2: “The AMF also uses the Nudm_SDM_Info service operation to provide an acknowledgment to UDM that the UE received CAG information as part of the Mobility Restrictions (if the CAG information was updated), or the Network Slicing Subscription Change Indication (if this was indicated in step 1) and acted upon it.”
 *
 * TS 29.503 V19.7.0 clause 5.2.2.6.5: “The NF service consumer (e.g. AMF) sends a PUT request to the resource representing the UE's Access and Mobility Subscription Data, with the AcknowledgeInfo.”
 *
 * TS 29.503 V19.7.0 clause 6.1.3.22.3.1: “Contains the provisioning time stamp as received within the CagInfo.”
 */
static void test_93b28d4a5e21_the_ue_configuration_update_gives_the_cag_information_and_the_udm_is_told_when_the_ue_acknowledges(void)
{
    static const uint8_t expected[] = { 0x0c, 0x99, 0xf9, 0x07, 0x00, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x0b };
    static const uint32_t allowed_now[] = { 0x0000000a, 0x0000000b };
    amf_gnb_t *gnb = add_gnb(0x00cc14, 41014);
    amf_ue_t *amf_ue = ue_with_cag_data(gnb, 25, "imsi-999700000000044", CAG_A_B_C_DATA_JSON);
    ogs_ngap_message_t ngap;
    ogs_nas_5gs_message_t command;

    if (!amf_ue)
        return;

    CHECK(amf_cag_update_ue(amf_ue, false) == OGS_OK);
    if (take_configuration_update_command(gnb, &ngap, &command)) {
        ogs_nas_5gs_configuration_update_command_t *ucu = &command.gmm.configuration_update_command;

        /* the CAG information list with the CAG Identifiers that are allowed now, and the acknowledgement requested */
        CHECK(ucu->presencemask & OGS_NAS_5GS_CONFIGURATION_UPDATE_COMMAND_CAG_INFORMATION_LIST_PRESENT);
        CHECK(ucu->cag_information_list.length == sizeof(expected));
        CHECK(ucu->cag_information_list.length == sizeof(expected) &&
                !memcmp(ucu->cag_information_list.buffer, expected, sizeof(expected)));
        CHECK(ucu->presencemask & OGS_NAS_5GS_CONFIGURATION_UPDATE_COMMAND_CONFIGURATION_UPDATE_INDICATION_PRESENT);
        CHECK(ucu->configuration_update_indication.acknowledgement_requested);
        /* the Allowed CAG list goes to the NG-RAN node in the same message */
        CHECK(allowed_cag_list_is(mobility_restriction_list_of(&ngap, NGAP_ProcedureCode_id_DownlinkNASTransport),
                    NGAP_Allowed_PNI_NPN_Item__pNI_NPN_restricted_not_restricted, allowed_now, 2));
        ogs_ngap_free(&ngap);
    }
    CHECK(!amf_ue->cag_mrl_pending);
    CHECK(amf_ue->t3555.timer->running);
    /* nothing is sent to the UDM before the UE acknowledges */
    CHECK(to_udm.count == 0);

    /* the UE acknowledges: the AMF tells the UDM which CAG information the UE received, and releases nothing */
    ue_configuration_update_complete(amf_ue);
    CHECK(to_udm.count == 1);
    CHECK(to_udm.method && !strcmp(to_udm.method, "PUT"));
    CHECK(to_udm.path && !strcmp(to_udm.path, "/nudm-sdm/v2/imsi-999700000000044/am-data/cag-ack"));
    CHECK(to_udm.content && !strcmp(to_udm.content, "{\"provisioningTime\":\"2026-06-15T12:00:00Z\"}"));
    CHECK(ogs_list_first(&gnb->sctp.write_queue) == NULL);

    /* a UE Configuration Update Complete of another update has nothing to tell */
    ue_configuration_update_complete(amf_ue);
    CHECK(to_udm.count == 1);

    forget_the_request_to_the_udm();
    remove_ue(amf_ue);
    drain(gnb);
}

/*
 * TS 23.502 V19.10.0 clause 4.2.2.2.2: “The AMF also uses the Nudm_SDM_Info service operation to provide an acknowledgment to UDM that the UE received CAG information, or the Network Slicing Subscription Change Indication (see step 21 and step 22) and acted upon it.”
 */
static void test_93b28d4a5e21_the_registration_complete_after_the_cag_information_of_the_registration_accept_is_told_to_the_udm(void)
{
    amf_gnb_t *gnb = add_gnb(0x00cc15, 41015);
    amf_ue_t *amf_ue = ue_with_cag_data(gnb, 26, "imsi-999700000000045", CAG_A_B_C_DATA_JSON);
    amf_event_t *e;
    ogs_nas_5gs_message_t message;
    ogs_pkbuf_t *pkbuf;

    if (!amf_ue)
        return;

    /* a Registration Accept without the CAG information has nothing to acknowledge */
    set_cag_data(amf_ue, "{\"cagInfos\": {\"" PLMN_999_70 "\": {\"allowedCagList\": [\"0000000a\"]}}}");
    pkbuf = gmm_build_registration_accept(amf_ue);
    CHECK(pkbuf != NULL);
    if (pkbuf)
        ogs_pkbuf_free(pkbuf);
    CHECK(amf_ue->cag.ack_provisioning_time == NULL);

    /* the Registration Accept with the CAG information */
    set_cag_data(amf_ue, CAG_A_B_C_DATA_JSON);
    pkbuf = gmm_build_registration_accept(amf_ue);
    CHECK(pkbuf != NULL);
    if (pkbuf)
        ogs_pkbuf_free(pkbuf);
    CHECK(amf_ue->cag.ack_provisioning_time != NULL);
    CHECK(amf_ue->cag.ack_provisioning_time && !strcmp(amf_ue->cag.ack_provisioning_time, "2026-06-15T12:00:00Z"));
    drain(gnb);

    /* the UE completes the registration */
    e = amf_event_new(AMF_EVENT_5GMM_MESSAGE);
    ogs_assert(e);
    memset(&message, 0, sizeof(message));
    message.gmm.h.message_type = OGS_NAS_5GS_REGISTRATION_COMPLETE;
    e->amf_ue_id = amf_ue->id;
    e->nas.message = &message;
    amf_ue->sm.state = (ogs_fsm_handler_t)gmm_state_initial_context_setup;
    gmm_state_initial_context_setup(&amf_ue->sm, e);
    ogs_event_free(e);
    CHECK(to_udm.count == 1);
    CHECK(to_udm.method && !strcmp(to_udm.method, "PUT"));
    CHECK(to_udm.path && !strcmp(to_udm.path, "/nudm-sdm/v2/imsi-999700000000045/am-data/cag-ack"));
    CHECK(to_udm.content && !strcmp(to_udm.content, "{\"provisioningTime\":\"2026-06-15T12:00:00Z\"}"));
    CHECK(amf_ue->cag.ack_provisioning_time == NULL);

    forget_the_request_to_the_udm();
    amf_ue->sm.state = (ogs_fsm_handler_t)gmm_state_registered;
    remove_ue(amf_ue);
    drain(gnb);
}


/* A change of the subscription that the UDM notifies (Nudm_SDM_Notification): a replace of cagData with \p cag_json */
static void cag_data_notification(amf_ue_t *amf_ue, const char *cag_json)
{
    char text[2048];
    cJSON *json;
    OpenAPI_modification_notification_t *notification;
    ogs_sbi_message_t recvmsg;

    snprintf(text, sizeof(text),
            "{\"notifyItems\":[{\"resourceId\":\"%s/am-data\",\"changes\":"
            "[{\"op\":\"REPLACE\",\"path\":\"/cagData\",\"newValue\":%s}]}]}", amf_ue->supi, cag_json);
    json = cJSON_Parse(text);
    CHECK(json != NULL);
    if (!json)
        return;
    notification = OpenAPI_modification_notification_parseFromJSON(json);
    CHECK(notification != NULL);
    if (notification) {
        memset(&recvmsg, 0, sizeof(recvmsg));
        recvmsg.ModificationNotification = notification;

        sent_status = 0;
        CHECK(amf_namf_callback_handle_sdm_data_change_notify((ogs_sbi_stream_t *)&recvmsg, &recvmsg) == OGS_OK);
        CHECK(sent_status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
        OpenAPI_modification_notification_free(notification);
    }
    cJSON_Delete(json);
}

/*
 * TS 23.501 V19.9.0 clause 5.30.3.3: “The AMF shall provide the UE with the CAG information when the UDM indicates that the CAG information within the Access and Mobility Subscription data has been changed.”
 *
 * TS 23.502 V19.10.0 clause 4.2.4.2: “If the AMF initiated the UE Configuration Update procedure due to receiving Nudm_SDM_Notification and the CAG information has changed such that a CAG Identifier has been removed from the Allowed CAG list or the UE is only allowed to access CAG cells, the AMF shall release the NAS signalling connection by triggering the AN Release procedure for UEs that are not receiving Emergency Services as defined in TS 23.501 [2].”
 *
 * TS 24.501 V19.9.0 clause 5.4.4.2: “then upon completion of the configuration update procedure and if the UE does not have an emergency PDU session, the AMF shall initiate the release of the N1 NAS signalling connection according to clause 5.3.1.3.”
 */
static void test_93b28d4a5e21_a_cag_identifier_that_is_removed_ends_the_access_when_the_ue_has_acknowledged_the_update(void)
{
    amf_gnb_t *gnb = add_gnb(0x00cc16, 41016);
    amf_ue_t *amf_ue = ue_with_cag_data(gnb, 27, "imsi-999700000000046", CAG_A_B_C_DATA_JSON);
    ogs_ngap_message_t ngap;
    ogs_nas_5gs_message_t command;

    if (!amf_ue)
        return;

    /* a CAG Identifier is removed from the Allowed CAG list (0b is no longer in it): the UE is updated, then released */
    cag_data_notification(amf_ue, CAG_A_ONLY_DATA_JSON);
    CHECK(amf_ue->cag_data && amf_ue->cag_data->provisioning_time &&
            !strcmp(amf_ue->cag_data->provisioning_time, "2026-06-16T12:00:00Z"));
    CHECK(amf_ue->cag.release_after_update);
    if (take_configuration_update_command(gnb, &ngap, &command)) {
        static const uint8_t expected[] = { 0x08, 0x99, 0xf9, 0x07, 0x00, 0x00, 0x00, 0x00, 0x0a };
        ogs_nas_5gs_configuration_update_command_t *ucu = &command.gmm.configuration_update_command;

        CHECK(ucu->presencemask & OGS_NAS_5GS_CONFIGURATION_UPDATE_COMMAND_CAG_INFORMATION_LIST_PRESENT);
        CHECK(ucu->cag_information_list.length == sizeof(expected));
        CHECK(ucu->cag_information_list.length == sizeof(expected) &&
                !memcmp(ucu->cag_information_list.buffer, expected, sizeof(expected)));
        ogs_ngap_free(&ngap);
    }
    /* not before the UE has acknowledged */
    CHECK(ogs_list_first(&gnb->sctp.write_queue) == NULL);
    CHECK(to_udm.count == 0);

    ue_configuration_update_complete(amf_ue);
    CHECK(to_udm.count == 1);
    CHECK(to_udm.path && !strcmp(to_udm.path, "/nudm-sdm/v2/imsi-999700000000046/am-data/cag-ack"));
    CHECK(to_udm.content && !strcmp(to_udm.content, "{\"provisioningTime\":\"2026-06-16T12:00:00Z\"}"));
    CHECK(take_ue_context_release_nas_cause(gnb) == NGAP_CauseNas_normal_release);
    CHECK(!amf_ue->cag.release_after_update);

    /* a CAG Identifier that is added does not end the access: the UE is updated and stays connected */
    forget_the_request_to_the_udm();
    cag_data_notification(amf_ue, "{\"cagInfos\": {\"" PLMN_999_70 "\": {\"allowedCagList\": [\"0000000a\", \"0000000d\"]}},"
            "\"provisioningTime\": \"2026-06-17T12:00:00Z\"}");
    CHECK(!amf_ue->cag.release_after_update);
    if (take_configuration_update_command(gnb, &ngap, &command))
        ogs_ngap_free(&ngap);
    ue_configuration_update_complete(amf_ue);
    CHECK(to_udm.count == 1);
    CHECK(to_udm.content && !strcmp(to_udm.content, "{\"provisioningTime\":\"2026-06-17T12:00:00Z\"}"));
    CHECK(take_ue_context_release_nas_cause(gnb) == -1);

    /* the UE is only allowed to access CAG cells from now on: the access ends */
    forget_the_request_to_the_udm();
    cag_data_notification(amf_ue, "{\"cagInfos\": {\"" PLMN_999_70 "\": {\"allowedCagList\": [\"0000000a\", \"0000000d\"],"
            " \"cagOnlyIndicator\": true}}, \"provisioningTime\": \"2026-06-18T12:00:00Z\"}");
    CHECK(amf_ue->cag.release_after_update);
    if (take_configuration_update_command(gnb, &ngap, &command))
        ogs_ngap_free(&ngap);
    ue_configuration_update_complete(amf_ue);
    CHECK(take_ue_context_release_nas_cause(gnb) == NGAP_CauseNas_normal_release);

    /* a UE that has an emergency PDU session keeps its connection */
    {
        amf_sess_t *sess = amf_sess_add(amf_ue, 1);

        CHECK(sess != NULL);
        if (sess) {
            sess->request_type = OGS_NAS_5GS_REQUEST_TYPE_INITIAL_EMERGENCY_REQUEST;
            forget_the_request_to_the_udm();
            cag_data_notification(amf_ue, CAG_A_ONLY_DATA_JSON);
            CHECK(!amf_ue->cag.release_after_update);
            if (take_configuration_update_command(gnb, &ngap, &command))
                ogs_ngap_free(&ngap);
            ue_configuration_update_complete(amf_ue);
            CHECK(to_udm.count == 1);
            CHECK(take_ue_context_release_nas_cause(gnb) == -1);
        }
    }

    forget_the_request_to_the_udm();
    remove_ue(amf_ue);
    drain(gnb);
}

/*
 * TS 23.501 V19.9.0 clause 5.30.3.3: “The AMF may update the UE using either the UE Configuration Update procedure after registration procedure is completed, or by including the new CAG information in the Registration Accept or in the Registration Reject or in the Deregistration Request or in the Service Reject.”
 */
static void test_93b28d4a5e21_a_ue_in_cm_idle_or_without_cag_support_is_not_sent_a_ue_configuration_update(void)
{
    amf_gnb_t *gnb = add_gnb(0x00cc17, 41017);
    amf_ue_t *amf_ue = ue_with_cag_data(gnb, 28, "imsi-999700000000047", CAG_A_B_C_DATA_JSON);
    ran_ue_t *ran_ue;

    if (!amf_ue)
        return;
    ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);

    /* a UE that does not support CAG has no CAG access to end and no CAG information to be given */
    amf_ue->gmm_capability.closed_access_group = false;
    cag_data_notification(amf_ue, CAG_A_ONLY_DATA_JSON);
    CHECK(ogs_list_first(&gnb->sctp.write_queue) == NULL);
    CHECK(amf_ue->cag.ack_provisioning_time == NULL);
    amf_ue->gmm_capability.closed_access_group = true;

    /* a UE in CM-IDLE state is given it with the Registration Accept: the AMF holds the new CAG information */
    ran_ue_remove(ran_ue);
    cag_data_notification(amf_ue, CAG_A_B_C_DATA_JSON);
    CHECK(ogs_list_first(&gnb->sctp.write_queue) == NULL);
    CHECK(amf_ue->cag.ack_provisioning_time == NULL);
    CHECK(amf_ue->cag_data && amf_ue->cag_data->provisioning_time &&
            !strcmp(amf_ue->cag_data->provisioning_time, "2026-06-15T12:00:00Z"));

    forget_the_request_to_the_udm();
    remove_ue(amf_ue);
    drain(gnb);
}

/*
 * TS 23.501 V19.9.0 clause 5.30.3.4: “The AMF shall update the Allowed CAG list in the Mobility Restrictions towards NG-RAN if the evaluation of the time validity information of an entry in the Allowed CAG list changes between true and false, unless the AMF releases the NAS signalling connection to the UE based on operator's policy if the evaluation of the validity condition changes from true to false.”
 */
static void test_93b28d4a5e21_the_amf_knows_when_the_time_validity_of_a_cag_identifier_changes(void)
{
    static const char *data =
        "{\"cagInfos\": {\"" PLMN_999_70 "\": {\"allowedCagList\": [\"0000000a\"]},"
        " \"001-01\": {\"allowedCagList\": [\"00000001\"]}},"
        "\"conditionalCagInfos\": {\"" PLMN_999_70 "\": {\"allowedCagList\": [\"0000000b\", \"0000000c\"],"
        " \"cagSpecificValidTimePeriodList\": {"
        "\"0000000b\": [{\"startTime\": \"2026-06-01T00:00:00Z\", \"endTime\": \"2026-06-30T23:59:59Z\"}],"
        "\"0000000c\": [{\"startTime\": \"2026-07-01T00:00:00Z\"}]}},"
        " \"001-01\": {\"allowedCagList\": [\"00000002\"], \"validTimePeriod\": {\"startTime\": \"2026-06-10T00:00:00Z\"}}},"
        "\"provisioningTime\": \"2026-06-15T12:00:00Z\"}";
    amf_gnb_t *gnb = add_gnb(0x00cc18, 41018);
    amf_ue_t *amf_ue = ue_with_cag_data(gnb, 29, "imsi-999700000000048", data);

    if (!amf_ue)
        return;

    /* the next time at which an entry of the serving PLMN starts or ends to hold (a period holds up to and including its end) */
    CHECK(amf_ue_cag_next_validity_change(amf_ue, at("2026-05-01T00:00:00Z")) == at("2026-06-01T00:00:00Z"));
    CHECK(amf_ue_cag_next_validity_change(amf_ue, at("2026-06-15T12:00:00Z")) == at("2026-06-30T23:59:59Z") + 1);
    CHECK(amf_ue_cag_next_validity_change(amf_ue, at("2026-06-30T23:59:59Z") + 1) == at("2026-07-01T00:00:00Z"));
    /* nothing changes after the last one (the other PLMN is not the serving one) */
    CHECK(amf_ue_cag_next_validity_change(amf_ue, at("2026-07-01T00:00:00Z")) == 0);

    /* the timer runs to it when the AMF gets the CAG information; there is none to wait for in a subscription without any */
    set_cag_data(amf_ue, "{\"cagInfos\": {\"" PLMN_999_70 "\": {\"allowedCagList\": [\"0000000a\"]}}}");
    CHECK(!amf_ue->cag_validity.timer->running);
    set_cag_data(amf_ue, CAG_A_B_C_DATA_JSON);
    CHECK(amf_ue->cag_validity.timer->running);
    amf_ue_set_cag_data(amf_ue, NULL);
    CHECK(!amf_ue->cag_validity.timer->running);

    forget_the_request_to_the_udm();
    remove_ue(amf_ue);
    drain(gnb);
}

/* The Allowed CAG list that the AMF gave to the NG-RAN node: the CAG Identifiers 0a, 0b and 0c, which was true before the end of
 * the validity of 0c (CAG_A_B_C_DATA_JSON) */
static void ng_ran_node_holds_a_b_c(amf_ue_t *amf_ue)
{
    amf_ue->cag.ran_known = true;
    amf_ue->cag.ran_only = false;
    amf_ue->cag.num_of_ran_id = 3;
    amf_ue->cag.ran_id[0] = 0x0000000a;
    amf_ue->cag.ran_id[1] = 0x0000000b;
    amf_ue->cag.ran_id[2] = 0x0000000c;
}

/*
 * TS 23.502 V19.10.0 clause 4.2.4.2: “If the AMF need to update Allowed CAG list to the NG-RAN due to change of validity condition as described in TS 23.501 [2], the AMF may either update NG-RAN and keep the NAS signalling connection or release the NAS signalling connection by triggering the AN Release procedure, without updating Allowed CAG list to the NG-RAN, for the UEs that are not receiving Emergency Services as defined in TS 23.501 [2].”
 *
 * TS 23.501 V19.9.0 clause 5.30.3.4: “The AMF shall update the Allowed CAG list in the Mobility Restrictions towards NG-RAN if the evaluation of the time validity information of an entry in the Allowed CAG list changes between true and false, unless the AMF releases the NAS signalling connection to the UE based on operator's policy if the evaluation of the validity condition changes from true to false.”
 */
static void test_93b28d4a5e21_the_end_of_the_time_validity_of_a_cag_identifier_updates_the_ng_ran_node_and_the_ue(void)
{
    static const uint32_t allowed_now[] = { 0x0000000a, 0x0000000b };
    static const uint8_t expected[] = { 0x0c, 0x99, 0xf9, 0x07, 0x00, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x0b };
    amf_gnb_t *gnb = add_gnb(0x00cc19, 41019);
    amf_ue_t *amf_ue = ue_with_cag_data(gnb, 30, "imsi-999700000000049", CAG_A_B_C_DATA_JSON);
    ogs_ngap_message_t ngap;
    ogs_nas_5gs_message_t command;

    if (!amf_ue)
        return;

    /* nothing changed since the NG-RAN node was given the list: nothing is sent */
    amf_ue->cag.ran_known = true;
    amf_ue->cag.ran_only = false;
    amf_ue->cag.num_of_ran_id = 2;
    amf_ue->cag.ran_id[0] = 0x0000000a;
    amf_ue->cag.ran_id[1] = 0x0000000b;
    expire_cag_validity_timer(amf_ue, gmm_state_registered);
    CHECK(ogs_list_first(&gnb->sctp.write_queue) == NULL);
    CHECK(amf_ue->cag_validity.timer->running);

    /* 0c ended: the Allowed CAG list that the NG-RAN node holds has it still. The NG-RAN node gets the new list with the UE
     * Configuration Update, and the UE stays connected as the others are allowed. */
    ng_ran_node_holds_a_b_c(amf_ue);
    expire_cag_validity_timer(amf_ue, gmm_state_registered);
    if (take_configuration_update_command(gnb, &ngap, &command)) {
        ogs_nas_5gs_configuration_update_command_t *ucu = &command.gmm.configuration_update_command;

        CHECK(allowed_cag_list_is(mobility_restriction_list_of(&ngap, NGAP_ProcedureCode_id_DownlinkNASTransport),
                    NGAP_Allowed_PNI_NPN_Item__pNI_NPN_restricted_not_restricted, allowed_now, 2));
        CHECK(ucu->presencemask & OGS_NAS_5GS_CONFIGURATION_UPDATE_COMMAND_CAG_INFORMATION_LIST_PRESENT);
        CHECK(ucu->cag_information_list.length == sizeof(expected));
        CHECK(ucu->cag_information_list.length == sizeof(expected) &&
                !memcmp(ucu->cag_information_list.buffer, expected, sizeof(expected)));
        ogs_ngap_free(&ngap);
    }
    CHECK(!amf_ue->cag.release_after_update);
    CHECK(amf_ue->cag.num_of_ran_id == 2);
    ue_configuration_update_complete(amf_ue);
    CHECK(take_ue_context_release_nas_cause(gnb) == -1);
    CHECK(amf_ue->cag_validity.timer->running);

    /* no CAG Identifier is left for the NG-RAN node (its list has at least one): the access ends with the release */
    set_cag_data(amf_ue, "{\"cagInfos\": {\"001-01\": {\"allowedCagList\": [\"00000001\"]}},"
            "\"conditionalCagInfos\": {\"" PLMN_999_70 "\": {\"allowedCagList\": [\"0000000c\"],"
            " \"validTimePeriod\": {\"startTime\": \"2000-01-01T00:00:00Z\", \"endTime\": \"2001-01-01T00:00:00Z\"}}},"
            "\"provisioningTime\": \"2026-06-15T12:00:00Z\"}");
    amf_ue->cag.ran_known = true;
    amf_ue->cag.ran_only = false;
    amf_ue->cag.num_of_ran_id = 1;
    amf_ue->cag.ran_id[0] = 0x0000000c;
    expire_cag_validity_timer(amf_ue, gmm_state_registered);
    CHECK(amf_ue->cag.release_after_update);
    if (take_configuration_update_command(gnb, &ngap, &command))
        ogs_ngap_free(&ngap);
    CHECK(take_ue_context_release_nas_cause(gnb) == -1);
    ue_configuration_update_complete(amf_ue);
    CHECK(take_ue_context_release_nas_cause(gnb) == NGAP_CauseNas_normal_release);

    /* the AMF has no CAG information to give the UE (the UDM did not indicate a change): the connection is released at once */
    set_cag_data(amf_ue, "{\"cagInfos\": {\"001-01\": {\"allowedCagList\": [\"00000001\"]}},"
            "\"conditionalCagInfos\": {\"" PLMN_999_70 "\": {\"allowedCagList\": [\"0000000c\"],"
            " \"validTimePeriod\": {\"startTime\": \"2000-01-01T00:00:00Z\", \"endTime\": \"2001-01-01T00:00:00Z\"}}}}");
    amf_ue->cag.ran_known = true;
    amf_ue->cag.ran_only = false;
    amf_ue->cag.num_of_ran_id = 1;
    amf_ue->cag.ran_id[0] = 0x0000000c;
    expire_cag_validity_timer(amf_ue, gmm_state_registered);
    CHECK(ogs_list_first(&gnb->sctp.write_queue) != NULL);
    CHECK(take_ue_context_release_nas_cause(gnb) == NGAP_CauseNas_normal_release);

    /* a UE that has an emergency PDU session keeps its connection, and one that does not support CAG is not updated */
    set_cag_data(amf_ue, CAG_A_B_C_DATA_JSON);
    ng_ran_node_holds_a_b_c(amf_ue);
    amf_ue->gmm_capability.closed_access_group = false;
    expire_cag_validity_timer(amf_ue, gmm_state_registered);
    CHECK(ogs_list_first(&gnb->sctp.write_queue) == NULL);
    amf_ue->gmm_capability.closed_access_group = true;
    {
        amf_sess_t *sess = amf_sess_add(amf_ue, 1);

        CHECK(sess != NULL);
        if (sess) {
            sess->request_type = OGS_NAS_5GS_REQUEST_TYPE_EXISTING_EMERGENCY_PDU_SESSION;
            expire_cag_validity_timer(amf_ue, gmm_state_registered);
            CHECK(ogs_list_first(&gnb->sctp.write_queue) == NULL);
        }
    }

    /* the UE is not registered yet: the Registration Accept gives what holds then, the timer is only started again */
    ogs_timer_stop(amf_ue->cag_validity.timer);
    expire_cag_validity_timer(amf_ue, gmm_state_authentication);
    CHECK(amf_ue->cag_validity.timer->running);
    ogs_timer_stop(amf_ue->cag_validity.timer);
    expire_cag_validity_timer(amf_ue, gmm_state_security_mode);
    CHECK(amf_ue->cag_validity.timer->running);
    ogs_timer_stop(amf_ue->cag_validity.timer);
    expire_cag_validity_timer(amf_ue, gmm_state_initial_context_setup);
    CHECK(amf_ue->cag_validity.timer->running);
    CHECK(ogs_list_first(&gnb->sctp.write_queue) == NULL);

    amf_ue->sm.state = (ogs_fsm_handler_t)gmm_state_registered;
    forget_the_request_to_the_udm();
    remove_ue(amf_ue);
    drain(gnb);
}

int main(void)
{
    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }

    test_93b28d4a5e21_the_cag_identifiers_of_the_cell_are_those_of_the_npn_access_information();
    test_93b28d4a5e21_the_cag_information_of_the_subscription_has_its_time_validity();
    test_93b28d4a5e21_the_access_is_verified_with_the_allowed_cag_list();
    test_93b28d4a5e21_a_registration_for_emergency_services_is_not_restricted();
    test_93b28d4a5e21_the_registration_is_rejected_for_the_cag_restrictions_with_the_cag_information();
    test_93b28d4a5e21_a_ue_that_does_not_support_cag_is_not_rejected_with_the_cause_76();
    test_93b28d4a5e21_the_registration_accept_gives_the_cag_information_when_the_udm_indicates_a_change();
    test_93b28d4a5e21_the_service_request_is_rejected_and_the_nas_signalling_connection_is_released();
    test_93b28d4a5e21_the_initial_context_setup_request_carries_the_allowed_cag_list_in_the_mobility_restriction_list();
    test_93b28d4a5e21_the_handover_request_carries_the_allowed_cag_list_in_the_mobility_restriction_list();
    test_93b28d4a5e21_a_changed_allowed_cag_list_goes_to_the_ng_ran_node_with_the_downlink_nas_transport();
    test_93b28d4a5e21_the_ue_configuration_update_gives_the_cag_information_and_the_udm_is_told_when_the_ue_acknowledges();
    test_93b28d4a5e21_the_registration_complete_after_the_cag_information_of_the_registration_accept_is_told_to_the_udm();
    test_93b28d4a5e21_a_cag_identifier_that_is_removed_ends_the_access_when_the_ue_has_acknowledged_the_update();
    test_93b28d4a5e21_a_ue_in_cm_idle_or_without_cag_support_is_not_sent_a_ue_configuration_update();
    test_93b28d4a5e21_the_amf_knows_when_the_time_validity_of_a_cag_identifier_changes();
    test_93b28d4a5e21_the_end_of_the_time_validity_of_a_cag_identifier_updates_the_ng_ran_node_and_the_ue();

    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-mbsr-cag: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
