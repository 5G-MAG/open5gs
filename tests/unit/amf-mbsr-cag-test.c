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

    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-mbsr-cag: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
