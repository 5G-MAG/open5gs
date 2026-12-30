/*
 * Unit tests of the life of the AMF's Broadcast MBS session contexts (src/amf/context.c): what a context holds is
 * freed when it is removed (ContextDelete, a ContextCreate that replaces it, the shutdown of the AMF), and nothing of
 * it is found in a context created later, for the same TMGI or another. Runs on its own with `meson test amf-mbs-context`.
 * A talloc report of the core library at the end shows what was not freed.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "namf-build.h"
#include "namf-handler.h"
#include "ngap-build.h"
#include "ngap-handler.h"
#include "nmbsmf-build.h"
#include "nmbsmf-handler.h"
#include "nnrf-handler.h"
#include "sbi-path.h"
#include "ngap-path.h"
#include "metrics.h"
#include "mbs-share.h"

#include <dirent.h>
#include <unistd.h>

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
    "  backup_guami:\n"
    "    failure:\n"
    "      - plmn_id:\n"
    "          mcc: 999\n"
    "          mnc: 70\n"
    "        amf_id:\n"
    "          region: 2\n"
    "          set: 1\n"
    "          pointer: 5\n"
    "      - plmn_id:\n"
    "          mcc: 999\n"
    "          mnc: 70\n"
    "        amf_id:\n"
    "          region: 2\n"
    "          set: 2\n"
    "    removal:\n"
    "      - plmn_id:\n"
    "          mcc: 999\n"
    "          mnc: 70\n"
    "        amf_id:\n"
    "          region: 2\n"
    "          set: 1\n"
    "          pointer: 6\n"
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
    char dir[] = "/tmp/amf-mbs-context-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "amf-mbs-context", "-c", path, NULL };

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

static ogs_tmgi_t make_tmgi(const char *service_id)
{
    ogs_tmgi_t tmgi;

    memset(&tmgi, 0, sizeof(tmgi));
    tmgi.mbs_service_id = (char *)service_id;
    ogs_plmn_id_build(&tmgi.plmn_id, 999, 70, 2);
    return tmgi;
}

static amf_gnb_t *make_gnb(uint32_t gnb_id)
{
    amf_gnb_t *gnb = ogs_calloc(1, sizeof(*gnb));

    ogs_plmn_id_build(&gnb->plmn_id, 999, 70, 2);
    gnb->gnb_id = gnb_id;
    gnb->gnb_id_bit_length = 22;
    /* the gNB ID as the bit string of NG Setup carries it: left aligned in three octets */
    gnb->gnb_id_buf[0] = (gnb_id << 2) >> 16;
    gnb->gnb_id_buf[1] = (gnb_id << 2) >> 8;
    gnb->gnb_id_buf[2] = (gnb_id << 2);
    gnb->id = (ogs_pool_id_t)gnb_id;
    return gnb;
}

/* Gives the context everything the AMF stores in one over its life: the last container, the Associated Session ID, the Area Session IDs and the
 * areas, a gNB record with a re-establishment time, an outstanding operation, containers waiting for a response, the
 * notification URI. */
static void fill(amf_mbs_context_t *ctx, amf_gnb_t *gnb)
{
    amf_mbs_area_item_t *item = ogs_calloc(1, sizeof(*item));
    ogs_pkbuf_t *container = ogs_pkbuf_alloc(NULL, 4);
    amf_mbs_gnb_t *rec;

    ogs_pkbuf_put_data(container, "\x01\x02\x03\x04", 4);
    CHECK(amf_mbs_context_store_n2_container(ctx, container));
    ogs_pkbuf_free(container);

    ctx->location_dependent = true;
    item->area_session_id = 5;
    item->area = ogs_calloc(1, sizeof(*item->area));
    ogs_list_add(&ctx->area_items, item);
    ctx->area_session_id = 5;
    ctx->mbs_service_area = ogs_calloc(1, sizeof(*ctx->mbs_service_area));
    ctx->notify_uri = ogs_strdup("http://127.0.0.30:9999/notify");

    {
        OpenAPI_associated_session_id_t *id = ogs_calloc(1, sizeof(*id));

        id->string = ogs_strdup("x-1");
        CHECK(amf_mbs_context_set_associated_session_id(ctx, id));
        OpenAPI_associated_session_id_free(id);
        CHECK(ctx->associated_session_id != NULL && ctx->associated_session_id_len == 5);
    }

    amf_mbs_context_involve_gnb(ctx, gnb);
    rec = amf_mbs_context_find_involved_gnb(ctx, gnb);
    CHECK(rec != NULL);
    if (rec) {
        rec->reestablish_at = ogs_get_monotonic_time() + ogs_time_from_sec(60);
        rec->release_sent = true;
    }
    ogs_timer_start(ctx->t_reestablish, ogs_time_from_sec(60));
    ogs_timer_start(ctx->t_response, ogs_time_from_sec(60));
    ctx->gnb_request_count = 3;
    ctx->gnb_response_count = 1;
    ctx->release_pending = true;
}

/* The MBS Service ID is hexadecimal of either case (TS 29.571 Tmgi.mbsServiceId, pattern '^[A-Fa-f0-9]{6}$'): the
 * context of "00001A" is the one of "00001a", and not the one of another TMGI. */
static void test_find_by_tmgi_ignores_the_case_of_the_service_id(void)
{
    ogs_tmgi_t upper = make_tmgi("00001A"), lower = make_tmgi("00001a"), other = make_tmgi("00001B");
    amf_mbs_context_t *ctx = amf_mbs_context_create(&upper);

    CHECK(ctx != NULL);
    if (!ctx)
        return;
    CHECK(amf_mbs_context_find_by_tmgi(&lower) == ctx);
    CHECK(amf_mbs_context_find_by_tmgi(&upper) == ctx);
    CHECK(amf_mbs_context_find_by_tmgi(&other) == NULL);
    amf_mbs_context_remove(ctx);
}

/* A context created after another was removed is empty, whatever the earlier one held, for the same TMGI or another; and
 * the pool slot of the earlier one is reused (so a leftover would be found there). */
static void test_removed_context_leaves_nothing(void)
{
    ogs_tmgi_t tmgi = make_tmgi("000001");
    amf_gnb_t *gnb = make_gnb(0x100);
    amf_mbs_context_t *ctx = amf_mbs_context_create(&tmgi), *again;
    uint32_t index;
    char *ref;

    CHECK(ctx != NULL);
    if (!ctx)
        return;
    index = ctx->index;
    ref = ogs_strdup(ctx->mbs_context_ref);
    fill(ctx, gnb);
    CHECK(amf_mbs_context_find_by_tmgi(&tmgi) == ctx);

    /* ContextDelete (and the replacement of a context by a ContextCreate of the same TMGI) is this */
    amf_mbs_context_remove(ctx);
    CHECK(amf_mbs_context_find_by_tmgi(&tmgi) == NULL);
    CHECK(amf_mbs_context_find_by_ref(ref) == NULL);
    CHECK(amf_mbs_context_find_by_index(index) == NULL);
    ogs_free(ref);

    again = amf_mbs_context_create(&tmgi);
    CHECK(again != NULL);
    if (again) {
        CHECK(again->n2_mbs_sm_request == NULL);
        CHECK(again->associated_session_id == NULL && again->associated_session_id_len == 0);
        CHECK(ogs_list_empty(&again->area_items));
        CHECK(!again->location_dependent && again->area_session_id == 0);
        CHECK(again->mbs_service_area == NULL);
        CHECK(again->notify_uri == NULL && again->notify_client == NULL);
        CHECK(ogs_list_empty(&again->involved_gnb_list));
        CHECK(ogs_list_empty(&again->pending_n2_info_list));
        CHECK(again->gnb_request_count == 0 && again->gnb_response_count == 0);
        CHECK(!again->release_pending);
        CHECK(again->stream_id == OGS_INVALID_POOL_ID);
        CHECK(amf_mbs_context_earliest_reestablish(again) == 0);
        CHECK(again->t_reestablish != NULL && again->t_response != NULL);
        amf_mbs_context_remove(again);
    }

    ogs_free(gnb);
}

/* TS 29.518 V18.14.0 cl. 5.6.2.3 step 1: "Notification URI, if the NF Service Consumer wishes to modify the notification URI
 * where to be notified about the status change of the broadcast MBS session context". The URI of a ContextUpdate replaces
 * the one of the context, with the client that sends to it; one that cannot be used changes neither. */
static void test_notify_uri_is_replaced(void)
{
    ogs_tmgi_t tmgi = make_tmgi("000001");
    amf_mbs_context_t *ctx = amf_mbs_context_create(&tmgi);
    ogs_sbi_client_t *first, *second;

    CHECK(ctx != NULL);
    if (!ctx)
        return;

    CHECK(amf_namf_set_mbs_context_notify_client(ctx, "http://127.0.0.30:9999/notify", "ContextCreate"));
    first = ctx->notify_client;
    CHECK(first != NULL);
    CHECK(ctx->notify_uri && !strcmp(ctx->notify_uri, "http://127.0.0.30:9999/notify"));

    /* another address and path: the client and the URI both become the new ones */
    CHECK(amf_namf_set_mbs_context_notify_client(ctx, "http://127.0.0.31:8888/other/notify", "ContextUpdate"));
    second = ctx->notify_client;
    CHECK(second != NULL && second != first);
    CHECK(ctx->notify_uri && !strcmp(ctx->notify_uri, "http://127.0.0.31:8888/other/notify"));

    /* the same address, another path: the client stays, the target is the new URI */
    CHECK(amf_namf_set_mbs_context_notify_client(ctx, "http://127.0.0.31:8888/third", "ContextUpdate"));
    CHECK(ctx->notify_client == second);
    CHECK(ctx->notify_uri && !strcmp(ctx->notify_uri, "http://127.0.0.31:8888/third"));

    /* a URI that cannot be used leaves the earlier one in place, whole */
    CHECK(!amf_namf_set_mbs_context_notify_client(ctx, "notauri", "ContextUpdate"));
    CHECK(ctx->notify_client == second);
    CHECK(ctx->notify_uri && !strcmp(ctx->notify_uri, "http://127.0.0.31:8888/third"));

    amf_mbs_context_remove(ctx);
}

/* TS 29.532 V19.3.0 table 6.2.6.2.5-1: "This IE shall be included by the AMF. When present, it shall
 * indicate the RAN Node ID of the RAN having sent the N2 information." The node is the one of the entry, also after its
 * association ended (the entry holds the identity, not the association). */
static void test_multicast_context_update_carries_ran_node_id(void)
{
    ogs_tmgi_t tmgi = make_tmgi("000001");
    amf_gnb_t *gnb = make_gnb(0x100);
    amf_mbs_multicast_gnb_context_t *ctx;
    ogs_sbi_nf_instance_t *instance;
    ogs_sbi_request_t *request;
    cJSON *json, *ran, *gnb_id, *nid;

    ogs_cpystrn(tmgi.nid, "123456789ab", sizeof(tmgi.nid));     /* a session of an SNPN */

    ogs_local_conf()->time.message.duration = ogs_time_from_sec(10);
    instance = ogs_sbi_nf_instance_add();
    ogs_sbi_nf_instance_set_id(instance, (char *)"11111111-2222-3333-4444-555555555555");
    ogs_sbi_self()->nf_instance = instance;

    ctx = amf_mbs_multicast_gnb_context_create(&tmgi, false, 0, gnb);
    CHECK(ctx != NULL);
    if (ctx) {
        request = amf_nmbsmf_mbs_session_build_context_update(ctx, NULL);
        CHECK(request != NULL && request->http.content != NULL);
        if (request && request->http.content) {
            json = cJSON_Parse(request->http.content);
            CHECK(json != NULL);
            ran = json ? cJSON_GetObjectItemCaseSensitive(json, "ranNodeId") : NULL;
            CHECK(ran != NULL);
            gnb_id = ran ? cJSON_GetObjectItemCaseSensitive(ran, "gNbId") : NULL;
            CHECK(gnb_id != NULL);
            if (gnb_id) {
                CHECK(cJSON_GetObjectItemCaseSensitive(gnb_id, "bitLength")->valueint == 22);
                CHECK(strcmp(cJSON_GetObjectItemCaseSensitive(gnb_id, "gNBValue")->valuestring, "000100") == 0);
            }
            CHECK(ran && strcmp(cJSON_GetObjectItemCaseSensitive(
                            cJSON_GetObjectItemCaseSensitive(ran, "plmnId"), "mcc")->valuestring, "999") == 0);
            nid = json ? cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(json, "mbsSessionId"), "nid") : NULL;
            CHECK(nid && strcmp(nid->valuestring, tmgi.nid) == 0);
            /* requestedAction, TS 29.532 V19.3.0 table 6.2.6.2.5-1: "This IE shall be set by an SMF." */
            CHECK(json && !cJSON_GetObjectItemCaseSensitive(json, "requestedAction"));
            if (json) cJSON_Delete(json);
        }
        if (request) ogs_sbi_request_free(request);

        /* the same node connecting anew finds its entry again */
        CHECK(amf_mbs_multicast_gnb_context_create(&tmgi, false, 0, gnb) == ctx);
        amf_mbs_multicast_gnb_context_remove(ctx);
    }
    ogs_free(gnb);
    ogs_sbi_nf_instance_remove(instance);
    ogs_sbi_self()->nf_instance = NULL;
}

/* The transfer IE of the next DISTRIBUTION SETUP or RELEASE REQUEST of a node, NULL for none */
static const char *request_transfer;

/* A DISTRIBUTION RELEASE REQUEST of the NG-RAN node \p gnb as the AMF receives it: encoded and decoded, then handed to the
 * handler of the NGAP state machine. The node has a socket that is not open, so what the AMF answers is dropped. */
static void receive_distribution_release_request(
        amf_gnb_t *gnb, const ogs_tmgi_t *tmgi, bool has_area, uint16_t area)
{
    ogs_ngap_message_t pdu, decoded;
    NGAP_InitiatingMessage_t *initiating;
    NGAP_DistributionReleaseRequest_t *request;
    NGAP_DistributionReleaseRequestIEs_t *ie;
    NGAP_MBS_SessionID_t *session_id;
    ogs_pkbuf_t *pkbuf;

    memset(&pdu, 0, sizeof(pdu));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = ogs_calloc(1, sizeof(NGAP_InitiatingMessage_t));
    initiating = pdu.choice.initiatingMessage;
    initiating->procedureCode = NGAP_ProcedureCode_id_DistributionRelease;
    initiating->criticality = NGAP_Criticality_reject;
    initiating->value.present = NGAP_InitiatingMessage__value_PR_DistributionReleaseRequest;
    request = ogs_calloc(1, sizeof(*request));
    initiating->value.choice.DistributionReleaseRequest = request;
    request->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_DistributionReleaseRequest);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(request->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_MBS_SessionID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_DistributionReleaseRequestIEs__value_PR_MBS_SessionID;
    session_id = ogs_calloc(1, sizeof(*session_id));
    ie->value.choice.MBS_SessionID = session_id;
    ogs_ngap_5gs_tmgi_to_ASN((ogs_tmgi_t *)tmgi, &session_id->tMGI);

    if (has_area) {
        ie = ogs_calloc(1, sizeof(*ie));
        ASN_SEQUENCE_ADD(request->protocolIEs, ie);
        ie->id = NGAP_ProtocolIE_ID_id_MBS_AreaSessionID;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present = NGAP_DistributionReleaseRequestIEs__value_PR_MBS_AreaSessionID;
        ie->value.choice.MBS_AreaSessionID = ogs_calloc(1, sizeof(NGAP_MBS_AreaSessionID_t));
        *ie->value.choice.MBS_AreaSessionID = area;
    }

    if (request_transfer) {
        ie = ogs_calloc(1, sizeof(*ie));
        ASN_SEQUENCE_ADD(request->protocolIEs, ie);
        ie->id = NGAP_ProtocolIE_ID_id_MBS_DistributionReleaseRequestTransfer;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present =
            NGAP_DistributionReleaseRequestIEs__value_PR_OCTET_STRING_CONTAINING_MBS_DistributionReleaseRequestTransfer_;
        OCTET_STRING_fromBuf(&ie->value.choice.OCTET_STRING_CONTAINING_MBS_DistributionReleaseRequestTransfer_,
                request_transfer, strlen(request_transfer));
    }

    pkbuf = ogs_ngap_encode(&pdu);
    CHECK(pkbuf != NULL);
    if (!pkbuf)
        return;
    memset(&decoded, 0, sizeof(decoded));
    CHECK(ogs_ngap_decode(&decoded, pkbuf) == OGS_OK);
    ogs_pkbuf_free(pkbuf);

    ngap_handle_distribution_release_request(gnb, &decoded);
    ogs_ngap_free(&decoded);
}

static void remove_shared_delivery(void)
{
    amf_mbs_multicast_gnb_context_t *ctx, *next;

    ogs_list_for_each_safe(&amf_self()->amf_mbs_multicast_gnb_context_list, next, ctx)
        amf_mbs_multicast_gnb_context_remove(ctx);
}

/* TS 23.247 V19.3.0 clause 7.2.2.4: "The AMF removes the information of the RAN node from the context of the multicast
 * MBS session (or location dependent part of the multicast MBS session if an Area Session ID was received)." The entry is
 * found by the node and the session (and area), not by the association. */
static void test_multicast_release_removes_the_node(void)
{
    ogs_tmgi_t t1 = make_tmgi("000001"), t2 = make_tmgi("000002");
    amf_gnb_t *a = make_gnb(0x100), *b = make_gnb(0x200), *c = make_gnb(0x300);
    amf_mbs_multicast_gnb_context_t *a1, *b1, *a1_area, *a2, *c1, *c1_area, *c2;

    /* node C stays: A and B are never the last node of a session (or area) */
    c1 = amf_mbs_multicast_gnb_context_create(&t1, false, 0, c);
    c1_area = amf_mbs_multicast_gnb_context_create(&t1, true, 5, c);
    c2 = amf_mbs_multicast_gnb_context_create(&t2, false, 0, c);
    a1 = amf_mbs_multicast_gnb_context_create(&t1, false, 0, a);
    b1 = amf_mbs_multicast_gnb_context_create(&t1, false, 0, b);
    a1_area = amf_mbs_multicast_gnb_context_create(&t1, true, 5, a);
    a2 = amf_mbs_multicast_gnb_context_create(&t2, false, 0, a);
    CHECK(c1 && c1_area && c2);
    CHECK(a1 && b1 && a1_area && a2 && ogs_list_count(&amf_self()->amf_mbs_multicast_gnb_context_list) == 7);
    CHECK(a1 != b1 && a1 != a1_area && a1 != a2);

    /* the node connects anew: another association, the same node; its DISTRIBUTION RELEASE REQUEST is the entry point */
    a->id = 77;
    a->sctp.sock = ogs_calloc(1, sizeof(ogs_sock_t));
    a->sctp.sock->fd = INVALID_SOCKET;
    b->sctp.sock = ogs_calloc(1, sizeof(ogs_sock_t));
    b->sctp.sock->fd = INVALID_SOCKET;

    receive_distribution_release_request(a, &t1, false, 0);
    CHECK(ogs_list_count(&amf_self()->amf_mbs_multicast_gnb_context_list) == 6);
    /* the same node for the same session has no entry any more; the other node, area and session keep theirs */
    CHECK(amf_mbs_multicast_gnb_context_find(&t1, false, 0, a) == NULL);
    CHECK(amf_mbs_multicast_gnb_context_find(&t1, false, 0, b) == b1);
    CHECK(amf_mbs_multicast_gnb_context_find(&t1, true, 5, a) == a1_area);
    CHECK(amf_mbs_multicast_gnb_context_find(&t2, false, 0, a) == a2);

    /* a release for another area of the session releases nothing */
    receive_distribution_release_request(a, &t1, true, 6);
    CHECK(ogs_list_count(&amf_self()->amf_mbs_multicast_gnb_context_list) == 6);
    receive_distribution_release_request(a, &t1, true, 5);
    CHECK(ogs_list_count(&amf_self()->amf_mbs_multicast_gnb_context_list) == 5);
    receive_distribution_release_request(b, &t1, false, 0);
    receive_distribution_release_request(a, &t2, false, 0);
    CHECK(ogs_list_count(&amf_self()->amf_mbs_multicast_gnb_context_list) == 3);

    remove_shared_delivery();
    ogs_free(a->sctp.sock);
    ogs_free(b->sctp.sock);
    ogs_free(a);
    ogs_free(b);
    ogs_free(c);
}

/* What the AMF sent for the shared delivery of a multicast session: the ContextUpdate requests to the MB-SMF (caught by
 * wrapping their sending, ld --wrap) and the answers to the nodes */
static amf_mbs_multicast_gnb_context_t *updated[4];
static int num_updated;
static amf_gnb_t *released_to[8];
static int released_area[8];        /* the MBS Area Session ID of each answer, -1 without one */
static int num_released;
static int num_setup_failures;
static char last_failure[128];      /* what the last DISTRIBUTION SETUP FAILURE says */
static int num_setup_responses;
static char discovered[64];         /* the MB-SMF that is looked for: the MBS Service ID and the area of the session */
static bool with_xacts;             /* the ContextUpdate is given an SBI transaction, that of updated_xact */
static ogs_pool_id_t updated_xact[4];
static char *updated_body[4];       /* with an SBI transaction: the content of the ContextUpdate */

int __wrap_amf_mbs_multicast_gnb_context_sbi_discover_and_send(
        OpenAPI_service_name_e service_name, ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(void *context, void *data), amf_mbs_multicast_gnb_context_t *mc_ctx, void *data);
int __wrap_ngap_send_distribution_release_response(
        amf_gnb_t *gnb, ogs_tmgi_t *tmgi, bool has_area_session_id, uint16_t area_session_id);
int __wrap_ngap_send_distribution_setup_failure(
        amf_gnb_t *gnb, ogs_tmgi_t *tmgi, bool has_area_session_id, uint16_t area_session_id,
        const amf_mbs_distribution_failure_t *failure);
int __wrap_ngap_send_distribution_setup_response(
        amf_gnb_t *gnb, ogs_tmgi_t *tmgi, bool has_area_session_id, uint16_t area_session_id, ogs_pkbuf_t *transfer);

int __wrap_amf_mbs_multicast_gnb_context_sbi_discover_and_send(
        OpenAPI_service_name_e service_name, ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(void *context, void *data), amf_mbs_multicast_gnb_context_t *mc_ctx, void *data)
{
    CHECK(service_name == OpenAPI_service_name_nmbsmf_mbssession);
    CHECK(build == amf_nmbsmf_mbs_session_build_context_update);
    discovered[0] = '\0';
    if (discovery_option) {
        OpenAPI_mbs_session_id_t *id = discovery_option->mbs_session_id_list ?
            discovery_option->mbs_session_id_list->first->data : NULL;

        ogs_snprintf(discovered, sizeof(discovered), "%s/%d", id && id->tmgi ? id->tmgi->mbs_service_id : "",
                discovery_option->area_session_id_presence ? discovery_option->area_session_id : -1);
        ogs_sbi_discovery_option_free(discovery_option);
    }
    if (num_updated < (int)OGS_ARRAY_SIZE(updated)) {
        if (with_xacts) {
            ogs_sbi_xact_t *xact = ogs_sbi_xact_add(
                    mc_ctx->id, &mc_ctx->sbi, service_name, NULL, NULL, NULL, NULL);
            ogs_sbi_request_t *request = build(mc_ctx, data);

            ogs_assert(xact);
            updated_xact[num_updated] = xact->id;
            ogs_assert(request && request->http.content);
            if (updated_body[num_updated])
                ogs_free(updated_body[num_updated]);
            updated_body[num_updated] = ogs_strndup(request->http.content, request->http.content_length);
            ogs_sbi_request_free(request);
        }
        updated[num_updated++] = mc_ctx;
    }
    return OGS_OK;
}

int __wrap_ngap_send_distribution_release_response(
        amf_gnb_t *gnb, ogs_tmgi_t *tmgi, bool has_area_session_id, uint16_t area_session_id)
{
    if (num_released < (int)OGS_ARRAY_SIZE(released_to)) {
        released_area[num_released] = has_area_session_id ? area_session_id : -1;
        released_to[num_released++] = gnb;
    }
    return OGS_OK;
}

int __wrap_ngap_send_distribution_setup_failure(
        amf_gnb_t *gnb, ogs_tmgi_t *tmgi, bool has_area_session_id, uint16_t area_session_id,
        const amf_mbs_distribution_failure_t *failure)
{
    ogs_snprintf(last_failure, sizeof(last_failure), "area %d group %d cause %ld missing %ld transfer %d",
            has_area_session_id ? area_session_id : -1, failure->group, failure->cause, failure->missing_ie,
            failure->transfer ? (int)failure->transfer->len : 0);
    num_setup_failures++;
    return OGS_OK;
}

int __wrap_ngap_send_distribution_setup_response(
        amf_gnb_t *gnb, ogs_tmgi_t *tmgi, bool has_area_session_id, uint16_t area_session_id, ogs_pkbuf_t *transfer)
{
    num_setup_responses++;
    return OGS_OK;
}

/* An NG-RAN node connected to the AMF, with its own association */
static amf_gnb_t *add_gnb(uint32_t gnb_id, uint16_t port)
{
    amf_gnb_t *node = make_gnb(gnb_id), *gnb;
    ogs_sockaddr_t *addr = ogs_calloc(1, sizeof(*addr));

    addr->ogs_sa_family = AF_INET;
    addr->ogs_sin_port = htobe16(port);
    gnb = amf_gnb_add(ogs_sock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP), addr);
    ogs_assert(gnb);
    gnb->plmn_id = node->plmn_id;
    gnb->gnb_id = node->gnb_id;
    gnb->gnb_id_bit_length = node->gnb_id_bit_length;
    memcpy(gnb->gnb_id_buf, node->gnb_id_buf, sizeof(gnb->gnb_id_buf));
    ogs_free(node);
    return gnb;
}

/* TS 23.247 V19.3.0 clause 7.2.2.4: "If it is the last RAN node controlled by the AMF serving the multicast MBS session
 * identified by the MBS Session ID or both the MBS Session ID and Area Session ID (if exists), the leave indication is
 * included." In steps 5 to 7 the MB-SMF responds, then the AMF removes the node and answers it. The release has no
 * failure message, TS 38.413 V19.4.0 clause 8.18.2.3: "Not applicable." */
static void test_release_of_the_last_node_waits_for_the_mb_smf(void)
{
    ogs_tmgi_t t1 = make_tmgi("000001");
    amf_gnb_t *a = add_gnb(0x100, 1001), *b = add_gnb(0x200, 1002);
    amf_mbs_multicast_gnb_context_t *ctx;
    ogs_pool_id_t a1, a1_area;
    ogs_sbi_nf_instance_t *instance;
    ogs_sbi_request_t *request;
    ogs_sbi_message_t answer;
    ogs_sbi_xact_t *xact;
    cJSON *json;

    instance = ogs_sbi_nf_instance_add();
    ogs_sbi_nf_instance_set_id(instance, (char *)"11111111-2222-3333-4444-555555555555");
    instance->nf_type = OpenAPI_nf_type_AMF;
    ogs_sbi_self()->nf_instance = instance;
    num_updated = num_released = num_setup_failures = 0;

    ctx = amf_mbs_multicast_gnb_context_create(&t1, false, 0, a);
    ctx->established = true;
    a1 = ctx->id;
    ctx = amf_mbs_multicast_gnb_context_create(&t1, true, 5, a);
    ctx->established = true;
    a1_area = ctx->id;
    ctx = amf_mbs_multicast_gnb_context_create(&t1, false, 0, b);
    ctx->established = true;

    /* another node of the AMF still serves the session: the node is answered at once, the MB-SMF is not told */
    receive_distribution_release_request(b, &t1, false, 0);
    CHECK(num_updated == 0);
    CHECK(num_released == 1 && released_to[0] == b && released_area[0] == -1);
    CHECK(amf_mbs_multicast_gnb_context_find(&t1, false, 0, b) == NULL);

    /* the last node: the leave indication goes to the MB-SMF and the node waits for its answer */
    receive_distribution_release_request(a, &t1, false, 0);
    ctx = amf_mbs_multicast_gnb_context_find_by_id(a1);
    CHECK(num_updated == 1 && ctx && updated[0] == ctx);
    CHECK(num_released == 1);
    if (ctx) {
        request = amf_nmbsmf_mbs_session_build_context_update(ctx, NULL);
        CHECK(request && request->http.content);
        json = request && request->http.content ? cJSON_Parse(request->http.content) : NULL;
        CHECK(json && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(json, "leaveInd")));
        /* requestedAction, TS 29.532 V19.3.0 table 6.2.6.2.5-1: "This IE shall be set by an SMF." */
        CHECK(json && !cJSON_GetObjectItemCaseSensitive(json, "requestedAction"));
        CHECK(json && cJSON_GetObjectItemCaseSensitive(json, "ranNodeId"));
        if (json) cJSON_Delete(json);
        if (request) ogs_sbi_request_free(request);
    }

    /* a repeated release, or a setup of the node before the answer, starts nothing */
    receive_distribution_release_request(a, &t1, false, 0);
    CHECK(num_updated == 1 && num_released == 1);
    CHECK(amf_mbs_multicast_gnb_context_create(&t1, false, 0, a) == NULL);

    /* the MB-SMF answers "204 No Content": the node is removed and answered */
    memset(&answer, 0, sizeof(answer));
    answer.res_status = OGS_SBI_HTTP_STATUS_NO_CONTENT;
    ctx = amf_mbs_multicast_gnb_context_find_by_id(a1);
    if (ctx)
        amf_nmbsmf_mbs_session_handle_context_update(ctx, &answer);
    CHECK(amf_mbs_multicast_gnb_context_find_by_id(a1) == NULL);
    CHECK(num_released == 2 && released_to[1] == a && released_area[1] == -1);
    CHECK(num_setup_failures == 0);

    /* the location dependent part of the session has its own last node; without an answer of the MB-SMF the node is
     * answered all the same, with no DISTRIBUTION SETUP FAILURE */
    receive_distribution_release_request(a, &t1, true, 5);
    ctx = amf_mbs_multicast_gnb_context_find_by_id(a1_area);
    CHECK(num_updated == 2 && ctx && updated[1] == ctx);
    CHECK(num_released == 2);
    if (ctx) {
        xact = ogs_sbi_xact_add(ctx->id, &ctx->sbi, OpenAPI_service_name_nmbsmf_mbssession, NULL, NULL, NULL, NULL);
        CHECK(xact != NULL);
        if (xact)
            amf_nnrf_handle_failed_amf_discovery(xact);
    }
    CHECK(amf_mbs_multicast_gnb_context_find_by_id(a1_area) == NULL);
    /* the answer gives the MBS Area Session ID of the request back */
    CHECK(num_released == 3 && released_to[2] == a && released_area[2] == 5);
    CHECK(num_setup_failures == 0);

    /* a node that has established nothing is answered at once, with the area of the request */
    receive_distribution_release_request(b, &t1, false, 0);
    CHECK(num_updated == 2);
    CHECK(num_released == 4 && released_to[3] == b && released_area[3] == -1);
    receive_distribution_release_request(b, &t1, true, 7);
    CHECK(num_updated == 2);
    CHECK(num_released == 5 && released_area[4] == 7);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_multicast_gnb_context_list));

    remove_shared_delivery();
    amf_gnb_remove(a);
    amf_gnb_remove(b);
    ogs_sbi_nf_instance_remove(instance);
    ogs_sbi_self()->nf_instance = NULL;
}

/* A DISTRIBUTION SETUP REQUEST of \p gnb, as receive_distribution_release_request(). Those of setup_lacks are left out. */
#define LACKS_SESSION   1
#define LACKS_TRANSFER  2
static int setup_lacks;
static int setup_area = -1;         /* its MBS Area Session ID, -1 without one */

static void receive_distribution_setup_request(amf_gnb_t *gnb, const ogs_tmgi_t *tmgi)
{
    const char *transfer = request_transfer ? request_transfer : "transfer";
    ogs_ngap_message_t pdu, decoded;
    NGAP_InitiatingMessage_t *initiating;
    NGAP_DistributionSetupRequest_t *request;
    NGAP_DistributionSetupRequestIEs_t *ie;
    NGAP_MBS_SessionID_t *session_id;
    ogs_pkbuf_t *pkbuf;

    memset(&pdu, 0, sizeof(pdu));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = ogs_calloc(1, sizeof(NGAP_InitiatingMessage_t));
    initiating = pdu.choice.initiatingMessage;
    initiating->procedureCode = NGAP_ProcedureCode_id_DistributionSetup;
    initiating->criticality = NGAP_Criticality_reject;
    initiating->value.present = NGAP_InitiatingMessage__value_PR_DistributionSetupRequest;
    request = ogs_calloc(1, sizeof(*request));
    initiating->value.choice.DistributionSetupRequest = request;
    request->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_DistributionSetupRequest);

    if (!(setup_lacks & LACKS_SESSION)) {
        ie = ogs_calloc(1, sizeof(*ie));
        ASN_SEQUENCE_ADD(request->protocolIEs, ie);
        ie->id = NGAP_ProtocolIE_ID_id_MBS_SessionID;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present = NGAP_DistributionSetupRequestIEs__value_PR_MBS_SessionID;
        session_id = ogs_calloc(1, sizeof(*session_id));
        ie->value.choice.MBS_SessionID = session_id;
        ogs_ngap_5gs_tmgi_to_ASN((ogs_tmgi_t *)tmgi, &session_id->tMGI);
    }

    if (setup_area >= 0) {
        ie = ogs_calloc(1, sizeof(*ie));
        ASN_SEQUENCE_ADD(request->protocolIEs, ie);
        ie->id = NGAP_ProtocolIE_ID_id_MBS_AreaSessionID;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present = NGAP_DistributionSetupRequestIEs__value_PR_MBS_AreaSessionID;
        ie->value.choice.MBS_AreaSessionID = ogs_calloc(1, sizeof(*ie->value.choice.MBS_AreaSessionID));
        *ie->value.choice.MBS_AreaSessionID = setup_area;
    }

    if (!(setup_lacks & LACKS_TRANSFER)) {
        ie = ogs_calloc(1, sizeof(*ie));
        ASN_SEQUENCE_ADD(request->protocolIEs, ie);
        ie->id = NGAP_ProtocolIE_ID_id_MBS_DistributionSetupRequestTransfer;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present =
            NGAP_DistributionSetupRequestIEs__value_PR_OCTET_STRING_CONTAINING_MBS_DistributionSetupRequestTransfer_;
        OCTET_STRING_fromBuf(&ie->value.choice.OCTET_STRING_CONTAINING_MBS_DistributionSetupRequestTransfer_,
                transfer, strlen(transfer));
    }

    pkbuf = ogs_ngap_encode(&pdu);
    CHECK(pkbuf != NULL);
    if (!pkbuf)
        return;
    memset(&decoded, 0, sizeof(decoded));
    CHECK(ogs_ngap_decode(&decoded, pkbuf) == OGS_OK);
    ogs_pkbuf_free(pkbuf);

    ngap_handle_distribution_setup_request(gnb, &decoded);
    ogs_ngap_free(&decoded);
}

/* The answer of the MB-SMF to the ContextUpdate \p n, as the state machine of the AMF takes it: 200 OK with the MBS
 * Distribution Setup Response Transfer (or the transfer of answer_type), 204 No Content or a failure with answer_cause */
static OpenAPI_ngap_ie_type_e answer_type = OpenAPI_ngap_ie_type_MBS_DIS_SETUP_RSP;
static const char *answer_cause;

static void receive_context_update_answer(int n, int status)
{
    OpenAPI_nmbsmf_context_update_rsp_data_t rsp;
    OpenAPI_nmbsmf_n2_mbs_sm_info_t info;
    OpenAPI_ref_to_binary_data_t ngap_data;
    OpenAPI_problem_details_t problem;
    ogs_sbi_message_t answer;
    ogs_sbi_xact_t *xact = ogs_sbi_xact_find_by_id(updated_xact[n]);
    amf_mbs_multicast_gnb_context_t *ctx;
    ogs_pool_id_t id;

    CHECK(xact != NULL);
    if (!xact)
        return;
    id = xact->sbi_object_id;
    ogs_sbi_xact_remove(xact);
    ctx = amf_mbs_multicast_gnb_context_find_by_id(id);
    CHECK(ctx != NULL);
    if (!ctx)
        return;

    memset(&answer, 0, sizeof(answer));
    answer.res_status = status;
    if (status == OGS_SBI_HTTP_STATUS_OK) {
        memset(&rsp, 0, sizeof(rsp));
        memset(&info, 0, sizeof(info));
        ngap_data.content_id = (char *)"transfer";
        info.ngap_data = &ngap_data;
        info.ngap_ie_type = answer_type;
        rsp.n2_mbs_sm_info = &info;
        answer.NmbsmfContextUpdateRspData = &rsp;
        answer.part[0].content_id = (char *)"transfer";
        answer.part[0].pkbuf = ogs_pkbuf_alloc(NULL, 4);
        ogs_pkbuf_put(answer.part[0].pkbuf, 4);
        answer.num_of_part = 1;
    } else if (answer_cause) {
        memset(&problem, 0, sizeof(problem));
        problem.cause = (char *)answer_cause;
        answer.ProblemDetails = &problem;
    }
    amf_nmbsmf_mbs_session_handle_context_update(ctx, &answer);
    if (answer.num_of_part)
        ogs_pkbuf_free(answer.part[0].pkbuf);
}

/* The answer of the NRF to the discovery of the MB-SMF for the ContextUpdate \p n: it knows none */
static void receive_discovery_of_no_mb_smf(int n)
{
    OpenAPI_search_result_t result;
    ogs_sbi_message_t answer;
    ogs_sbi_xact_t *xact = ogs_sbi_xact_find_by_id(updated_xact[n]);

    CHECK(xact != NULL);
    if (!xact)
        return;
    memset(&result, 0, sizeof(result));
    result.validity_period = 3600;
    result.nf_instances = OpenAPI_list_create();
    memset(&answer, 0, sizeof(answer));
    answer.res_status = OGS_SBI_HTTP_STATUS_OK;
    answer.SearchResult = &result;
    amf_nnrf_handle_nf_discover(xact, &answer);
    OpenAPI_list_free(result.nf_instances);
}

/* TS 23.247 V19.3.0 clause 7.2.2.4: "If it is the last RAN node controlled by the AMF serving the multicast MBS session
 * identified by the MBS Session ID or both the MBS Session ID and Area Session ID (if exists), the leave indication is
 * included." A node whose association is lost serves the session no more. */
static void test_lost_node_leaves_the_shared_delivery(void)
{
    ogs_tmgi_t t1 = make_tmgi("000001"), t2 = make_tmgi("000002");
    amf_gnb_t *a = add_gnb(0x100, 1001), *b = add_gnb(0x200, 1002);
    ogs_sbi_nf_instance_t *instance;
    amf_mbs_multicast_gnb_context_t *ctx;

    instance = ogs_sbi_nf_instance_add();
    ogs_sbi_nf_instance_set_id(instance, (char *)"11111111-2222-3333-4444-555555555555");
    instance->nf_type = OpenAPI_nf_type_AMF;
    ogs_sbi_self()->nf_instance = instance;
    with_xacts = true;
    num_updated = num_released = num_setup_failures = num_setup_responses = 0;

    /* A and B serve session 1, B is lost: A is the last one */
    amf_mbs_multicast_gnb_context_create(&t1, false, 0, a)->established = true;
    amf_mbs_multicast_gnb_context_create(&t1, false, 0, b)->established = true;
    amf_mbs_multicast_gnb_context_node_lost(b);
    CHECK(num_updated == 0 && num_released == 0);
    CHECK(ogs_list_count(&amf_self()->amf_mbs_multicast_gnb_context_list) == 1);
    receive_distribution_release_request(a, &t1, false, 0);
    ctx = amf_mbs_multicast_gnb_context_find(&t1, false, 0, a);
    CHECK(num_updated == 1 && ctx && ctx->leaving);
    receive_context_update_answer(0, OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(num_released == 1 && released_to[0] == a);

    /* the last node of session 1 is lost, and the setup of session 2 in it is under way: the MB-SMF is told of both */
    num_updated = num_released = 0;
    amf_mbs_multicast_gnb_context_create(&t1, false, 0, a)->established = true;
    receive_distribution_setup_request(a, &t2);
    CHECK(num_updated == 1);
    amf_mbs_multicast_gnb_context_node_lost(a);
    ctx = amf_mbs_multicast_gnb_context_find(&t1, false, 0, a);
    CHECK(num_updated == 2 && ctx && updated[1] == ctx && ctx->leaving);
    amf_gnb_remove(a);
    receive_context_update_answer(0, OGS_SBI_HTTP_STATUS_OK);
    CHECK(num_updated == 3 && updated[2] && updated[2]->leaving);
    receive_context_update_answer(1, OGS_SBI_HTTP_STATUS_NO_CONTENT);
    receive_context_update_answer(2, OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(num_released == 0 && num_setup_responses == 0 && num_setup_failures == 0);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_multicast_gnb_context_list));

    /* the MB-SMF did not accept the setup of a node that was lost: it has nothing to be told */
    num_updated = 0;
    receive_distribution_setup_request(b, &t1);
    amf_mbs_multicast_gnb_context_node_lost(b);
    receive_context_update_answer(0, OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK(num_updated == 1);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_multicast_gnb_context_list));

    with_xacts = false;
    amf_gnb_remove(b);
    ogs_sbi_nf_instance_remove(instance);
    ogs_sbi_self()->nf_instance = NULL;
}

/* TS 23.247 V19.3.0 clause 7.1.2: the MB-SMF is looked for by the session, and by the area if the node gives one */
static void test_mb_smf_is_that_of_the_session_and_the_area(void)
{
    ogs_tmgi_t t1 = make_tmgi("000001"), t2 = make_tmgi("000002");
    amf_gnb_t *a = add_gnb(0x100, 1001);

    num_updated = 0;
    amf_mbs_multicast_gnb_context_update(amf_mbs_multicast_gnb_context_create(&t1, true, 5, a));
    CHECK(num_updated == 1 && strcmp(discovered, "000001/5") == 0);
    amf_mbs_multicast_gnb_context_update(amf_mbs_multicast_gnb_context_create(&t2, false, 0, a));
    CHECK(num_updated == 2 && strcmp(discovered, "000002/-1") == 0);

    remove_shared_delivery();
    amf_gnb_remove(a);
}

/* The content of the ContextUpdate of an AMF, TS 29.532 V19.3.0 clause 5.3.2.5.1: "N2 MBS Session Management Container (see
 * MBS Distribution Setup Request Transfer IE and MBS Distribution Release Request Transfer IE specified in clauses
 * 9.3.5.7 and 9.3.5.10 of 3GPP TS 38.413 [20]), if an N2 MBS Session Management Container has been received from the
 * NG-RAN;" TS 23.247 V19.3.0 clause 7.2.2.4: "If the N2 SM information is received or it is the last RAN node controlled by
 * the AMF serving the multicast MBS session, the AMF invokes Nmbsmf_MBSSession_ContextUpdate request" */
static void test_the_transfers_of_the_node_go_to_the_mb_smf(void)
{
    ogs_tmgi_t t1 = make_tmgi("000001");
    amf_gnb_t *a = add_gnb(0x100, 1001), *b = add_gnb(0x200, 1002);
    ogs_sbi_nf_instance_t *instance;
    int i;

    instance = ogs_sbi_nf_instance_add();
    ogs_sbi_nf_instance_set_id(instance, (char *)"11111111-2222-3333-4444-555555555555");
    instance->nf_type = OpenAPI_nf_type_AMF;
    ogs_sbi_self()->nf_instance = instance;
    with_xacts = true;
    num_updated = num_released = num_setup_failures = num_setup_responses = 0;

    /* the setups of A and of B */
    request_transfer = "transfer of the setup";
    receive_distribution_setup_request(a, &t1);
    CHECK(num_updated == 1 && strstr(updated_body[0], "MBS_DIS_SETUP_REQ") &&
            strstr(updated_body[0], "transfer of the setup"));
    receive_context_update_answer(0, OGS_SBI_HTTP_STATUS_OK);
    request_transfer = NULL;
    receive_distribution_setup_request(b, &t1);
    CHECK(num_updated == 2);
    receive_context_update_answer(1, OGS_SBI_HTTP_STATUS_OK);
    CHECK(num_setup_responses == 2);

    /* A leaves, and B stays: the MB-SMF gets the transfer without the leave indication, and A its answer after */
    request_transfer = "transfer of the release";
    receive_distribution_release_request(a, &t1, false, 0);
    CHECK(num_updated == 3 && strstr(updated_body[2], "MBS_DIS_REL_REQ") &&
            strstr(updated_body[2], "transfer of the release") && !strstr(updated_body[2], "leaveInd"));
    CHECK(num_released == 0);
    receive_context_update_answer(2, OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(num_released == 1 && released_to[0] == a);

    /* the transfer of a setup goes once: nothing of it is left for when the node is lost */
    num_updated = 0;
    request_transfer = "transfer of the setup";
    receive_distribution_setup_request(a, &t1);
    receive_context_update_answer(0, OGS_SBI_HTTP_STATUS_OK);
    amf_mbs_multicast_gnb_context_node_lost(a);
    CHECK(num_updated == 1);

    /* the last node, with a transfer */
    request_transfer = "transfer of the release";
    receive_distribution_release_request(b, &t1, false, 0);
    CHECK(num_updated == 2 && strstr(updated_body[1], "transfer of the release") &&
            strstr(updated_body[1], "\"leaveInd\":true"));
    receive_context_update_answer(1, OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_multicast_gnb_context_list));

    request_transfer = NULL;
    with_xacts = false;
    for (i = 0; i < (int)OGS_ARRAY_SIZE(updated_body); i++) {
        if (updated_body[i])
            ogs_free(updated_body[i]);
        updated_body[i] = NULL;
    }
    amf_gnb_remove(a);
    amf_gnb_remove(b);
    ogs_sbi_nf_instance_remove(instance);
    ogs_sbi_self()->nf_instance = NULL;
}

/* Every MBS session can have shared delivery in every gNB */
static void test_shared_delivery_of_every_session_in_several_nodes(void)
{
    amf_gnb_t *a = add_gnb(0x100, 1001), *b = add_gnb(0x200, 1002);
    char service_id[7];
    int i;

    for (i = 1; i <= (int)ogs_global_conf()->max.mbs.mbs_sessions; i++) {
        ogs_tmgi_t tmgi;

        ogs_snprintf(service_id, sizeof(service_id), "%06x", i);
        tmgi = make_tmgi(service_id);
        CHECK(amf_mbs_multicast_gnb_context_create(&tmgi, false, 0, a) != NULL);
        CHECK(amf_mbs_multicast_gnb_context_create(&tmgi, false, 0, b) != NULL);
    }
    remove_shared_delivery();
    amf_gnb_remove(a);
    amf_gnb_remove(b);
}

/* TS 38.413 V19.4.0 clause 8.18.2.2: "the AMF shall send the DISTRIBUTION RELEASE RESPONSE message after successfully
 * removing the corresponding NG-U resource for the MBS session." The one that is being set up is removed once the MB-SMF,
 * or its discovery, has answered: a DISTRIBUTION RELEASE REQUEST that comes before waits for it, and a repeated
 * DISTRIBUTION SETUP REQUEST is answered with the first. */
static void test_release_during_the_setup_waits_for_the_mb_smf(void)
{
    ogs_tmgi_t t1 = make_tmgi("000001");
    amf_gnb_t *a = add_gnb(0x100, 1001);
    ogs_sbi_nf_instance_t *instance;
    amf_mbs_multicast_gnb_context_t *ctx;

    instance = ogs_sbi_nf_instance_add();
    ogs_sbi_nf_instance_set_id(instance, (char *)"11111111-2222-3333-4444-555555555555");
    instance->nf_type = OpenAPI_nf_type_AMF;
    ogs_sbi_self()->nf_instance = instance;
    with_xacts = true;

    /* no MB-SMF is found */
    num_updated = num_released = num_setup_failures = num_setup_responses = 0;
    receive_distribution_setup_request(a, &t1);
    CHECK(num_updated == 1);
    receive_distribution_release_request(a, &t1, false, 0);
    CHECK(num_released == 0);
    receive_discovery_of_no_mb_smf(0);
    CHECK(num_updated == 1 && num_setup_failures == 1);
    CHECK(num_released == 1 && released_to[0] == a);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_multicast_gnb_context_list));

    /* the MB-SMF stores the node: it is told that the AMF leaves, then the node is answered */
    num_updated = num_released = num_setup_failures = num_setup_responses = 0;
    receive_distribution_setup_request(a, &t1);
    receive_distribution_release_request(a, &t1, false, 0);
    receive_distribution_release_request(a, &t1, false, 0);
    CHECK(num_updated == 1 && num_released == 0);
    receive_context_update_answer(0, OGS_SBI_HTTP_STATUS_OK);
    CHECK(num_setup_responses == 1);
    ctx = amf_mbs_multicast_gnb_context_find(&t1, false, 0, a);
    CHECK(num_updated == 2 && ctx && ctx->leaving);
    CHECK(num_released == 0);
    if (num_updated == 2)
        receive_context_update_answer(1, OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(num_released == 1 && num_setup_failures == 0);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_multicast_gnb_context_list));

    /* two setups of the node, one ContextUpdate and one answer */
    num_updated = num_released = num_setup_failures = num_setup_responses = 0;
    receive_distribution_setup_request(a, &t1);
    receive_distribution_setup_request(a, &t1);
    CHECK(num_updated == 1);
    receive_discovery_of_no_mb_smf(0);
    CHECK(num_setup_failures == 1 && num_released == 0);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_multicast_gnb_context_list));

    /* an entry that goes takes its transactions with it: no answer finds one of an entry that is not there */
    num_updated = 0;
    receive_distribution_setup_request(a, &t1);
    CHECK(num_updated == 1 && ogs_sbi_xact_find_by_id(updated_xact[0]) != NULL);
    remove_shared_delivery();
    CHECK(ogs_sbi_xact_find_by_id(updated_xact[0]) == NULL);

    with_xacts = false;
    amf_gnb_remove(a);
    ogs_sbi_nf_instance_remove(instance);
    ogs_sbi_self()->nf_instance = NULL;
}

/* TS 38.413 V19.4.0 clause 9.2.17.3: the IEs of the DISTRIBUTION SETUP FAILURE, and those of the transfer that the AMF makes */
static void test_distribution_setup_failure_ies(void)
{
    ogs_tmgi_t t1 = make_tmgi("000001");
    int pass;

    /* that of the AMF with the area and a missing IE, and that with the transfer of the MB-SMF and without the area */
    for (pass = 0; pass < 2; pass++) {
        amf_mbs_distribution_failure_t failure = {
            .group = NGAP_Cause_PR_protocol, .cause = NGAP_CauseProtocol_abstract_syntax_error_reject };
        NGAP_DistributionSetupFailure_t *message;
        NGAP_DistributionSetupFailureIEs_t *ie;
        NGAP_CriticalityDiagnostics_IE_Item_t *item;
        NGAP_MBS_DistributionSetupUnsuccessfulTransfer_t transfer;
        OCTET_STRING_t *octets = NULL;
        NGAP_CriticalityDiagnostics_t *diagnostics = NULL;
        ogs_ngap_message_t decoded;
        ogs_pkbuf_t *pkbuf, *of_mb_smf = NULL;
        long area = -1, cause = -1;
        int i;

        if (pass == 0) {
            failure.missing_ie = NGAP_ProtocolIE_ID_id_MBS_DistributionSetupRequestTransfer;
        } else {
            of_mb_smf = ogs_pkbuf_alloc(NULL, 4);
            ogs_pkbuf_put_data(of_mb_smf, "\x01\x02\x03\x04", 4);
            failure.transfer = of_mb_smf;
        }
        pkbuf = ngap_build_distribution_setup_failure(&t1, pass == 0, 5, &failure);
        CHECK(pkbuf != NULL);
        if (!pkbuf)
            continue;
        memset(&decoded, 0, sizeof(decoded));
        CHECK(ogs_ngap_decode(&decoded, pkbuf) == OGS_OK);
        ogs_pkbuf_free(pkbuf);
        CHECK(decoded.present == NGAP_NGAP_PDU_PR_unsuccessfulOutcome);
        message = decoded.choice.unsuccessfulOutcome->value.choice.DistributionSetupFailure;
        for (i = 0; i < OGS_ASN_LIST_COUNT(message->protocolIEs); i++) {
            ie = OGS_ASN_LIST_GET(message->protocolIEs, i);
            if (ie->value.present == NGAP_DistributionSetupFailureIEs__value_PR_MBS_AreaSessionID)
                area = *ie->value.choice.MBS_AreaSessionID;
            else if (ie->value.present == NGAP_DistributionSetupFailureIEs__value_PR_Cause)
                cause = ie->value.choice.Cause->choice.protocol;
            else if (ie->value.present == NGAP_DistributionSetupFailureIEs__value_PR_CriticalityDiagnostics)
                diagnostics = ie->value.choice.CriticalityDiagnostics;
            else if (ie->value.present ==
NGAP_DistributionSetupFailureIEs__value_PR_OCTET_STRING_CONTAINING_MBS_DistributionSetupUnsuccessfulTransfer_)
                octets = &ie->value.choice.OCTET_STRING_CONTAINING_MBS_DistributionSetupUnsuccessfulTransfer_;
        }
        CHECK(area == (pass == 0 ? 5 : -1));
        CHECK(cause == NGAP_CauseProtocol_abstract_syntax_error_reject);
        CHECK(octets != NULL);
        if (pass == 0) {
            CHECK(diagnostics && diagnostics->iEsCriticalityDiagnostics);
            if (diagnostics && diagnostics->iEsCriticalityDiagnostics) {
                item = diagnostics->iEsCriticalityDiagnostics->list.array[0];
                CHECK(item->iE_ID == NGAP_ProtocolIE_ID_id_MBS_DistributionSetupRequestTransfer &&
                        item->typeOfError == NGAP_TypeOfError_missing && item->iECriticality == NGAP_Criticality_reject);
            }
            pkbuf = ogs_pkbuf_alloc(NULL, octets->size);
            ogs_pkbuf_put_data(pkbuf, octets->buf, octets->size);
            memset(&transfer, 0, sizeof(transfer));
            CHECK(ogs_asn_decode(&asn_DEF_NGAP_MBS_DistributionSetupUnsuccessfulTransfer,
                        &transfer, sizeof(transfer), pkbuf) == OGS_OK);
            ogs_pkbuf_free(pkbuf);
            CHECK(transfer.mBS_AreaSessionID && *transfer.mBS_AreaSessionID == 5);
            CHECK(transfer.cause && transfer.cause->present == NGAP_Cause_PR_protocol);
            ogs_asn_free(&asn_DEF_NGAP_MBS_DistributionSetupUnsuccessfulTransfer, &transfer);
        } else {
            CHECK(diagnostics == NULL);
            CHECK(octets && octets->size == 4 && memcmp(octets->buf, "\x01\x02\x03\x04", 4) == 0);
            ogs_pkbuf_free(of_mb_smf);
        }
        ogs_ngap_free(&decoded);
    }
}

/* TS 38.413 V19.4.0 clause 8.18.2.2: "For location dependent multicast session, the NG-RAN node shall include the MBS Area
 * Session ID IE in the DISTRIBUTION RELEASE REQUEST message, and the AMF shall provide the same value of the MBS Area
 * Session ID IE in the DISTRIBUTION RELEASE RESPONSE message." */
static void test_distribution_release_response_carries_the_area(void)
{
    ogs_tmgi_t t1 = make_tmgi("000001");
    int pass;

    for (pass = 0; pass < 2; pass++) {
        ogs_ngap_message_t decoded;
        NGAP_DistributionReleaseResponse_t *response;
        NGAP_DistributionReleaseResponseIEs_t *ie;
        ogs_pkbuf_t *pkbuf = ngap_build_distribution_release_response(&t1, pass == 1, 5);
        bool has_session = false, has_area = false;
        long area = -1;
        int i;

        CHECK(pkbuf != NULL);
        if (!pkbuf)
            continue;
        memset(&decoded, 0, sizeof(decoded));
        CHECK(ogs_ngap_decode(&decoded, pkbuf) == OGS_OK);
        ogs_pkbuf_free(pkbuf);
        CHECK(decoded.present == NGAP_NGAP_PDU_PR_successfulOutcome);
        if (decoded.present == NGAP_NGAP_PDU_PR_successfulOutcome) {
            CHECK(decoded.choice.successfulOutcome->procedureCode == NGAP_ProcedureCode_id_DistributionRelease);
            response = decoded.choice.successfulOutcome->value.choice.DistributionReleaseResponse;
            for (i = 0; response && i < OGS_ASN_LIST_COUNT(response->protocolIEs); i++) {
                ie = OGS_ASN_LIST_GET(response->protocolIEs, i);
                if (ie->value.present == NGAP_DistributionReleaseResponseIEs__value_PR_MBS_SessionID)
                    has_session = true;
                if (ie->value.present == NGAP_DistributionReleaseResponseIEs__value_PR_MBS_AreaSessionID) {
                    has_area = true;
                    area = *ie->value.choice.MBS_AreaSessionID;
                }
            }
        }
        CHECK(has_session);
        CHECK(has_area == (pass == 1));
        CHECK(pass == 0 || area == 5);
        ogs_ngap_free(&decoded);
    }
}

/* The nodes an N2 message was handed to */
static amf_gnb_t *sent_to[8];
static int num_sent_to;
static bool fail_sending;

static int record_sender(amf_gnb_t *gnb, ogs_pkbuf_t *pkbuf)
{
    ogs_pkbuf_free(pkbuf);
    if (fail_sending)
        return OGS_ERROR;
    if (num_sent_to < (int)OGS_ARRAY_SIZE(sent_to))
        sent_to[num_sent_to++] = gnb;
    return OGS_OK;
}

static bool was_sent_to(const amf_gnb_t *gnb)
{
    int i;

    for (i = 0; i < num_sent_to; i++)
        if (sent_to[i] == gnb)
            return true;
    return false;
}

/* An N2MessageTransfer request as the AMF receives it, from its JSON */
static OpenAPI_mbs_n2_message_transfer_req_data_t *n2_message_transfer_request_ex(
        const char *features, const char *ran_ids_json, const char *notify_uri, const char *correlation_id)
{
    char text[1200];
    cJSON *json;
    OpenAPI_mbs_n2_message_transfer_req_data_t *request;

    snprintf(text, sizeof(text),
            "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}},"
            "\"n2MbsSmInfo\":{\"ngapIeType\":\"MBS_SES_ACT_REQ\",\"ngapData\":{\"contentId\":\"c\"}}%s%s%s%s}",
            features ? ",\"supportedFeatures\":\"" : "", features ? features : "", features ? "\"" : "",
            "");
    if (ran_ids_json) {
        size_t n = strlen(text);

        snprintf(text + n - 1, sizeof(text) - n + 1, ",\"ranNodeIdList\":%s}", ran_ids_json);
    }
    if (notify_uri) {
        size_t n = strlen(text);

        snprintf(text + n - 1, sizeof(text) - n + 1, ",\"notifyUri\":\"%s\"}", notify_uri);
    }
    if (correlation_id) {
        size_t n = strlen(text);

        snprintf(text + n - 1, sizeof(text) - n + 1, ",\"notifyCorrelationId\":\"%s\"}", correlation_id);
    }
    json = cJSON_Parse(text);
    request = json ? OpenAPI_mbs_n2_message_transfer_req_data_parseFromJSON(json) : NULL;
    if (json) cJSON_Delete(json);
    return request;
}

static OpenAPI_mbs_n2_message_transfer_req_data_t *n2_message_transfer_request(
        const char *features, const char *ran_ids_json)
{
    return n2_message_transfer_request_ex(features, ran_ids_json, NULL, NULL);
}

#define RAN_ID_JSON(value) "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"gNbId\":{\"bitLength\":22,\"gNBValue\":\"" value "\"}}"

/* TS 29.518 V19.8.0 clause 5.7.2.2: "If the AMF supports the RAN-ID-LIST feature, the AMF shall distribute the MBS related N2
 * message to the list of NG-RAN nodes indicated by the MB-SMF, if any, otherwise to the list of NG-RAN nodes having
 * established shared delivery that the AMF stores locally, if any." and the NOTE "An AMF which does not support the the
 * RAN-ID-LIST feature distributes the MBS related N2 message to the list of NG-RAN nodes having established shared delivery
 * that the AMF stores locally." TS 23.527 V18.6.0 clause 8.4.1.2 step 3: "AMF1 distributes the request to the list of NG-RAN
 * nodes received from the MB-SMF, if any, otherwise to the list of the NG-RAN nodes it has stored locally, if any." */
static void test_n2_message_transfer_distribution(void)
{
    ogs_tmgi_t t1 = make_tmgi("000001"), t3 = make_tmgi("000003");
    amf_gnb_t *a = make_gnb(0x100), *b = make_gnb(0x200), *c = make_gnb(0x300), *d = make_gnb(0x400);
    amf_mbs_multicast_gnb_context_t *ctx;
    OpenAPI_mbs_n2_message_transfer_req_data_t *request;
    amf_mbs_comm_result_t result;
    ogs_pkbuf_t *pdu = ogs_pkbuf_alloc(NULL, 8);
    uint64_t features;

    ogs_pkbuf_put_data(pdu, "\x01\x02\x03\x04", 4);
    amf_namf_mbs_comm_set_ngap_sender(record_sender);
    ogs_list_add(&amf_self()->gnb_list, a);
    ogs_list_add(&amf_self()->gnb_list, b);
    ogs_list_add(&amf_self()->gnb_list, c);

    /* the registry: A and B established shared delivery of session 1, C that of area 5 of it, a setup of D is under way */
    ctx = amf_mbs_multicast_gnb_context_create(&t1, false, 0, a);
    ctx->established = true;
    ctx = amf_mbs_multicast_gnb_context_create(&t1, false, 0, b);
    ctx->established = true;
    ctx = amf_mbs_multicast_gnb_context_create(&t1, true, 5, c);
    ctx->established = true;
    ctx = amf_mbs_multicast_gnb_context_create(&t1, false, 0, d);
    CHECK(!ctx->established);

    /* no list: the nodes stored for the session; not the node of another area, not a setup under way */
    num_sent_to = 0;
    request = n2_message_transfer_request("1", NULL);
    CHECK(request != NULL);
    features = amf_namf_mbs_comm_distribute_request(request, &t1, pdu, &result);
    CHECK(features == 1);
    CHECK(result.known && result.sent == 2 && result.not_connected == 0 && result.send_failed == 0);
    CHECK(was_sent_to(a) && was_sent_to(b) && !was_sent_to(c) && !was_sent_to(d));
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);

    /* a list of the MB-SMF, with the feature: the nodes of the list, not those of the registry */
    num_sent_to = 0;
    request = n2_message_transfer_request("1", "[" RAN_ID_JSON("000300") "," RAN_ID_JSON("000100") "]");
    CHECK(request && request->ran_node_id_list && request->ran_node_id_list->count == 2);
    features = amf_namf_mbs_comm_distribute_request(request, &t1, pdu, &result);
    CHECK(features == 1 && result.known && result.sent == 2 && result.not_connected == 0);
    CHECK(was_sent_to(a) && was_sent_to(c) && !was_sent_to(b));
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);

    /* a node of the list that has no association is not sent anything, and is counted */
    num_sent_to = 0;
    request = n2_message_transfer_request("1", "[" RAN_ID_JSON("000100") "," RAN_ID_JSON("000500") "]");
    amf_namf_mbs_comm_distribute_request(request, &t1, pdu, &result);
    CHECK(result.known && result.sent == 1 && result.not_connected == 1 && was_sent_to(a));
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);

    /* a list without the feature indicated by the consumer is not applied: the registry is used */
    num_sent_to = 0;
    request = n2_message_transfer_request(NULL, "[" RAN_ID_JSON("000300") "]");
    CHECK(request && request->ran_node_id_list);
    features = amf_namf_mbs_comm_distribute_request(request, &t1, pdu, &result);
    CHECK(features == 0 && result.sent == 2 && was_sent_to(a) && was_sent_to(b) && !was_sent_to(c));
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);

    /* the area of the request selects the nodes of that area */
    num_sent_to = 0;
    request = n2_message_transfer_request("1", NULL);
    request->is_area_session_id = true;
    request->area_session_id = 5;
    amf_namf_mbs_comm_distribute_request(request, &t1, pdu, &result);
    CHECK(result.known && result.sent == 1 && was_sent_to(c));
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);

    /* an AMF that restarted stores nothing: the list is all there is, and it is enough */
    remove_shared_delivery();
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_multicast_gnb_context_list));
    num_sent_to = 0;
    request = n2_message_transfer_request("1", "[" RAN_ID_JSON("000200") "," RAN_ID_JSON("000300") "]");
    amf_namf_mbs_comm_distribute_request(request, &t1, pdu, &result);
    CHECK(result.known && result.sent == 2 && was_sent_to(b) && was_sent_to(c));
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);

    /* nothing named, nothing stored: the session is not known to the AMF */
    request = n2_message_transfer_request("1", NULL);
    amf_namf_mbs_comm_distribute_request(request, &t3, pdu, &result);
    CHECK(!result.known && result.sent == 0);
    amf_namf_mbs_comm_distribute_request(request, &t1, pdu, &result);
    CHECK(!result.known && result.sent == 0);
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);

    /* a node whose association is gone: its entry is counted, nothing is sent to it */
    ctx = amf_mbs_multicast_gnb_context_create(&t1, false, 0, a);
    ctx->established = true;
    ogs_list_remove(&amf_self()->gnb_list, a);
    num_sent_to = 0;
    request = n2_message_transfer_request("1", NULL);
    amf_namf_mbs_comm_distribute_request(request, &t1, pdu, &result);
    CHECK(result.known && result.sent == 0 && result.not_connected == 1);
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);
    ogs_list_add(&amf_self()->gnb_list, a);

    /* a hand over that fails is counted */
    fail_sending = true;
    request = n2_message_transfer_request("1", NULL);
    amf_namf_mbs_comm_distribute_request(request, &t1, pdu, &result);
    CHECK(result.known && result.sent == 0 && result.send_failed == 1);
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);
    fail_sending = false;

    /* the result of the response: PARTIAL_N2_INFO_TRANSFER when the transfer failed for a node, else N2_INFO_TRANSFER_INITIATED */
    memset(&result, 0, sizeof(result));
    CHECK(amf_namf_mbs_comm_result_code(&result) == OpenAPI_n2_information_transfer_result_N2_INFO_TRANSFER_INITIATED);
    result.sent = 2;
    CHECK(amf_namf_mbs_comm_result_code(&result) == OpenAPI_n2_information_transfer_result_N2_INFO_TRANSFER_INITIATED);
    result.not_connected = 1;
    CHECK(amf_namf_mbs_comm_result_code(&result) == OpenAPI_n2_information_transfer_result_PARTIAL_N2_INFO_TRANSFER);
    result.not_connected = 0;
    result.send_failed = 1;
    CHECK(amf_namf_mbs_comm_result_code(&result) == OpenAPI_n2_information_transfer_result_PARTIAL_N2_INFO_TRANSFER);

    /* the features: only RAN-ID-LIST (number 1, the first bit) exists, and both sides must support it */
    CHECK(amf_namf_mbs_comm_negotiate_features(NULL) == 0);
    CHECK(amf_namf_mbs_comm_negotiate_features("0") == 0);
    CHECK(amf_namf_mbs_comm_negotiate_features("2") == 0);
    CHECK(amf_namf_mbs_comm_negotiate_features("3") == 1);

    remove_shared_delivery();
    ogs_list_remove(&amf_self()->gnb_list, a);
    ogs_list_remove(&amf_self()->gnb_list, b);
    ogs_list_remove(&amf_self()->gnb_list, c);
    amf_namf_mbs_comm_set_ngap_sender(NULL);
    ogs_pkbuf_free(pdu);
    ogs_free(a); ogs_free(b); ogs_free(c); ogs_free(d);
}

/* The answers of an NG-RAN node to an N2 message of a multicast session, as the AMF receives them (encoded and decoded) */
typedef enum { ANSWER_ACTIVATION_FAILURE, ANSWER_UPDATE_FAILURE, ANSWER_ACTIVATION_RESPONSE } answer_kind_e;

static void receive_answer(amf_gnb_t *gnb, const ogs_tmgi_t *tmgi, answer_kind_e kind, long radio_network_cause)
{
    ogs_ngap_message_t pdu, decoded;
    ogs_pkbuf_t *pkbuf;
    NGAP_MBS_SessionID_t *session_id;
    NGAP_Cause_t *cause;

    memset(&pdu, 0, sizeof(pdu));
    if (kind == ANSWER_ACTIVATION_RESPONSE) {
        NGAP_SuccessfulOutcome_t *outcome;
        NGAP_MulticastSessionActivationResponse_t *response;
        NGAP_MulticastSessionActivationResponseIEs_t *ie;

        pdu.present = NGAP_NGAP_PDU_PR_successfulOutcome;
        pdu.choice.successfulOutcome = ogs_calloc(1, sizeof(NGAP_SuccessfulOutcome_t));
        outcome = pdu.choice.successfulOutcome;
        outcome->procedureCode = NGAP_ProcedureCode_id_MulticastSessionActivation;
        outcome->criticality = NGAP_Criticality_reject;
        outcome->value.present = NGAP_SuccessfulOutcome__value_PR_MulticastSessionActivationResponse;
        response = ogs_calloc(1, sizeof(*response));
        outcome->value.choice.MulticastSessionActivationResponse = response;
        response->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_MulticastSessionActivationResponse);
        ie = ogs_calloc(1, sizeof(*ie));
        ASN_SEQUENCE_ADD(response->protocolIEs, ie);
        ie->id = NGAP_ProtocolIE_ID_id_MBS_SessionID;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present = NGAP_MulticastSessionActivationResponseIEs__value_PR_MBS_SessionID;
        session_id = ogs_calloc(1, sizeof(*session_id));
        ie->value.choice.MBS_SessionID = session_id;
        ogs_ngap_5gs_tmgi_to_ASN((ogs_tmgi_t *)tmgi, &session_id->tMGI);
    } else if (kind == ANSWER_ACTIVATION_FAILURE) {
        NGAP_UnsuccessfulOutcome_t *outcome;
        NGAP_MulticastSessionActivationFailure_t *failure;
        NGAP_MulticastSessionActivationFailureIEs_t *ie;

        pdu.present = NGAP_NGAP_PDU_PR_unsuccessfulOutcome;
        pdu.choice.unsuccessfulOutcome = ogs_calloc(1, sizeof(NGAP_UnsuccessfulOutcome_t));
        outcome = pdu.choice.unsuccessfulOutcome;
        outcome->procedureCode = NGAP_ProcedureCode_id_MulticastSessionActivation;
        outcome->criticality = NGAP_Criticality_reject;
        outcome->value.present = NGAP_UnsuccessfulOutcome__value_PR_MulticastSessionActivationFailure;
        failure = ogs_calloc(1, sizeof(*failure));
        outcome->value.choice.MulticastSessionActivationFailure = failure;
        failure->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_MulticastSessionActivationFailure);
        ie = ogs_calloc(1, sizeof(*ie));
        ASN_SEQUENCE_ADD(failure->protocolIEs, ie);
        ie->id = NGAP_ProtocolIE_ID_id_MBS_SessionID;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present = NGAP_MulticastSessionActivationFailureIEs__value_PR_MBS_SessionID;
        session_id = ogs_calloc(1, sizeof(*session_id));
        ie->value.choice.MBS_SessionID = session_id;
        ogs_ngap_5gs_tmgi_to_ASN((ogs_tmgi_t *)tmgi, &session_id->tMGI);
        ie = ogs_calloc(1, sizeof(*ie));
        ASN_SEQUENCE_ADD(failure->protocolIEs, ie);
        ie->id = NGAP_ProtocolIE_ID_id_Cause;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present = NGAP_MulticastSessionActivationFailureIEs__value_PR_Cause;
        cause = ogs_calloc(1, sizeof(*cause));
        ie->value.choice.Cause = cause;
        cause->present = NGAP_Cause_PR_radioNetwork;
        cause->choice.radioNetwork = radio_network_cause;
    } else {
        NGAP_UnsuccessfulOutcome_t *outcome;
        NGAP_MulticastSessionUpdateFailure_t *failure;
        NGAP_MulticastSessionUpdateFailureIEs_t *ie;

        pdu.present = NGAP_NGAP_PDU_PR_unsuccessfulOutcome;
        pdu.choice.unsuccessfulOutcome = ogs_calloc(1, sizeof(NGAP_UnsuccessfulOutcome_t));
        outcome = pdu.choice.unsuccessfulOutcome;
        outcome->procedureCode = NGAP_ProcedureCode_id_MulticastSessionUpdate;
        outcome->criticality = NGAP_Criticality_reject;
        outcome->value.present = NGAP_UnsuccessfulOutcome__value_PR_MulticastSessionUpdateFailure;
        failure = ogs_calloc(1, sizeof(*failure));
        outcome->value.choice.MulticastSessionUpdateFailure = failure;
        failure->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_MulticastSessionUpdateFailure);
        ie = ogs_calloc(1, sizeof(*ie));
        ASN_SEQUENCE_ADD(failure->protocolIEs, ie);
        ie->id = NGAP_ProtocolIE_ID_id_MBS_SessionID;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present = NGAP_MulticastSessionUpdateFailureIEs__value_PR_MBS_SessionID;
        session_id = ogs_calloc(1, sizeof(*session_id));
        ie->value.choice.MBS_SessionID = session_id;
        ogs_ngap_5gs_tmgi_to_ASN((ogs_tmgi_t *)tmgi, &session_id->tMGI);
        ie = ogs_calloc(1, sizeof(*ie));
        ASN_SEQUENCE_ADD(failure->protocolIEs, ie);
        ie->id = NGAP_ProtocolIE_ID_id_Cause;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present = NGAP_MulticastSessionUpdateFailureIEs__value_PR_Cause;
        cause = ogs_calloc(1, sizeof(*cause));
        ie->value.choice.Cause = cause;
        cause->present = NGAP_Cause_PR_radioNetwork;
        cause->choice.radioNetwork = radio_network_cause;
    }

    pkbuf = ogs_ngap_encode(&pdu);
    CHECK(pkbuf != NULL);
    if (!pkbuf)
        return;
    memset(&decoded, 0, sizeof(decoded));
    CHECK(ogs_ngap_decode(&decoded, pkbuf) == OGS_OK);
    ogs_pkbuf_free(pkbuf);

    if (kind == ANSWER_ACTIVATION_RESPONSE)
        ngap_handle_multicast_session_activation_response(gnb, &decoded);
    else if (kind == ANSWER_ACTIVATION_FAILURE)
        ngap_handle_multicast_session_activation_failure(gnb, &decoded);
    else
        ngap_handle_multicast_session_update_failure(gnb, &decoded);
    ogs_ngap_free(&decoded);
}

/* The notifications the AMF sent */
static ogs_sbi_request_t *notification[4];
static char *notification_uri[4];
static int num_notification;

static int record_notify_sender(const char *notify_uri, ogs_sbi_request_t *request)
{
    if (num_notification < (int)OGS_ARRAY_SIZE(notification)) {
        notification_uri[num_notification] = ogs_strdup(notify_uri);
        notification[num_notification++] = request;
    } else {
        ogs_sbi_request_free(request);
    }
    return OGS_OK;
}

static void forget_notifications(void)
{
    int i;

    for (i = 0; i < num_notification; i++) {
        ogs_free(notification_uri[i]);
        ogs_sbi_request_free(notification[i]);
    }
    num_notification = 0;
}

/* TS 23.527 V18.6.0 clause 8.4.1.2: "the AMF shall notify a failure received from an NG RAN node towards the MB-SMF by sending
 * an Namf_MBSCommunication_Notify request to the notification URI that was received in the request." TS 29.518 V19.8.0
 * clause 5.7.2.3: the POST carries the MBS Session ID, the Area Session ID if the request had it, "one or more failures
 * including, for each failure, the related NG-RAN Node ID and failure cause" and "a notification correlation ID if it is
 * received in the N2MessageTransfer request"; table 6.6.6.2.6-1: ranFailureCause "shall contain the NGAP failure cause
 * received from the NG-RAN". The failures are those of the MULTICAST SESSION ACTIVATION FAILURE and the MULTICAST SESSION
 * UPDATE FAILURE (TS 38.413 V19.4.0 clauses 8.18.3.3 and 8.18.5.3; the deactivation has no failure, clause 8.18.4.3). */
static void test_notify_of_a_failure_of_the_ran_node(void)
{
    ogs_tmgi_t t1 = make_tmgi("000001");
    amf_gnb_t *a = make_gnb(0x100), *b = make_gnb(0x200);
    OpenAPI_mbs_n2_message_transfer_req_data_t *request;
    amf_mbs_comm_result_t result;
    ogs_pkbuf_t *pdu = ogs_pkbuf_alloc(NULL, 8);
    cJSON *json;
    const char *uri = "http://127.0.0.30:9999/namf-mbs-comm/v1/mbs-comm-notify";
    const char *list_a = "[" RAN_ID_JSON("000100") "]";

    ogs_pkbuf_put_data(pdu, "\x01\x02\x03\x04", 4);
    amf_namf_mbs_comm_set_ngap_sender(record_sender);
    amf_namf_mbs_comm_set_notify_sender(record_notify_sender);
    ogs_list_add(&amf_self()->gnb_list, a);
    ogs_list_add(&amf_self()->gnb_list, b);
    a->sctp.sock = ogs_calloc(1, sizeof(ogs_sock_t));
    a->sctp.sock->fd = INVALID_SOCKET;
    b->sctp.sock = ogs_calloc(1, sizeof(ogs_sock_t));
    b->sctp.sock->fd = INVALID_SOCKET;
    num_sent_to = 0;

    /* a request with the list, the notification URI and a correlation ID, handed to node A */
    request = n2_message_transfer_request_ex("1", list_a, uri, "corr-1");
    CHECK(request && request->notify_uri && request->notify_correlation_id);
    amf_namf_mbs_comm_distribute_request(request, &t1, pdu, &result);
    CHECK(result.sent == 1 && was_sent_to(a));
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);
    CHECK(amf_mbs_comm_pending_find(&t1, a) != NULL && amf_mbs_comm_pending_find(&t1, b) == NULL);

    /* the failure of node A is notified to the URI of the request */
    receive_answer(a, &t1, ANSWER_ACTIVATION_FAILURE, NGAP_CauseRadioNetwork_unknown_MBS_Session_ID);
    CHECK(num_notification == 1);
    if (num_notification == 1) {
        cJSON *ran, *list, *failure, *cause;

        CHECK(strcmp(notification_uri[0], uri) == 0);
        CHECK(notification[0]->h.method && strcmp(notification[0]->h.method, OGS_SBI_HTTP_METHOD_POST) == 0);
        json = notification[0]->http.content ? cJSON_Parse(notification[0]->http.content) : NULL;
        CHECK(json != NULL);
        if (json) {
            cJSON *tmgi = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(json, "mbsSessionId"), "tmgi");

            CHECK(tmgi && strcmp(cJSON_GetObjectItemCaseSensitive(tmgi, "mbsServiceId")->valuestring, "000001") == 0);
            CHECK(cJSON_GetObjectItemCaseSensitive(json, "areaSessionId") == NULL);
            CHECK(strcmp(cJSON_GetObjectItemCaseSensitive(json, "notifyCorrelationId")->valuestring, "corr-1") == 0);
            list = cJSON_GetObjectItemCaseSensitive(json, "failureList");
            CHECK(cJSON_GetArraySize(list) == 1);
            failure = cJSON_GetArrayItem(list, 0);
            ran = failure ? cJSON_GetObjectItemCaseSensitive(failure, "ranId") : NULL;
            CHECK(ran && strcmp(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(ran, "gNbId"),
                            "gNBValue")->valuestring, "000100") == 0);
            cause = failure ? cJSON_GetObjectItemCaseSensitive(failure, "ranFailureCause") : NULL;
            /* TS 29.571 V18.12.0 table 5.4.4.12-1: group 0 is radioNetwork, value the NGAP cause value */
            CHECK(cause && cJSON_GetObjectItemCaseSensitive(cause, "group")->valueint == 0);
            CHECK(cause && cJSON_GetObjectItemCaseSensitive(cause, "value")->valueint ==
                    NGAP_CauseRadioNetwork_unknown_MBS_Session_ID);
            CHECK(failure && cJSON_GetObjectItemCaseSensitive(failure, "ranFailureIndication") == NULL);
            cJSON_Delete(json);
        }
    }
    forget_notifications();
    /* the record is gone: a second failure is not notified again */
    CHECK(amf_mbs_comm_pending_find(&t1, a) == NULL);
    receive_answer(a, &t1, ANSWER_ACTIVATION_FAILURE, NGAP_CauseRadioNetwork_unspecified);
    CHECK(num_notification == 0);

    /* a node that was handed nothing for a request with a URI is not notified about */
    receive_answer(b, &t1, ANSWER_ACTIVATION_FAILURE, NGAP_CauseRadioNetwork_unspecified);
    CHECK(num_notification == 0);

    /* an answer with success takes the record out: a later failure is not notified */
    request = n2_message_transfer_request_ex("1", list_a, uri, NULL);
    amf_namf_mbs_comm_distribute_request(request, &t1, pdu, &result);
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);
    CHECK(amf_mbs_comm_pending_find(&t1, a) != NULL);
    receive_answer(a, &t1, ANSWER_ACTIVATION_RESPONSE, 0);
    CHECK(amf_mbs_comm_pending_find(&t1, a) == NULL);
    receive_answer(a, &t1, ANSWER_UPDATE_FAILURE, NGAP_CauseRadioNetwork_unspecified);
    CHECK(num_notification == 0);

    /* the update failure of a location dependent session names the Area Session ID of the request, and no correlation ID
     * when the request had none */
    request = n2_message_transfer_request_ex("1", list_a, uri, NULL);
    request->is_area_session_id = true;
    request->area_session_id = 5;
    amf_namf_mbs_comm_distribute_request(request, &t1, pdu, &result);
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);
    receive_answer(a, &t1, ANSWER_UPDATE_FAILURE, NGAP_CauseRadioNetwork_unspecified);
    CHECK(num_notification == 1);
    if (num_notification == 1) {
        json = notification[0]->http.content ? cJSON_Parse(notification[0]->http.content) : NULL;
        CHECK(json && cJSON_GetObjectItemCaseSensitive(json, "areaSessionId") &&
                cJSON_GetObjectItemCaseSensitive(json, "areaSessionId")->valueint == 5);
        CHECK(json && cJSON_GetObjectItemCaseSensitive(json, "notifyCorrelationId") == NULL);
        if (json) cJSON_Delete(json);
    }
    forget_notifications();

    /* a request without the feature indicated, or without a URI, leaves no record */
    request = n2_message_transfer_request_ex(NULL, list_a, uri, NULL);
    amf_namf_mbs_comm_distribute_request(request, &t1, pdu, &result);
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);
    request = n2_message_transfer_request_ex("1", list_a, NULL, NULL);
    amf_namf_mbs_comm_distribute_request(request, &t1, pdu, &result);
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);
    CHECK(amf_mbs_comm_pending_find(&t1, a) == NULL);

    ogs_list_remove(&amf_self()->gnb_list, a);
    ogs_list_remove(&amf_self()->gnb_list, b);
    amf_namf_mbs_comm_set_ngap_sender(NULL);
    amf_namf_mbs_comm_set_notify_sender(NULL);
    ogs_pkbuf_free(pdu);
    ogs_free(a->sctp.sock);
    ogs_free(b->sctp.sock);
    ogs_free(a);
    ogs_free(b);
}

/* The responses of the N2MessageTransfer, recorded instead of sent on a stream */
static int num_responses;
static ogs_pool_id_t response_stream[8];
static int response_status[8];
static OpenAPI_n2_information_transfer_result_e response_result[8];
static cJSON *response_failures;        /* the failureList of the last 200 OK, as sent */

static void record_responder(ogs_pool_id_t stream_id, int status, OpenAPI_n2_information_transfer_result_e result,
        uint64_t features, OpenAPI_list_t *failure_list)
{
    cJSON_Delete(response_failures);
    response_failures = NULL;
    if (status == OGS_SBI_HTTP_STATUS_OK) {
        ogs_sbi_response_t *response = amf_namf_build_mbs_n2_message_transfer_response(result, features, failure_list);
        cJSON *json = response && response->http.content ? cJSON_Parse(response->http.content) : NULL;

        CHECK(json != NULL);
        response_failures = cJSON_DetachItemFromObjectCaseSensitive(json, "failureList");
        cJSON_Delete(json);
        ogs_sbi_response_free(response);
    } else {
        CHECK(failure_list == NULL);
    }
    if (num_responses < (int)OGS_ARRAY_SIZE(response_stream)) {
        response_stream[num_responses] = stream_id;
        response_status[num_responses] = status;
        response_result[num_responses] = result;
    }
    num_responses++;
}

/* The time to answer the only transfer under way ends */
static void transfer_times_out(void)
{
    amf_mbs_comm_transfer_t *transfer = ogs_list_first(&amf_self()->amf_mbs_comm_transfer_list);

    CHECK(transfer && ogs_list_count(&amf_self()->amf_mbs_comm_transfer_list) == 1);
    if (transfer)
        amf_namf_mbs_comm_transfer_timeout(transfer->id);
}

static int failing_sender(amf_gnb_t *gnb, ogs_pkbuf_t *pkbuf)
{
    ogs_pkbuf_free(pkbuf);
    return gnb->gnb_id == 0x200 ? OGS_ERROR : OGS_OK;
}

/* Whether the RanFailure \p failure is of the node with \p gnb_value, with \p indication and no cause */
static bool is_failure_of(const cJSON *failure, const char *gnb_value, const char *indication)
{
    const cJSON *ran = cJSON_GetObjectItemCaseSensitive(failure, "ranId");
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(ran, "gNbId"), "gNBValue");
    const cJSON *found = cJSON_GetObjectItemCaseSensitive(failure, "ranFailureIndication");

    return value && strcmp(value->valuestring, gnb_value) == 0 && found && strcmp(found->valuestring, indication) == 0 &&
        !cJSON_GetObjectItemCaseSensitive(failure, "ranFailureCause");
}

/* TS 23.527 V19.5.0 clause 8.4.1.2: "Likewise, if an AMF receives an Namf_MBSCommunication_N2MessageTransfer Request including a
 * NG RAN Node ID and the AMF cannot send any N2 message towards this NG RAN node (e.g. the NG-RAN node has failed without
 * restart), the AMF shall notify the failure to send N2 MBS session requests to the NG RAN node by sending an
 * Namf_MBSCommunication_Notify request to the notification URI that was received in the request." The indication, in
 * TS 29.518 V19.8.0 table 6.6.6.2.6-1: "This IE shall be present if the AMF cannot deliver the MBS related N2 message to the
 * NG-RAN node." */
static void test_report_of_the_nodes_not_reached(void)
{
    ogs_tmgi_t t1 = make_tmgi("000001");
    amf_gnb_t *a = make_gnb(0x100), *b = make_gnb(0x200), *c = make_gnb(0x300);
    amf_mbs_multicast_gnb_context_t *ctx;
    OpenAPI_mbs_n2_message_transfer_req_data_t *request;
    ogs_pkbuf_t *pdu = ogs_pkbuf_alloc(NULL, 8);
    const char *uri = "http://127.0.0.30:9999/namf-mbs-comm/v1/mbs-comm-notify";
    const char *list = "[" RAN_ID_JSON("000200") "," RAN_ID_JSON("000100") "," RAN_ID_JSON("000300") "]";
    cJSON *json, *list_sent = NULL;

    ogs_pkbuf_put_data(pdu, "\x01\x02\x03\x04", 4);
    amf_namf_mbs_comm_set_ngap_sender(failing_sender);
    amf_namf_mbs_comm_set_notify_sender(record_notify_sender);
    amf_namf_mbs_comm_set_transfer_responder(record_responder);
    ogs_list_add(&amf_self()->gnb_list, a);
    ogs_list_add(&amf_self()->gnb_list, b);
    num_responses = 0;

    /* the sending to B fails and C has no association: both are notified in one request, with the names of the request,
     * before any answer of the NG-RAN; the response does not repeat them */
    request = n2_message_transfer_request_ex("1", list, uri, "corr-1");
    CHECK(request != NULL);
    request->is_area_session_id = true;
    request->area_session_id = 5;
    amf_namf_mbs_comm_transfer(31, request, &t1, pdu);
    CHECK(num_responses == 0);
    CHECK(num_notification == 1);
    json = num_notification == 1 ? cJSON_Parse(notification[0]->http.content) : NULL;
    CHECK(json && strcmp(notification_uri[0], uri) == 0);
    if (json) {
        list_sent = cJSON_GetObjectItemCaseSensitive(json, "failureList");
        CHECK(cJSON_GetArraySize(list_sent) == 2);
        CHECK(is_failure_of(cJSON_GetArrayItem(list_sent, 0), "000200", "NG_RAN_NOT_REACHABLE"));
        CHECK(is_failure_of(cJSON_GetArrayItem(list_sent, 1), "000300", "NG_RAN_NOT_REACHABLE"));
        CHECK(cJSON_GetObjectItemCaseSensitive(json, "areaSessionId")->valueint == 5);
        CHECK(strcmp(cJSON_GetObjectItemCaseSensitive(json, "notifyCorrelationId")->valuestring, "corr-1") == 0);
        cJSON_Delete(json);
    }
    forget_notifications();
    amf_namf_mbs_comm_ran_answered(a, &t1, OpenAPI_mbs_ngap_ie_type_MBS_SES_ACT_REQ, NULL);
    CHECK(num_responses == 1 && response_status[0] == OGS_SBI_HTTP_STATUS_OK && !response_failures &&
            response_result[0] == OpenAPI_n2_information_transfer_result_PARTIAL_N2_INFO_TRANSFER);
    CHECK(num_notification == 0);
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);

    /* without a notification URI, the 200 OK names them */
    num_responses = 0;
    request = n2_message_transfer_request("1", list);
    amf_namf_mbs_comm_transfer(32, request, &t1, pdu);
    amf_namf_mbs_comm_ran_answered(a, &t1, OpenAPI_mbs_ngap_ie_type_MBS_SES_ACT_REQ, NULL);
    CHECK(num_notification == 0 && num_responses == 1 && response_status[0] == OGS_SBI_HTTP_STATUS_OK);
    CHECK(cJSON_GetArraySize(response_failures) == 2);
    CHECK(is_failure_of(cJSON_GetArrayItem(response_failures, 0), "000200", "NG_RAN_NOT_REACHABLE"));
    CHECK(is_failure_of(cJSON_GetArrayItem(response_failures, 1), "000300", "NG_RAN_NOT_REACHABLE"));
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);

    /* no node is reached: the failure response has no failureList, the notification tells the node */
    num_responses = 0;
    request = n2_message_transfer_request_ex("1", "[" RAN_ID_JSON("000300") "]", uri, NULL);
    amf_namf_mbs_comm_transfer(33, request, &t1, pdu);
    CHECK(num_responses == 1 && response_status[0] == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
    CHECK(num_notification == 1 && strstr(notification[0]->http.content, "000300") != NULL);
    forget_notifications();
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);

    /* a node of the registry of the AMF that is not connected is told too */
    ctx = amf_mbs_multicast_gnb_context_create(&t1, false, 0, c);
    ctx->established = true;
    request = n2_message_transfer_request_ex("1", NULL, uri, NULL);
    amf_namf_mbs_comm_transfer(34, request, &t1, pdu);
    CHECK(num_notification == 1 && strstr(notification[0]->http.content, "000300") != NULL);
    forget_notifications();
    amf_mbs_multicast_gnb_context_remove(ctx);
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);

    /* the association of A ends before it answers: notified once, even with the response sent */
    num_responses = 0;
    request = n2_message_transfer_request_ex("1", "[" RAN_ID_JSON("000100") "]", uri, NULL);
    amf_namf_mbs_comm_transfer(35, request, &t1, pdu);
    transfer_times_out();
    CHECK(num_responses == 1 && num_notification == 0);
    amf_namf_mbs_comm_gnb_lost(a);
    CHECK(num_notification == 1);
    json = num_notification == 1 ? cJSON_Parse(notification[0]->http.content) : NULL;
    list_sent = json ? cJSON_GetObjectItemCaseSensitive(json, "failureList") : NULL;
    CHECK(cJSON_GetArraySize(list_sent) == 1 &&
            is_failure_of(cJSON_GetArrayItem(list_sent, 0), "000100", "NG_RAN_FAILURE_WITHOUT_RESTART"));
    cJSON_Delete(json);
    amf_namf_mbs_comm_gnb_lost(a);
    CHECK(num_notification == 1);
    forget_notifications();
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_comm_transfer_list));

    cJSON_Delete(response_failures);
    response_failures = NULL;
    ogs_list_remove(&amf_self()->gnb_list, a);
    ogs_list_remove(&amf_self()->gnb_list, b);
    amf_namf_mbs_comm_set_ngap_sender(NULL);
    amf_namf_mbs_comm_set_notify_sender(NULL);
    amf_namf_mbs_comm_set_transfer_responder(NULL);
    ogs_pkbuf_free(pdu);
    ogs_free(a);
    ogs_free(b);
    ogs_free(c);
}

/* TS 29.518 V19.8.0 clause 5.7.2.2: "The AMF should respond success when it receives the first successful response from
 * the NG-RAN(s)." and TS 23.247 V19.3.0 clause 7.2.5.2: "14. AMF to MB-SMF: Namf_MBSCommunication_N2MessageTransfer
 * Response ()." after the NG-RAN responses of step 13. */
static void test_n2_message_transfer_response_waits_for_the_ran(void)
{
    ogs_tmgi_t t1 = make_tmgi("000001"), t9 = make_tmgi("000009");
    amf_gnb_t *a = make_gnb(0x100), *b = make_gnb(0x200);
    OpenAPI_mbs_n2_message_transfer_req_data_t *request;
    ogs_pkbuf_t *pdu = ogs_pkbuf_alloc(NULL, 8);
    const char *list_ab = "[" RAN_ID_JSON("000100") "," RAN_ID_JSON("000200") "]";

    ogs_pkbuf_put_data(pdu, "\x01\x02\x03\x04", 4);
    amf_namf_mbs_comm_set_ngap_sender(record_sender);
    amf_namf_mbs_comm_set_transfer_responder(record_responder);
    ogs_list_add(&amf_self()->gnb_list, a);
    ogs_list_add(&amf_self()->gnb_list, b);
    a->sctp.sock = ogs_calloc(1, sizeof(ogs_sock_t));
    a->sctp.sock->fd = INVALID_SOCKET;
    b->sctp.sock = ogs_calloc(1, sizeof(ogs_sock_t));
    b->sctp.sock->fd = INVALID_SOCKET;
    request = n2_message_transfer_request("1", list_ab);
    CHECK(request != NULL);
    num_sent_to = 0;

    /* handed to A and B: no response until one of them succeeds; a failure of A, or an answer of B to another
     * procedure of the session, is not that */
    num_responses = 0;
    amf_namf_mbs_comm_transfer(11, request, &t1, pdu);
    CHECK(was_sent_to(a) && was_sent_to(b));
    CHECK(num_responses == 0);
    receive_answer(a, &t1, ANSWER_ACTIVATION_FAILURE, NGAP_CauseRadioNetwork_unspecified);
    receive_answer(b, &t1, ANSWER_UPDATE_FAILURE, NGAP_CauseRadioNetwork_unspecified);
    CHECK(num_responses == 0);
    receive_answer(b, &t1, ANSWER_ACTIVATION_RESPONSE, 0);
    CHECK(num_responses == 1 && response_stream[0] == 11 && response_status[0] == OGS_SBI_HTTP_STATUS_OK &&
            response_result[0] == OpenAPI_n2_information_transfer_result_N2_INFO_TRANSFER_INITIATED);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_comm_transfer_list));

    /* the first success answers; the answer of the other node does not answer again */
    num_responses = 0;
    amf_namf_mbs_comm_transfer(12, request, &t1, pdu);
    receive_answer(a, &t1, ANSWER_ACTIVATION_RESPONSE, 0);
    CHECK(num_responses == 1 && response_stream[0] == 12 && response_status[0] == OGS_SBI_HTTP_STATUS_OK);
    CHECK(!ogs_list_empty(&amf_self()->amf_mbs_comm_transfer_list));
    receive_answer(b, &t1, ANSWER_ACTIVATION_FAILURE, NGAP_CauseRadioNetwork_unspecified);
    CHECK(num_responses == 1);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_comm_transfer_list));

    /* two updates in flight: each answer of a node goes to the oldest one waiting for it */
    num_responses = 0;
    request->n2_mbs_sm_info->ngap_ie_type = OpenAPI_mbs_ngap_ie_type_MBS_SES_UPD_REQ;
    amf_namf_mbs_comm_transfer(13, request, &t1, pdu);
    amf_namf_mbs_comm_transfer(14, request, &t1, pdu);
    amf_namf_mbs_comm_ran_answered(a, &t1, OpenAPI_mbs_ngap_ie_type_MBS_SES_UPD_REQ, NULL);
    CHECK(num_responses == 1 && response_stream[0] == 13);
    amf_namf_mbs_comm_ran_answered(a, &t1, OpenAPI_mbs_ngap_ie_type_MBS_SES_UPD_REQ, NULL);
    CHECK(num_responses == 2 && response_stream[1] == 14);
    amf_namf_mbs_comm_ran_answered(b, &t1, OpenAPI_mbs_ngap_ie_type_MBS_SES_UPD_REQ, NULL);
    amf_namf_mbs_comm_ran_answered(b, &t1, OpenAPI_mbs_ngap_ie_type_MBS_SES_UPD_REQ, NULL);
    CHECK(num_responses == 2 && ogs_list_empty(&amf_self()->amf_mbs_comm_transfer_list));
    request->n2_mbs_sm_info->ngap_ie_type = OpenAPI_mbs_ngap_ie_type_MBS_SES_ACT_REQ;

    /* two activations in flight, the first of which A did not answer: its answer says that the session is active, which
     * answers both; a failure is of the first */
    num_responses = 0;
    amf_namf_mbs_comm_transfer(21, request, &t1, pdu);
    amf_namf_mbs_comm_transfer(22, request, &t1, pdu);
    receive_answer(a, &t1, ANSWER_ACTIVATION_RESPONSE, 0);
    CHECK(num_responses == 2 && response_stream[0] == 21 && response_stream[1] == 22 &&
            response_status[0] == OGS_SBI_HTTP_STATUS_OK && response_status[1] == OGS_SBI_HTTP_STATUS_OK);
    receive_answer(b, &t1, ANSWER_ACTIVATION_FAILURE, NGAP_CauseRadioNetwork_unspecified);
    CHECK(ogs_list_count(&amf_self()->amf_mbs_comm_transfer_list) == 1);
    receive_answer(b, &t1, ANSWER_ACTIVATION_RESPONSE, 0);
    CHECK(num_responses == 2 && ogs_list_empty(&amf_self()->amf_mbs_comm_transfer_list));

    /* the activations of two parts of a location dependent session are not the same one */
    num_responses = 0;
    request->is_area_session_id = true;
    request->area_session_id = 1;
    amf_namf_mbs_comm_transfer(23, request, &t1, pdu);
    request->area_session_id = 2;
    amf_namf_mbs_comm_transfer(24, request, &t1, pdu);
    receive_answer(a, &t1, ANSWER_ACTIVATION_RESPONSE, 0);
    CHECK(num_responses == 1 && response_stream[0] == 23);
    receive_answer(a, &t1, ANSWER_ACTIVATION_RESPONSE, 0);
    CHECK(num_responses == 2 && response_stream[1] == 24);
    receive_answer(b, &t1, ANSWER_ACTIVATION_RESPONSE, 0);
    receive_answer(b, &t1, ANSWER_ACTIVATION_RESPONSE, 0);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_comm_transfer_list));
    request->is_area_session_id = false;

    /* the nodes that do not answer in time count as failed */
    num_responses = 0;
    amf_namf_mbs_comm_transfer(25, request, &t1, pdu);
    transfer_times_out();
    CHECK(num_responses == 1 && response_stream[0] == 25 &&
            response_status[0] == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
    amf_namf_mbs_comm_transfer(26, request, &t1, pdu);
    receive_answer(b, &t1, ANSWER_ACTIVATION_RESPONSE, 0);
    transfer_times_out();
    CHECK(num_responses == 2 && response_stream[1] == 26 && response_status[1] == OGS_SBI_HTTP_STATUS_OK);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_comm_transfer_list));

    /* every node failed: one failure response */
    num_responses = 0;
    amf_namf_mbs_comm_transfer(15, request, &t1, pdu);
    receive_answer(a, &t1, ANSWER_ACTIVATION_FAILURE, NGAP_CauseRadioNetwork_unspecified);
    receive_answer(b, &t1, ANSWER_ACTIVATION_FAILURE, NGAP_CauseRadioNetwork_unspecified);
    CHECK(num_responses == 1 && response_stream[0] == 15 &&
            response_status[0] == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_comm_transfer_list));

    /* a node whose association is lost will not answer: it counts as failed */
    num_responses = 0;
    amf_namf_mbs_comm_transfer(16, request, &t1, pdu);
    amf_namf_mbs_comm_gnb_lost(a);
    CHECK(num_responses == 0);
    receive_answer(b, &t1, ANSWER_ACTIVATION_RESPONSE, 0);
    CHECK(num_responses == 1 && response_status[0] == OGS_SBI_HTTP_STATUS_OK);
    num_responses = 0;
    amf_namf_mbs_comm_transfer(17, request, &t1, pdu);
    amf_namf_mbs_comm_gnb_lost(a);
    amf_namf_mbs_comm_gnb_lost(b);
    CHECK(num_responses == 1 && response_status[0] == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);

    /* B of the list has no association: the success of A is answered, and the result says the transfer failed for a
     * node (TS 29.518 V19.8.0 table 6.1.6.3.8-1) */
    ogs_list_remove(&amf_self()->gnb_list, b);
    num_responses = 0;
    amf_namf_mbs_comm_transfer(18, request, &t1, pdu);
    CHECK(was_sent_to(a));
    receive_answer(a, &t1, ANSWER_ACTIVATION_RESPONSE, 0);
    CHECK(num_responses == 1 && response_stream[0] == 18 && response_status[0] == OGS_SBI_HTTP_STATUS_OK &&
            response_result[0] == OpenAPI_n2_information_transfer_result_PARTIAL_N2_INFO_TRANSFER);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_comm_transfer_list));
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);

    /* nothing handed to any node (B of the list has no association): the transfer was not initiated, a failure at once */
    ogs_list_remove(&amf_self()->gnb_list, a);
    num_responses = 0;
    request = n2_message_transfer_request("1", "[" RAN_ID_JSON("000200") "]");
    amf_namf_mbs_comm_transfer(19, request, &t1, pdu);
    CHECK(num_responses == 1 && response_stream[0] == 19 &&
            response_status[0] == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_comm_transfer_list));
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);

    /* no node named and none stored for the session: 404 (TS 29.518 V19.8.0 table 6.6.7.3-1, MBS_SESSION_NOT_FOUND) */
    num_responses = 0;
    request = n2_message_transfer_request("1", NULL);
    amf_namf_mbs_comm_transfer(20, request, &t9, pdu);
    CHECK(num_responses == 1 && response_stream[0] == 20 && response_status[0] == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_comm_transfer_list));
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);

    amf_namf_mbs_comm_set_ngap_sender(NULL);
    amf_namf_mbs_comm_set_transfer_responder(NULL);
    ogs_pkbuf_free(pdu);
    ogs_free(a->sctp.sock);
    ogs_free(b->sctp.sock);
    ogs_free(a);
    ogs_free(b);
}

/* A request on /mbs-contexts, answered on a recorded stream */
static struct {
    ogs_sbi_stream_common_t common;
} bc_stream;
static ogs_sbi_server_t bc_server;
static ogs_sbi_server_actions_t bc_server_actions;
static int bc_status;
static char bc_allow[32];

static bool bc_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    const char *allow = ogs_sbi_header_get(response->http.headers, "Allow");

    bc_status = response->status;
    ogs_cpystrn(bc_allow, allow ? allow : "", sizeof(bc_allow));
    ogs_sbi_response_free(response);
    return true;
}

static int broadcast_request(const char *method, const char *ref, const char *operation)
{
    ogs_sbi_message_t message;

    memset(&message, 0, sizeof(message));
    message.h.service.name = (char *)OGS_SBI_SERVICE_NAME_NAMF_MBS_BC;
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.method = (char *)method;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_MBS_CONTEXTS;
    message.h.resource.component[1] = (char *)ref;
    message.h.resource.component[2] = ref ? (char *)operation : NULL;

    memset(&bc_server_actions, 0, sizeof(bc_server_actions));
    bc_server_actions.send_response = bc_send_response;
    memset(&bc_server, 0, sizeof(bc_server));
    bc_server.actions = &bc_server_actions;
    memset(&bc_stream, 0, sizeof(bc_stream));
    bc_stream.common.server = &bc_server;
    bc_status = 0;
    bc_allow[0] = 0;

    amf_namf_handle_mbs_broadcast_request((ogs_sbi_stream_t *)&bc_stream, &message);
    return bc_status;
}

/* TS 29.500 V19.7.1 clause 5.2.7.2:
 * - “A request using an HTTP method which is not supported by any resource of a given 5GC SBI API shall be rejected with the HTTP status code "501 Not Implemented".”
 * - “If the NF supports the HTTP method for several resources in the API, but not for the target resource of a given HTTP request, the NF shall reject the request with the HTTP status code "405 Method Not Allowed" and shall include in the response an Allow header field containing the supported method(s) for that resource.”
 */

static void test_method_not_taken_by_an_mbs_broadcast_resource(void)
{
    CHECK(broadcast_request(OGS_SBI_HTTP_METHOD_GET, NULL, NULL) == OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED);
    CHECK(broadcast_request(OGS_SBI_HTTP_METHOD_PATCH, "ref-1", NULL) == OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED);

    CHECK(broadcast_request(OGS_SBI_HTTP_METHOD_DELETE, NULL, NULL) == OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED);
    CHECK(strcmp(bc_allow, "POST") == 0);
    CHECK(broadcast_request(OGS_SBI_HTTP_METHOD_POST, "ref-1", NULL) == OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED);
    CHECK(strcmp(bc_allow, "DELETE") == 0);
    CHECK(broadcast_request(OGS_SBI_HTTP_METHOD_DELETE, "ref-1", "update") == OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED);
    CHECK(strcmp(bc_allow, "POST") == 0);

    /* a path that names no resource, and a method a resource takes */
    CHECK(broadcast_request(OGS_SBI_HTTP_METHOD_POST, "ref-1", "other") == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK(broadcast_request(OGS_SBI_HTTP_METHOD_DELETE, "no-such-ref", NULL) == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK(bc_allow[0] == 0);
}

/* === Broadcast operations: the MB-SMF asks on recorded streams, the NG-RAN nodes answer in NGAP === */

#define BC_FIRST_STREAM 100
static ogs_sbi_stream_common_t bc_streams[8];       /* the stream of request n has the id BC_FIRST_STREAM + n */
static struct {
    int status;                                     /* 0 while the request is not answered */
    char operation_status[32];
    char ref[100];                                  /* the mbsContextRef of the Location header */
    char nid[OGS_NID_STRLEN+1];
} bc_reply[8];

static struct {
    amf_gnb_t *gnb;
    long procedure;
    char areas[32];     /* the Area Session IDs of the MBS Service Area, in order */
    char nid[OGS_NID_STRLEN+1];     /* the NID of the MBS Session ID */
    uint8_t container;  /* the first byte of the N2 MBS SM container */
} bc_sent[16];
static int num_bc_sent;

static struct {
    OpenAPI_operation_status_e operation_status;
    int containers;
    bool released_ind;
} bc_notified[8];
static int num_bc_notified;

int __real_ngap_send_to_gnb(amf_gnb_t *gnb, ogs_pkbuf_t *pkbuf, uint16_t stream_no);
int __wrap_ngap_send_to_gnb(amf_gnb_t *gnb, ogs_pkbuf_t *pkbuf, uint16_t stream_no);
bool __wrap_amf_sbi_send_mbs_broadcast_context_status_notify(
        amf_mbs_context_t *mbs_context, ogs_list_t *n2_info_list, OpenAPI_operation_status_e operation_status,
        bool released_ind, const amf_gnb_t *required_release_gnb);
void *__real_ogs_sbi_stream_find_by_id(ogs_pool_id_t id);
void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id);

static bool bc_recording;
static const char *bc_nid = "";         /* the NID of the session, in the requests and in the answers of the nodes */
static const char *bc_container = "\x01\x02\x03\x04";     /* the N2 MBS SM container of the requests */
static const amf_gnb_t *bc_unreachable;     /* what is sent to it fails */

/* The events of NG-RAN nodes that the MB-SMF was told, for how many Setup Requests had been sent before each */
static struct {
    const amf_gnb_t *gnb;
    OpenAPI_ngran_failure_indication_e indication;
    int num_bc_sent;
} bc_events[4];
static int num_bc_events;

bool __wrap_amf_sbi_send_mbs_broadcast_ngran_event(
        amf_mbs_context_t *mbs_context, const amf_gnb_t *gnb, OpenAPI_ngran_failure_indication_e indication);
bool __wrap_amf_sbi_send_mbs_broadcast_ngran_event(
        amf_mbs_context_t *mbs_context, const amf_gnb_t *gnb, OpenAPI_ngran_failure_indication_e indication)
{
    if (num_bc_events < (int)OGS_ARRAY_SIZE(bc_events)) {
        bc_events[num_bc_events].gnb = gnb;
        bc_events[num_bc_events].indication = indication;
        bc_events[num_bc_events++].num_bc_sent = num_bc_sent;
    }
    return true;
}

/* The context that the MB-SMF of the last Broadcast Transport Request Transfer has */
static amf_mbs_context_t *bc_transport_context;

bool __wrap_amf_sbi_send_mbs_broadcast_transport_request(
        amf_mbs_context_t *mbs_context, amf_gnb_t *gnb, const uint8_t *transfer, size_t transfer_len);
bool __wrap_amf_sbi_send_mbs_broadcast_transport_request(
        amf_mbs_context_t *mbs_context, amf_gnb_t *gnb, const uint8_t *transfer, size_t transfer_len)
{
    bc_transport_context = mbs_context;
    return true;
}

static void read_areas(const NGAP_MBS_ServiceArea_t *area, char *areas, size_t size)
{
    int i, len = 0;

    if (area->present != NGAP_MBS_ServiceArea_PR_locationdependent)
        return;
    for (i = 0; i < area->choice.locationdependent->list.count; i++)
        len += snprintf(areas + len, size - len, "%s%ld", i ? "," : "",
                (long)area->choice.locationdependent->list.array[i]->mBS_AreaSessionID);
}

#define READ_AREAS(MESSAGE) do { \
        NGAP_ ## MESSAGE ## _t *request = message.choice.initiatingMessage->value.choice.MESSAGE; \
        for (i = 0; i < OGS_ASN_LIST_COUNT(request->protocolIEs); i++) { \
            NGAP_ ## MESSAGE ## IEs_t *ie = OGS_ASN_LIST_GET(request->protocolIEs, i); \
            if (ie->id == NGAP_ProtocolIE_ID_id_MBS_ServiceArea) \
                read_areas(ie->value.choice.MBS_ServiceArea, \
                        bc_sent[num_bc_sent].areas, sizeof(bc_sent[num_bc_sent].areas)); \
            if (ie->id == NGAP_ProtocolIE_ID_id_MBSSessionSetupRequestTransfer || \
                    ie->id == NGAP_ProtocolIE_ID_id_MBSSessionModificationRequestTransfer) \
                bc_sent[num_bc_sent].container = \
                    ie->value.choice.OCTET_STRING_CONTAINING_MBSSessionSetupOrModRequestTransfer_.buf[0]; \
            if (ie->id == NGAP_ProtocolIE_ID_id_MBS_SessionID && ie->value.choice.MBS_SessionID->nID) { \
                ogs_ngap_ASN_to_mbs_session_id(ie->value.choice.MBS_SessionID, &tmgi); \
                ogs_cpystrn(bc_sent[num_bc_sent].nid, tmgi.nid, sizeof(bc_sent[num_bc_sent].nid)); \
                ogs_free(tmgi.mbs_service_id); \
            } \
        } \
    } while (0)

int __wrap_ngap_send_to_gnb(amf_gnb_t *gnb, ogs_pkbuf_t *pkbuf, uint16_t stream_no)
{
    ogs_tmgi_t tmgi;
    int i;
    ogs_ngap_message_t message;

    if (!bc_recording)
        return __real_ngap_send_to_gnb(gnb, pkbuf, stream_no);
    if (gnb == bc_unreachable) {
        ogs_pkbuf_free(pkbuf);
        return OGS_ERROR;
    }

    memset(&message, 0, sizeof(message));
    CHECK(ogs_ngap_decode(&message, pkbuf) == OGS_OK && message.present == NGAP_NGAP_PDU_PR_initiatingMessage);
    if (num_bc_sent < (int)OGS_ARRAY_SIZE(bc_sent)) {
        bc_sent[num_bc_sent].gnb = gnb;
        bc_sent[num_bc_sent].procedure = message.choice.initiatingMessage->procedureCode;
        bc_sent[num_bc_sent].areas[0] = bc_sent[num_bc_sent].nid[0] = 0;
        bc_sent[num_bc_sent].container = 0;
        if (bc_sent[num_bc_sent].procedure == NGAP_ProcedureCode_id_BroadcastSessionSetup)
            READ_AREAS(BroadcastSessionSetupRequest);
        else if (bc_sent[num_bc_sent].procedure == NGAP_ProcedureCode_id_BroadcastSessionModification)
            READ_AREAS(BroadcastSessionModificationRequest);
        num_bc_sent++;
    }
    ogs_ngap_free(&message);
    ogs_pkbuf_free(pkbuf);
    return OGS_OK;
}

bool __wrap_amf_sbi_send_mbs_broadcast_context_status_notify(
        amf_mbs_context_t *mbs_context, ogs_list_t *n2_info_list, OpenAPI_operation_status_e operation_status,
        bool released_ind, const amf_gnb_t *required_release_gnb)
{
    if (num_bc_notified < (int)OGS_ARRAY_SIZE(bc_notified)) {
        bc_notified[num_bc_notified].operation_status = operation_status;
        bc_notified[num_bc_notified].containers = ogs_list_count(n2_info_list);
        bc_notified[num_bc_notified++].released_ind = released_ind;
    }
    return true;
}

void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id)
{
    int n = (int)id - BC_FIRST_STREAM;

    /* a stream that has been answered is gone */
    if (n >= 0 && n < (int)OGS_ARRAY_SIZE(bc_streams))
        return bc_streams[n].id && !bc_reply[n].status ? &bc_streams[n] : NULL;
    return __real_ogs_sbi_stream_find_by_id(id);
}

static bool bc_reply_to_stream(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    int n = (int)ogs_sbi_id_from_stream(stream) - BC_FIRST_STREAM;
    const char *location = ogs_sbi_header_get(response->http.headers, "Location");
    const char *status = response->http.content ? strstr(response->http.content, "MBS_SESSION_") : NULL;
    const char *nid = NULL;

    CHECK(bc_reply[n].status == 0);
    bc_reply[n].status = response->status;
    if (location)
        ogs_cpystrn(bc_reply[n].ref, strrchr(location, '/') + 1, sizeof(bc_reply[n].ref));
    if (response->http.content && (nid = strstr(response->http.content, "\"nid\":")))
        ogs_cpystrn(bc_reply[n].nid, strchr(nid, ':') + 1 + strcspn(strchr(nid, ':') + 1, "\"") + 1, sizeof(bc_reply[n].nid));
    if (status)
        ogs_cpystrn(bc_reply[n].operation_status, status,
                ogs_min(strcspn(status, "\"") + 1, sizeof(bc_reply[n].operation_status)));
    ogs_sbi_response_free(response);
    return true;
}

static void bc_start(void)
{
    memset(bc_streams, 0, sizeof(bc_streams));
    memset(bc_reply, 0, sizeof(bc_reply));
    num_bc_sent = num_bc_notified = 0;
    bc_recording = true;
}

static bool bc_was_sent(const amf_gnb_t *gnb, long procedure)
{
    int i;

    for (i = 0; i < num_bc_sent; i++)
        if (bc_sent[i].gnb == gnb && bc_sent[i].procedure == procedure)
            return true;
    return false;
}

/* The stream of request \p n, on a server that records its response */
static ogs_sbi_stream_t *bc_stream_of(int n)
{
    static ogs_sockaddr_t addr;

    addr.ogs_sa_family = AF_INET;
    addr.ogs_sin_port = htobe16(7777);
    addr.sin.sin_addr.s_addr = htobe32(0x7f000005);
    memset(&bc_server_actions, 0, sizeof(bc_server_actions));
    bc_server_actions.send_response = bc_reply_to_stream;
    memset(&bc_server, 0, sizeof(bc_server));
    bc_server.actions = &bc_server_actions;
    bc_server.scheme = OpenAPI_uri_scheme_http;
    bc_server.node.addr = &addr;
    bc_streams[n].id = BC_FIRST_STREAM + n;
    bc_streams[n].server = &bc_server;
    return (ogs_sbi_stream_t *)&bc_streams[n];
}

/* Request n of the MB-SMF on /mbs-contexts for the session "000001": \p body holds the attributes that the request has
 * besides the N2 MBS SM information, as JSON members */
static int bc_request(int n, const char *method, const char *ref, const char *operation, const char *body)
{
    ogs_sbi_message_t message;
    char text[2000], id[200];
    cJSON *json = NULL;

    memset(&message, 0, sizeof(message));
    message.h.service.name = (char *)OGS_SBI_SERVICE_NAME_NAMF_MBS_BC;
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.method = (char *)method;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_MBS_CONTEXTS;
    message.h.resource.component[1] = (char *)ref;
    message.h.resource.component[2] = (char *)operation;

    if (body) {
        snprintf(id, sizeof(id), "\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000001\","
                "\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}%s%s%s},",
                bc_nid[0] ? ",\"nid\":\"" : "", bc_nid, bc_nid[0] ? "\"" : "");
        snprintf(text, sizeof(text), "{%s%s\"n2MbsSmInfo\":{\"ngapIeType\":\"MBS_SES_REQ\",\"ngapData\":{\"contentId\":\"n2\"}}%s%s}",
                ref ? "" : id,
                ref ? "" : "\"notifyUri\":\"http://127.0.0.30:9999/notify\",\"snssai\":{\"sst\":1},",
                body[0] ? "," : "", body);
        json = cJSON_Parse(text);
        CHECK(json != NULL);
        if (ref)
            message.ContextUpdateReqData = OpenAPI_context_update_req_data_parseFromJSON(json);
        else
            message.ContextCreateReqData = OpenAPI_context_create_req_data_parseFromJSON(json);
        CHECK(message.ContextUpdateReqData || message.ContextCreateReqData);
        message.part[0].content_id = (char *)"n2";
        message.part[0].pkbuf = ogs_pkbuf_alloc(NULL, 4);
        ogs_pkbuf_put_data(message.part[0].pkbuf, bc_container, 4);
        message.num_of_part = 1;
    }

    amf_namf_handle_mbs_broadcast_request(bc_stream_of(n), &message);

    if (message.ContextUpdateReqData)
        OpenAPI_context_update_req_data_free(message.ContextUpdateReqData);
    if (message.ContextCreateReqData)
        OpenAPI_context_create_req_data_free(message.ContextCreateReqData);
    if (json)
        cJSON_Delete(json);
    if (message.num_of_part)
        ogs_pkbuf_free(message.part[0].pkbuf);
    return bc_reply[n].status;
}

#define BC_TAI(tac) "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"" tac "\"}"
#define BC_AREA(tais) "\"mbsServiceArea\":{\"taiList\":[" tais "]}"

static amf_gnb_t *add_serving_gnb(uint32_t gnb_id, uint16_t port, uint32_t tac)
{
    amf_gnb_t *gnb = add_gnb(gnb_id, port);

    gnb->state.ng_setup_success = true;
    gnb->num_of_supported_ta_list = 1;
    gnb->supported_ta_list[0].tac.v = tac;
    gnb->supported_ta_list[0].num_of_bplmn_list = 1;
    ogs_plmn_id_build(&gnb->supported_ta_list[0].bplmn_list[0].plmn_id, 999, 70, 2);
    return gnb;
}

#define ADD_IE(MESSAGE, ID, FIELD, CRITICALITY) ({ \
        NGAP_ ## MESSAGE ## IEs_t *ie = CALLOC(1, sizeof(*ie)); \
        ogs_assert(ie); \
        ASN_SEQUENCE_ADD(message->protocolIEs, ie); \
        ie->id = NGAP_ProtocolIE_ID_id_ ## ID; \
        ie->criticality = NGAP_Criticality_ ## CRITICALITY; \
        ie->value.present = NGAP_ ## MESSAGE ## IEs__value_PR_ ## FIELD; \
        ie->value.choice.FIELD = CALLOC(1, sizeof(*ie->value.choice.FIELD)); \
        ogs_assert(ie->value.choice.FIELD); \
        ie->value.choice.FIELD; \
    })

/* One TA of the PLMN 999-70, with the slice of the AMF */
static void add_supported_ta(NGAP_SupportedTAList_t *list, uint32_t tac)
{
    NGAP_SupportedTAItem_t *ta = CALLOC(1, sizeof(*ta));
    NGAP_BroadcastPLMNItem_t *plmn = CALLOC(1, sizeof(*plmn));
    NGAP_SliceSupportItem_t *slice = CALLOC(1, sizeof(*slice));
    ogs_plmn_id_t plmn_id;
    ogs_uint24_t tac24;

    ogs_assert(ta && plmn && slice);
    tac24.v = tac;
    ogs_asn_uint24_to_OCTET_STRING(tac24, &ta->tAC);
    ogs_plmn_id_build(&plmn_id, 999, 70, 2);
    ogs_asn_buffer_to_OCTET_STRING(&plmn_id, OGS_PLMN_ID_LEN, &plmn->pLMNIdentity);
    slice->s_NSSAI = CALLOC(1, sizeof(*slice->s_NSSAI));
    ogs_assert(slice->s_NSSAI);
    ogs_asn_uint8_to_OCTET_STRING(1, &slice->s_NSSAI->sST);
    plmn->tAISliceSupportList = CALLOC(1, sizeof(*plmn->tAISliceSupportList));
    ta->broadcastPLMNList = CALLOC(1, sizeof(*ta->broadcastPLMNList));
    ogs_assert(plmn->tAISliceSupportList && ta->broadcastPLMNList);
    ASN_SEQUENCE_ADD(&plmn->tAISliceSupportList->list, slice);
    ASN_SEQUENCE_ADD(&ta->broadcastPLMNList->list, plmn);
    ASN_SEQUENCE_ADD(&list->list, ta);
}

/* The AMF receives an NG SETUP REQUEST of the gNB \p gnb_id, of 22 bits, that serves \p tac */
static void receive_ng_setup_request(amf_gnb_t *gnb, uint32_t gnb_id, uint32_t tac)
{
    ogs_ngap_message_t pdu;
    NGAP_NGSetupRequest_t *message;
    NGAP_GlobalRANNodeID_t *node;
    NGAP_GlobalGNB_ID_t *id = CALLOC(1, sizeof(*id));
    ogs_plmn_id_t plmn_id;

    memset(&pdu, 0, sizeof(pdu));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = CALLOC(1, sizeof(*pdu.choice.initiatingMessage));
    pdu.choice.initiatingMessage->procedureCode = NGAP_ProcedureCode_id_NGSetup;
    pdu.choice.initiatingMessage->criticality = NGAP_Criticality_reject;
    pdu.choice.initiatingMessage->value.present = NGAP_InitiatingMessage__value_PR_NGSetupRequest;
    message = CALLOC(1, sizeof(*message));
    pdu.choice.initiatingMessage->value.choice.NGSetupRequest = message;
    message->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_NGSetupRequest);

    ogs_plmn_id_build(&plmn_id, 999, 70, 2);
    ogs_asn_buffer_to_OCTET_STRING(&plmn_id, OGS_PLMN_ID_LEN, &id->pLMNIdentity);
    id->gNB_ID = CALLOC(1, sizeof(*id->gNB_ID));
    ogs_ngap_uint32_to_GNB_ID(gnb_id, 22, id->gNB_ID);
    node = ADD_IE(NGSetupRequest, GlobalRANNodeID, GlobalRANNodeID, reject);
    node->present = NGAP_GlobalRANNodeID_PR_globalGNB_ID;
    node->choice.globalGNB_ID = id;
    add_supported_ta(ADD_IE(NGSetupRequest, SupportedTAList, SupportedTAList, reject), tac);
    ADD_IE(NGSetupRequest, DefaultPagingDRX, PagingDRX, ignore);

    ngap_handle_ng_setup_request(gnb, &pdu);
    ogs_ngap_free(&pdu);
}

/* The AMF receives a RAN CONFIGURATION UPDATE of the gNB, which now serves the TAC 1 and \p tac */
static void receive_ran_configuration_update(amf_gnb_t *gnb, uint32_t tac)
{
    ogs_ngap_message_t pdu;
    NGAP_RANConfigurationUpdate_t *message;
    NGAP_SupportedTAList_t *list;

    memset(&pdu, 0, sizeof(pdu));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = CALLOC(1, sizeof(*pdu.choice.initiatingMessage));
    pdu.choice.initiatingMessage->procedureCode = NGAP_ProcedureCode_id_RANConfigurationUpdate;
    pdu.choice.initiatingMessage->criticality = NGAP_Criticality_reject;
    pdu.choice.initiatingMessage->value.present = NGAP_InitiatingMessage__value_PR_RANConfigurationUpdate;
    message = CALLOC(1, sizeof(*message));
    pdu.choice.initiatingMessage->value.choice.RANConfigurationUpdate = message;
    message->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_RANConfigurationUpdate);
    list = ADD_IE(RANConfigurationUpdate, SupportedTAList, SupportedTAList, reject);
    add_supported_ta(list, 1);
    add_supported_ta(list, tac);

    ngap_handle_ran_configuration_update(gnb, &pdu);
    ogs_ngap_free(&pdu);
}

static void remove_broadcast_contexts(void)
{
    amf_mbs_context_t *ctx, *next;

    ogs_list_for_each_safe(&amf_self()->amf_mbs_context_list, next, ctx)
        amf_mbs_context_remove(ctx);
}

typedef enum {
    BC_SETUP_RESPONSE, BC_SETUP_FAILURE, BC_MODIFICATION_RESPONSE, BC_MODIFICATION_FAILURE, BC_RELEASE_RESPONSE,
} bc_answer_e;

/* The answer of \p gnb about the session "000001", with its transfer IE, as the AMF receives it (encoded and decoded) */
#define BC_ANSWER(OUTCOME, FIELD, PDU_PR, PROCEDURE, MESSAGE, TRANSFER_ID, TRANSFER, HANDLER) do { \
        NGAP_ ## MESSAGE ## IEs_t *ie; \
        NGAP_ ## MESSAGE ## _t *answer = ogs_calloc(1, sizeof(*answer)); \
        pdu.present = PDU_PR; \
        pdu.choice.FIELD = ogs_calloc(1, sizeof(*pdu.choice.FIELD)); \
        pdu.choice.FIELD->procedureCode = NGAP_ProcedureCode_id_ ## PROCEDURE; \
        pdu.choice.FIELD->criticality = NGAP_Criticality_reject; \
        pdu.choice.FIELD->value.present = NGAP_ ## OUTCOME ## __value_PR_ ## MESSAGE; \
        pdu.choice.FIELD->value.choice.MESSAGE = answer; \
        answer->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_ ## MESSAGE); \
        ie = ogs_calloc(1, sizeof(*ie)); \
        ASN_SEQUENCE_ADD(answer->protocolIEs, ie); \
        ie->id = NGAP_ProtocolIE_ID_id_MBS_SessionID; \
        ie->criticality = NGAP_Criticality_reject; \
        ie->value.present = NGAP_ ## MESSAGE ## IEs__value_PR_MBS_SessionID; \
        ie->value.choice.MBS_SessionID = ogs_calloc(1, sizeof(NGAP_MBS_SessionID_t)); \
        ogs_ngap_mbs_session_id_to_ASN(&tmgi, ie->value.choice.MBS_SessionID); \
        ie = ogs_calloc(1, sizeof(*ie)); \
        ASN_SEQUENCE_ADD(answer->protocolIEs, ie); \
        ie->id = NGAP_ProtocolIE_ID_id_ ## TRANSFER_ID; \
        ie->criticality = NGAP_Criticality_ignore; \
        ie->value.present = NGAP_ ## MESSAGE ## IEs__value_PR_OCTET_STRING_CONTAINING_ ## TRANSFER; \
        OCTET_STRING_fromBuf(&ie->value.choice.OCTET_STRING_CONTAINING_ ## TRANSFER, "\x05\x06", 2); \
        handler = HANDLER; \
    } while (0)

static void bc_answer(amf_gnb_t *gnb, bc_answer_e kind)
{
    ogs_ngap_message_t pdu, decoded;
    ogs_tmgi_t tmgi = make_tmgi("000001");
    ogs_pkbuf_t *pkbuf;
    void (*handler)(amf_gnb_t *, ogs_ngap_message_t *) = NULL;

    ogs_cpystrn(tmgi.nid, bc_nid, sizeof(tmgi.nid));
    memset(&pdu, 0, sizeof(pdu));
    switch (kind) {
    case BC_SETUP_RESPONSE:
        BC_ANSWER(SuccessfulOutcome, successfulOutcome, NGAP_NGAP_PDU_PR_successfulOutcome, BroadcastSessionSetup,
                BroadcastSessionSetupResponse, MBSSessionSetupResponseTransfer,
                MBSSessionSetupOrModResponseTransfer_, ngap_handle_broadcast_session_setup_response);
        break;
    case BC_SETUP_FAILURE:
        BC_ANSWER(UnsuccessfulOutcome, unsuccessfulOutcome, NGAP_NGAP_PDU_PR_unsuccessfulOutcome, BroadcastSessionSetup,
                BroadcastSessionSetupFailure, MBSSessionSetupFailureTransfer,
                MBSSessionSetupOrModFailureTransfer_, ngap_handle_broadcast_session_setup_failure);
        break;
    case BC_MODIFICATION_RESPONSE:
        BC_ANSWER(SuccessfulOutcome, successfulOutcome, NGAP_NGAP_PDU_PR_successfulOutcome, BroadcastSessionModification,
                BroadcastSessionModificationResponse, MBSSessionModificationResponseTransfer,
                MBSSessionSetupOrModResponseTransfer_, ngap_handle_broadcast_session_modification_response);
        break;
    case BC_MODIFICATION_FAILURE:
        BC_ANSWER(UnsuccessfulOutcome, unsuccessfulOutcome, NGAP_NGAP_PDU_PR_unsuccessfulOutcome,
                BroadcastSessionModification, BroadcastSessionModificationFailure, MBSSessionModificationFailureTransfer,
                MBSSessionSetupOrModFailureTransfer_, ngap_handle_broadcast_session_modification_failure);
        break;
    case BC_RELEASE_RESPONSE:
        BC_ANSWER(SuccessfulOutcome, successfulOutcome, NGAP_NGAP_PDU_PR_successfulOutcome, BroadcastSessionRelease,
                BroadcastSessionReleaseResponse, MBSSessionReleaseResponseTransfer,
                MBSSessionReleaseResponseTransfer_, ngap_handle_broadcast_session_release_response);
        break;
    }

    pkbuf = ogs_ngap_encode(&pdu);
    CHECK(pkbuf != NULL);
    if (!pkbuf)
        return;
    memset(&decoded, 0, sizeof(decoded));
    CHECK(ogs_ngap_decode(&decoded, pkbuf) == OGS_OK);
    ogs_pkbuf_free(pkbuf);
    handler(gnb, &decoded);
    ogs_ngap_free(&decoded);
}

/* TS 29.518 V19.8.0 clause 5.6.2.2: "The AMF should respond success when it receives the first successful response from the
 * NG-RAN(s)." The response names the context and, when every NG-RAN has answered, says that the start is complete. */
static void test_context_create_is_answered_by_the_first_success(void)
{
    amf_gnb_t *a = add_serving_gnb(0x100, 1001, 1), *b = add_serving_gnb(0x200, 1002, 1);
    ogs_tmgi_t tmgi = make_tmgi("000001");
    amf_mbs_context_t *ctx;

    bc_start();
    CHECK(bc_request(0, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREA(BC_TAI("000001"))) == 0);
    CHECK(num_bc_sent == 2 && bc_was_sent(a, NGAP_ProcedureCode_id_BroadcastSessionSetup) &&
            bc_was_sent(b, NGAP_ProcedureCode_id_BroadcastSessionSetup));
    ctx = amf_mbs_context_find_by_tmgi(&tmgi);
    CHECK(ctx && !ctx->tmgi.expiration_time);

    bc_answer(a, BC_SETUP_FAILURE);
    CHECK(bc_reply[0].status == 0);
    bc_answer(b, BC_SETUP_RESPONSE);
    CHECK(bc_reply[0].status == OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(strcmp(bc_reply[0].operation_status, "MBS_SESSION_START_COMPLETE") == 0);
    CHECK(ctx && amf_mbs_context_find_by_ref(bc_reply[0].ref) == ctx);

    bc_recording = false;
    if (ctx)
        amf_mbs_context_remove(ctx);
    amf_gnb_remove(a);
    amf_gnb_remove(b);
}

/* TS 29.571 V19.8.0 clause 5.9.4.4: "At least one of the ncgiList IE and taiList IE shall be present." An area of cells alone
 * is for the NG-RAN nodes that serve the TAI of one of them (clause 5.9.4.5: "These cells pertain to the TAI indicated in the
 * tai IE."), and one that names no place for none, not for every node. */
static void test_area_without_tai_list(void)
{
    static const char *const no_place[] = {
        "\"mbsServiceArea\":{}",
        "\"mbsServiceArea\":{\"taiList\":[]}",
        "\"mbsServiceArea\":{\"ncgiList\":[]}",
        "\"mbsServiceArea\":{\"intendedServAreaList\":[\"AAAA\"]}",
        "\"mbsServiceAreaInfoList\":[{\"areaSessionId\":1,\"mbsServiceArea\":{}}]",
    };
    amf_gnb_t *a = add_serving_gnb(0x100, 1001, 1), *b = add_serving_gnb(0x200, 1002, 2);
    int i;

    for (i = 0; i < (int)OGS_ARRAY_SIZE(no_place); i++) {
        bc_start();
        CHECK(bc_request(0, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, no_place[i]) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
        CHECK(num_bc_sent == 0 && ogs_list_empty(&amf_self()->amf_mbs_context_list));
    }

    bc_start();
    CHECK(bc_request(0, OGS_SBI_HTTP_METHOD_POST, NULL, NULL,
                "\"mbsServiceArea\":{\"ncgiList\":[{\"tai\":" BC_TAI("000002") ",\"cellList\":["
                "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"nrCellId\":\"000800001\"}]}]}") == 0);
    CHECK(num_bc_sent == 1 && bc_sent[0].gnb == b);
    bc_answer(b, BC_SETUP_RESPONSE);
    CHECK(bc_reply[0].status == OGS_SBI_HTTP_STATUS_CREATED);

    num_bc_sent = 0;
    for (i = 0; i < (int)OGS_ARRAY_SIZE(no_place); i++)
        CHECK(bc_request(i + 1, OGS_SBI_HTTP_METHOD_POST, bc_reply[0].ref, OGS_SBI_RESOURCE_NAME_UPDATE, no_place[i]) ==
                OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(num_bc_sent == 0);

    bc_recording = false;
    remove_broadcast_contexts();
    amf_gnb_remove(a);
    amf_gnb_remove(b);
}

/* TS 29.518 V19.8.0 clause 5.6.2.3: "If the AMF received the NG-RAN responses from all involved NG-RAN(s), the AMF shall
 * include an indication of completion of the operation in all NG-RANs." The responses are those to the operation: a node
 * that answers the Setup of the ContextCreate when the ContextUpdate has already been sent does not answer the update. What
 * it reports still goes to the MB-SMF (clause 5.6.2.2), with the completion of the start. */
static void test_late_setup_response_is_not_the_answer_to_the_update(void)
{
    amf_gnb_t *a = add_serving_gnb(0x100, 1001, 1), *b = add_serving_gnb(0x200, 1002, 1);

    bc_start();
    CHECK(bc_request(0, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREA(BC_TAI("000001"))) == 0);
    CHECK(num_bc_sent == 2 && bc_was_sent(a, NGAP_ProcedureCode_id_BroadcastSessionSetup) &&
            bc_was_sent(b, NGAP_ProcedureCode_id_BroadcastSessionSetup));
    bc_answer(a, BC_SETUP_RESPONSE);
    CHECK(bc_reply[0].status == OGS_SBI_HTTP_STATUS_CREATED && !bc_reply[0].operation_status[0]);

    /* B still owes the answer to its Setup */
    num_bc_sent = 0;
    CHECK(bc_request(1, OGS_SBI_HTTP_METHOD_POST, bc_reply[0].ref, OGS_SBI_RESOURCE_NAME_UPDATE, "") == 0);
    CHECK(num_bc_sent == 2 && bc_was_sent(a, NGAP_ProcedureCode_id_BroadcastSessionModification) &&
            bc_was_sent(b, NGAP_ProcedureCode_id_BroadcastSessionModification));
    bc_answer(b, BC_SETUP_RESPONSE);
    CHECK(bc_reply[1].status == 0);
    CHECK(num_bc_notified == 1 && bc_notified[0].containers == 1 &&
            bc_notified[0].operation_status == OpenAPI_operation_status_MBS_SESSION_START_COMPLETE);

    bc_answer(a, BC_MODIFICATION_RESPONSE);
    CHECK(bc_reply[1].status == OGS_SBI_HTTP_STATUS_OK && !bc_reply[1].operation_status[0]);
    bc_answer(b, BC_MODIFICATION_RESPONSE);
    CHECK(num_bc_notified == 2 && bc_notified[1].containers == 1 &&
            bc_notified[1].operation_status == OpenAPI_operation_status_MBS_SESSION_UPDATE_COMPLETE);
    /* a second answer of a node is the answer to nothing */
    bc_answer(b, BC_MODIFICATION_RESPONSE);
    CHECK(num_bc_notified == 2);

    CHECK(bc_request(2, OGS_SBI_HTTP_METHOD_DELETE, bc_reply[0].ref, NULL, NULL) == 0);
    bc_answer(a, BC_RELEASE_RESPONSE);
    bc_answer(b, BC_RELEASE_RESPONSE);
    CHECK(bc_reply[2].status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_context_list));

    bc_recording = false;
    amf_gnb_remove(a);
    amf_gnb_remove(b);
}

/* TS 23.527 V19.5.0 clause 8.5: “Upon receipt of the Broadcast Session Modification Request with the N3mb path failure indication, the NG-RAN may switch to N3mb data delivery from another 5GC” */
static void test_update_of_a_node_with_a_path_failure(void)
{
    static const char listed[] = "\"ranIdList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},"
        "\"gNbId\":{\"bitLength\":22,\"gNBValue\":\"000100\"}}]";
    amf_gnb_t *a = add_serving_gnb(0x100, 1001, 1), *b = add_serving_gnb(0x200, 1002, 1);
    ogs_tmgi_t tmgi = make_tmgi("000001");
    amf_mbs_context_t *ctx;
    char body[400];

    bc_start();
    bc_request(0, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREA(BC_TAI("000001")));
    bc_answer(a, BC_SETUP_RESPONSE);
    bc_answer(b, BC_SETUP_RESPONSE);
    CHECK(bc_reply[0].status == OGS_SBI_HTTP_STATUS_CREATED);

    /* the container says something new to the node: it is modified, and its answer goes to the MB-SMF */
    num_bc_sent = 0;
    bc_container = "\x05\x02\x03\x04";
    snprintf(body, sizeof(body), "%s,\"n2MbsInfoChangeInd\":true", listed);
    CHECK(bc_request(1, OGS_SBI_HTTP_METHOD_POST, bc_reply[0].ref, OGS_SBI_RESOURCE_NAME_UPDATE, body) == 0);
    CHECK(num_bc_sent == 1 && bc_was_sent(a, NGAP_ProcedureCode_id_BroadcastSessionModification) &&
            bc_sent[0].container == 5);
    bc_answer(a, BC_MODIFICATION_RESPONSE);
    CHECK(bc_reply[1].status == OGS_SBI_HTTP_STATUS_OK &&
            strcmp(bc_reply[1].operation_status, "MBS_SESSION_UPDATE_COMPLETE") == 0);
    /* another one is not set up with it later */
    ctx = amf_mbs_context_find_by_tmgi(&tmgi);
    CHECK(ctx && ctx->n2_mbs_sm_request && *(uint8_t *)ctx->n2_mbs_sm_request->data == 1);
    bc_container = "\x01\x02\x03\x04";

    /* TS 23.527 V19.5.0 clause 8.3.2.3: “The AMF sends the N2 MBS Session Setup Request message to the NG-RAN node(s)” */
    num_bc_sent = 0;
    CHECK(bc_request(2, OGS_SBI_HTTP_METHOD_POST, bc_reply[0].ref, OGS_SBI_RESOURCE_NAME_UPDATE, listed) == 0);
    CHECK(num_bc_sent == 1 && bc_was_sent(a, NGAP_ProcedureCode_id_BroadcastSessionSetup));
    bc_answer(a, BC_SETUP_RESPONSE);
    CHECK(bc_reply[2].status == OGS_SBI_HTTP_STATUS_OK);

    bc_recording = false;
    remove_broadcast_contexts();
    amf_gnb_remove(a);
    amf_gnb_remove(b);
}

/* TS 29.518 V19.8.0 clause 5.6.2.3: "The 200 OK response may contain one or more N2 MBS Session Management containers, if
 * such information (e.g. MBS Session Setup or Modification Response Transfer IE, MBS Session Setup or Modification Failure
 * Transfer IE or MBS Session Release Response Transfer IE in TS 38.413 [12]) needs to be transferred to the MB-SMF." The
 * failure of a node does not fail the update while another may still apply it. */
static void test_context_update_is_answered_by_the_first_success(void)
{
    amf_gnb_t *a = add_serving_gnb(0x100, 1001, 1), *b = add_serving_gnb(0x200, 1002, 1), *late = NULL;

    bc_start();
    bc_request(0, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREA(BC_TAI("000001")));
    bc_answer(a, BC_SETUP_RESPONSE);
    bc_answer(b, BC_SETUP_FAILURE);
    CHECK(bc_reply[0].status == OGS_SBI_HTTP_STATUS_CREATED);
    late = add_serving_gnb(0x300, 1003, 1);

    /* only A holds the session */
    num_bc_sent = 0;
    CHECK(bc_request(1, OGS_SBI_HTTP_METHOD_POST, bc_reply[0].ref, OGS_SBI_RESOURCE_NAME_UPDATE, "") == 0);
    CHECK(num_bc_sent == 3 && bc_was_sent(a, NGAP_ProcedureCode_id_BroadcastSessionModification));
    CHECK(bc_was_sent(b, NGAP_ProcedureCode_id_BroadcastSessionSetup));
    CHECK(bc_was_sent(late, NGAP_ProcedureCode_id_BroadcastSessionSetup));
    bc_answer(b, BC_SETUP_FAILURE);
    CHECK(bc_reply[1].status == 0);
    bc_answer(a, BC_MODIFICATION_RESPONSE);
    CHECK(bc_reply[1].status == OGS_SBI_HTTP_STATUS_OK && !bc_reply[1].operation_status[0]);
    bc_answer(late, BC_SETUP_RESPONSE);
    CHECK(num_bc_notified == 2 &&
            bc_notified[1].operation_status == OpenAPI_operation_status_MBS_SESSION_UPDATE_COMPLETE);

    /* no node applies it */
    amf_gnb_remove(b);
    CHECK(bc_request(2, OGS_SBI_HTTP_METHOD_POST, bc_reply[0].ref, OGS_SBI_RESOURCE_NAME_UPDATE, "") == 0);
    bc_answer(a, BC_MODIFICATION_FAILURE);
    CHECK(bc_reply[2].status == 0);
    bc_answer(late, BC_MODIFICATION_FAILURE);
    CHECK(bc_reply[2].status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);

    bc_recording = false;
    remove_broadcast_contexts();
    amf_gnb_remove(a);
    amf_gnb_remove(late);
}

/* TS 23.247 V19.3.0 clause 7.3.3: "Depending on the change of the MBS service area, the AMF may send MBS Session Resource
 * Setup to some NG-RANs in new MBS service area (see clause 7.3.1) and MBS Session Resource Release to some other NG-RANs
 * in old MBS service area." An update that is refused leaves the session where it was. */
static void test_refused_update_does_not_release_the_node_that_leaves(void)
{
    amf_gnb_t *a = add_serving_gnb(0x100, 1001, 1), *b = add_serving_gnb(0x200, 1002, 2);

    bc_start();
    bc_request(0, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREA(BC_TAI("000001") "," BC_TAI("000002")));
    bc_answer(a, BC_SETUP_RESPONSE);
    bc_answer(b, BC_SETUP_RESPONSE);
    CHECK(bc_reply[0].status == OGS_SBI_HTTP_STATUS_CREATED);

    num_bc_sent = 0;
    bc_unreachable = b;
    bc_request(1, OGS_SBI_HTTP_METHOD_POST, bc_reply[0].ref, OGS_SBI_RESOURCE_NAME_UPDATE, BC_AREA(BC_TAI("000002")));
    CHECK(bc_reply[1].status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
    CHECK(num_bc_sent == 0);

    /* the same update once B can be reached: A is released after B has taken it */
    bc_unreachable = NULL;
    CHECK(bc_request(2, OGS_SBI_HTTP_METHOD_POST, bc_reply[0].ref, OGS_SBI_RESOURCE_NAME_UPDATE,
            BC_AREA(BC_TAI("000002"))) == 0);
    CHECK(num_bc_sent == 1 && bc_sent[0].gnb == b &&
            bc_sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionModification);
    bc_answer(b, BC_MODIFICATION_RESPONSE);
    CHECK(bc_reply[2].status == OGS_SBI_HTTP_STATUS_OK);
    CHECK(num_bc_sent == 2 && bc_sent[1].gnb == a &&
            bc_sent[1].procedure == NGAP_ProcedureCode_id_BroadcastSessionRelease);

    bc_recording = false;
    remove_broadcast_contexts();
    amf_gnb_remove(a);
    amf_gnb_remove(b);
}

static bool area_is_tac(const amf_mbs_context_t *ctx, const char *tac)
{
    const ogs_mbs_service_area_t *area = ctx->mbs_service_area;

    return area && area->tai_list && ogs_list_count(area->tai_list) == 1 &&
        strcmp(((ogs_tai_t *)ogs_list_first(area->tai_list))->tac, tac) == 0;
}

/* An update that every node refuses leaves the context as it was: the service area, the container for the restoration, the
 * notification URI and the session in the node that would have left. The MB-SMF can send the update again. */
static void test_update_that_every_node_refuses_changes_nothing(void)
{
    amf_gnb_t *a = add_serving_gnb(0x100, 1001, 1), *b = add_serving_gnb(0x200, 1002, 2), *c = add_serving_gnb(0x300, 1003, 2);
    ogs_tmgi_t tmgi = make_tmgi("000001");
    amf_mbs_context_t *ctx;

    bc_start();
    bc_request(0, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREA(BC_TAI("000001")));
    bc_answer(a, BC_SETUP_RESPONSE);
    CHECK(bc_reply[0].status == OGS_SBI_HTTP_STATUS_CREATED);
    ctx = amf_mbs_context_find_by_tmgi(&tmgi);
    ogs_assert(ctx);

    num_bc_sent = 0;
    bc_container = "\x05\x06\x07\x08";
    CHECK(bc_request(1, OGS_SBI_HTTP_METHOD_POST, bc_reply[0].ref, OGS_SBI_RESOURCE_NAME_UPDATE,
            "\"notifyUri\":\"http://127.0.0.30:9999/other\"," BC_AREA(BC_TAI("000002"))) == 0);
    bc_answer(b, BC_SETUP_FAILURE);
    CHECK(bc_reply[1].status == 0);
    bc_answer(c, BC_SETUP_FAILURE);
    CHECK(bc_reply[1].status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
    CHECK(!bc_was_sent(a, NGAP_ProcedureCode_id_BroadcastSessionRelease));
    CHECK(area_is_tac(ctx, "000001"));
    CHECK(ctx->n2_mbs_sm_request->len == 4 && memcmp(ctx->n2_mbs_sm_request->data, "\x01\x02\x03\x04", 4) == 0);
    CHECK(strcmp(ctx->notify_uri, "http://127.0.0.30:9999/notify") == 0);

    /* the update again: a node takes it, and A leaves */
    num_bc_sent = 0;
    CHECK(bc_request(2, OGS_SBI_HTTP_METHOD_POST, bc_reply[0].ref, OGS_SBI_RESOURCE_NAME_UPDATE,
            "\"n2MbsInfoChangeInd\":false," BC_AREA(BC_TAI("000002"))) == 0);
    CHECK(num_bc_sent == 2 && bc_was_sent(b, NGAP_ProcedureCode_id_BroadcastSessionSetup) &&
            bc_was_sent(c, NGAP_ProcedureCode_id_BroadcastSessionSetup));
    bc_answer(b, BC_SETUP_RESPONSE);
    CHECK(bc_reply[2].status == OGS_SBI_HTTP_STATUS_OK);
    CHECK(num_bc_sent == 3 && bc_was_sent(a, NGAP_ProcedureCode_id_BroadcastSessionRelease));
    bc_answer(c, BC_SETUP_FAILURE);
    CHECK(area_is_tac(ctx, "000002"));
    CHECK(memcmp(ctx->n2_mbs_sm_request->data, "\x05\x06\x07\x08", 4) == 0);

    bc_container = "\x01\x02\x03\x04";
    bc_recording = false;
    remove_broadcast_contexts();
    amf_gnb_remove(a);
    amf_gnb_remove(b);
    amf_gnb_remove(c);
}

static void response_time_ends(amf_mbs_context_t *ctx)
{
    CHECK(ctx->response_deadline > 0);
    ctx->response_deadline = 1;
    amf_namf_handle_mbs_broadcast_response_timeout(ctx->index);
}

/* TS 29.518 V19.8.0 clause 5.6.2.3: "If the AMF does not receive responses from all NG-RAN nodes before the maximum response
 * time elapses since the reception of the Namf_MBSBroadcast_ContextUpdate Request, then the AMF should send one
 * Namf_MBSBroadcast_ContextStatusNotify request indicating the incompletion of the Broadcast MBS session update." The request
 * is answered too, if no NG-RAN has succeeded yet: the next one can be taken. */
static void test_request_is_answered_when_its_response_time_ends(void)
{
    amf_gnb_t *a = add_serving_gnb(0x100, 1001, 1), *b = add_serving_gnb(0x200, 1002, 1);
    ogs_tmgi_t tmgi = make_tmgi("000001");
    amf_mbs_context_t *ctx;

    /* the start fails, and its context goes */
    bc_start();
    CHECK(bc_request(0, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, "\"maxResponseTime\":5," BC_AREA(BC_TAI("000001"))) == 0);
    bc_answer(a, BC_SETUP_FAILURE);
    CHECK(bc_reply[0].status == 0);
    num_bc_sent = 0;
    ctx = amf_mbs_context_find_by_tmgi(&tmgi);
    ogs_assert(ctx);
    response_time_ends(ctx);
    CHECK(num_bc_notified == 1 &&
            bc_notified[0].operation_status == OpenAPI_operation_status_MBS_SESSION_START_INCOMPLETE);
    CHECK(bc_reply[0].status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
    CHECK(num_bc_sent == 1 && bc_was_sent(b, NGAP_ProcedureCode_id_BroadcastSessionRelease));
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_context_list));
    remove_broadcast_contexts();

    /* the update stays, for the node that has yet to answer */
    bc_start();
    bc_request(0, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREA(BC_TAI("000001")));
    bc_answer(a, BC_SETUP_RESPONSE);
    bc_answer(b, BC_SETUP_RESPONSE);
    CHECK(bc_reply[0].status == OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(bc_request(1, OGS_SBI_HTTP_METHOD_POST, bc_reply[0].ref, OGS_SBI_RESOURCE_NAME_UPDATE,
            "\"maxResponseTime\":5," BC_AREA(BC_TAI("000001") "," BC_TAI("000002"))) == 0);
    bc_answer(a, BC_MODIFICATION_FAILURE);
    num_bc_notified = 0;
    ctx = amf_mbs_context_find_by_tmgi(&tmgi);
    ogs_assert(ctx);
    response_time_ends(ctx);
    CHECK(num_bc_notified == 1 &&
            bc_notified[0].operation_status == OpenAPI_operation_status_MBS_SESSION_UPDATE_INCOMPLETE);
    CHECK(bc_reply[1].status == OGS_SBI_HTTP_STATUS_OK &&
            strcmp(bc_reply[1].operation_status, "MBS_SESSION_UPDATE_INCOMPLETE") == 0);
    CHECK(bc_request(2, OGS_SBI_HTTP_METHOD_POST, bc_reply[0].ref, OGS_SBI_RESOURCE_NAME_UPDATE, "") == 0);
    bc_answer(b, BC_MODIFICATION_FAILURE);
    CHECK(ogs_list_count(ctx->mbs_service_area->tai_list) == 2);

    bc_recording = false;
    remove_broadcast_contexts();
    amf_gnb_remove(a);
    amf_gnb_remove(b);
}

/* A ContextCreate of a session that has a context replaces it: the nodes out of the new service area are released, and the
 * answers to the requests of the replaced context are not answers to this one */
static void test_repeated_context_create_takes_the_nodes_of_the_replaced_one(void)
{
    amf_gnb_t *a = add_serving_gnb(0x100, 1001, 1), *b = add_serving_gnb(0x200, 1002, 2);
    amf_gnb_t *c = add_serving_gnb(0x300, 1003, 2);

    bc_start();
    bc_request(0, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREA(BC_TAI("000001") "," BC_TAI("000002")));
    bc_answer(a, BC_SETUP_RESPONSE);
    bc_answer(b, BC_SETUP_RESPONSE);
    CHECK(bc_reply[0].status == OGS_SBI_HTTP_STATUS_CREATED);

    num_bc_sent = num_bc_notified = 0;
    bc_request(1, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREA(BC_TAI("000002")));
    CHECK(num_bc_sent == 3 && bc_was_sent(a, NGAP_ProcedureCode_id_BroadcastSessionRelease) &&
            bc_was_sent(b, NGAP_ProcedureCode_id_BroadcastSessionSetup) &&
            bc_was_sent(c, NGAP_ProcedureCode_id_BroadcastSessionSetup));
    CHECK(ogs_list_count(&amf_self()->amf_mbs_context_list) == 1);

    /* C answers the request of the replaced context first */
    bc_answer(c, BC_SETUP_FAILURE);
    CHECK(bc_reply[1].status == 0 && num_bc_notified == 0);
    bc_answer(c, BC_SETUP_RESPONSE);
    CHECK(bc_reply[1].status == OGS_SBI_HTTP_STATUS_CREATED && !bc_reply[1].operation_status[0]);
    bc_answer(a, BC_RELEASE_RESPONSE);
    bc_answer(b, BC_SETUP_RESPONSE);
    CHECK(num_bc_notified >= 1 && bc_notified[num_bc_notified - 1].operation_status ==
            OpenAPI_operation_status_MBS_SESSION_START_COMPLETE);

    /* one that fails ends the session, also in the nodes that it did not have to reach */
    num_bc_sent = 0;
    bc_unreachable = a;
    bc_request(2, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREA(BC_TAI("000001")));
    CHECK(bc_reply[2].status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
    CHECK(num_bc_sent == 2 && bc_was_sent(b, NGAP_ProcedureCode_id_BroadcastSessionRelease) &&
            bc_was_sent(c, NGAP_ProcedureCode_id_BroadcastSessionRelease));
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_context_list));
    bc_unreachable = NULL;

    /* a node that the ContextRelease of the replaced context was releasing is not sent the release twice */
    bc_start();
    bc_request(0, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREA(BC_TAI("000001") "," BC_TAI("000002")));
    bc_answer(a, BC_SETUP_RESPONSE);
    bc_answer(b, BC_SETUP_RESPONSE);
    bc_answer(c, BC_SETUP_RESPONSE);
    bc_request(1, OGS_SBI_HTTP_METHOD_DELETE, bc_reply[0].ref, NULL, NULL);
    CHECK(num_bc_sent == 6);
    num_bc_sent = 0;
    bc_request(2, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREA(BC_TAI("000002")));
    CHECK(num_bc_sent == 2 && bc_was_sent(b, NGAP_ProcedureCode_id_BroadcastSessionSetup) &&
            bc_was_sent(c, NGAP_ProcedureCode_id_BroadcastSessionSetup));
    bc_answer(b, BC_RELEASE_RESPONSE);
    CHECK(bc_reply[2].status == 0);
    bc_answer(b, BC_SETUP_RESPONSE);
    CHECK(bc_reply[2].status == OGS_SBI_HTTP_STATUS_CREATED);

    bc_recording = false;
    remove_broadcast_contexts();
    amf_gnb_remove(a);
    amf_gnb_remove(b);
    amf_gnb_remove(c);
}

#define BC_AREA_ITEM(id, tac) \
    "{\"areaSessionId\":" id ",\"mbsServiceArea\":{\"taiList\":[" BC_TAI(tac) "]}}"
#define BC_AREAS(items) "\"mbsServiceAreaInfoList\":[" items "]"

static bool bc_was_sent_areas(const amf_gnb_t *gnb, long procedure, const char *areas)
{
    int i;

    for (i = 0; i < num_bc_sent; i++)
        if (bc_sent[i].gnb == gnb && bc_sent[i].procedure == procedure && strcmp(bc_sent[i].areas, areas) == 0)
            return true;
    return false;
}

static void serve_tac_too(amf_gnb_t *gnb, uint32_t tac)
{
    gnb->supported_ta_list[1] = gnb->supported_ta_list[0];
    gnb->supported_ta_list[1].tac.v = tac;
    gnb->num_of_supported_ta_list = 2;
}

/* TS 29.518 V19.8.0 clause 5.6.2.2: "There shall be only one broadcast MBS session context per MBS session, or per MBS session
 * and Area Session ID for an MBS session with Location dependent Broadcast service." Two MB-SMFs start the same session, each
 * in its area, and node A serves both: each one is answered with what the node answers to its request. */
static void test_contexts_of_a_location_dependent_session(void)
{
    amf_gnb_t *a = add_serving_gnb(0x100, 1001, 1), *b = add_serving_gnb(0x200, 1002, 2);
    const long setup = NGAP_ProcedureCode_id_BroadcastSessionSetup;
    const long modification = NGAP_ProcedureCode_id_BroadcastSessionModification;

    serve_tac_too(a, 2);
    bc_start();
    bc_request(0, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREAS(BC_AREA_ITEM("1", "000001")));
    CHECK(num_bc_sent == 1 && bc_was_sent_areas(a, setup, "1"));
    num_bc_sent = 0;
    bc_request(1, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREAS(BC_AREA_ITEM("2", "000002")));
    CHECK(num_bc_sent == 2 && bc_was_sent_areas(a, modification, "2,1") && bc_was_sent_areas(b, setup, "2"));
    CHECK(bc_reply[0].status == 0 && ogs_list_count(&amf_self()->amf_mbs_context_list) == 2);

    bc_answer(a, BC_SETUP_RESPONSE);
    CHECK(bc_reply[0].status == OGS_SBI_HTTP_STATUS_CREATED && bc_reply[1].status == 0);
    bc_answer(b, BC_SETUP_FAILURE);
    bc_answer(a, BC_MODIFICATION_RESPONSE);
    CHECK(bc_reply[1].status == OGS_SBI_HTTP_STATUS_CREATED && strcmp(bc_reply[0].ref, bc_reply[1].ref) != 0);
    CHECK(strcmp(bc_reply[1].operation_status, "MBS_SESSION_START_COMPLETE") == 0 && num_bc_notified == 0);

    /* the areas of one MB-SMF change: node A keeps that of the other */
    num_bc_sent = 0;
    bc_request(2, OGS_SBI_HTTP_METHOD_POST, bc_reply[1].ref, OGS_SBI_RESOURCE_NAME_UPDATE,
            BC_AREAS(BC_AREA_ITEM("2", "000002") "," BC_AREA_ITEM("3", "000002")));
    CHECK(num_bc_sent == 2 && bc_was_sent_areas(a, modification, "2,3,1") && bc_was_sent_areas(b, setup, "2,3"));
    bc_answer(a, BC_MODIFICATION_RESPONSE);
    bc_answer(b, BC_SETUP_RESPONSE);
    CHECK(bc_reply[2].status == OGS_SBI_HTTP_STATUS_OK && num_bc_notified == 1);

    /* an Area Session ID of the other MB-SMF, or the session as a whole */
    num_bc_sent = 0;
    CHECK(bc_request(3, OGS_SBI_HTTP_METHOD_POST, bc_reply[0].ref, OGS_SBI_RESOURCE_NAME_UPDATE,
                BC_AREAS(BC_AREA_ITEM("3", "000001"))) == OGS_SBI_HTTP_STATUS_FORBIDDEN);
    CHECK(bc_request(4, OGS_SBI_HTTP_METHOD_POST, bc_reply[0].ref, OGS_SBI_RESOURCE_NAME_UPDATE,
                BC_AREA(BC_TAI("000001"))) == OGS_SBI_HTTP_STATUS_FORBIDDEN);
    CHECK(num_bc_sent == 0);

    /* the release of one MB-SMF leaves the area of the other */
    num_bc_notified = 0;
    bc_request(5, OGS_SBI_HTTP_METHOD_DELETE, bc_reply[0].ref, NULL, NULL);
    CHECK(num_bc_sent == 1 && bc_was_sent_areas(a, modification, "2,3") && bc_reply[5].status == 0);
    bc_answer(a, BC_RELEASE_RESPONSE);
    CHECK(bc_reply[5].status == 0);
    bc_answer(a, BC_MODIFICATION_RESPONSE);
    CHECK(bc_reply[5].status == OGS_SBI_HTTP_STATUS_NO_CONTENT && num_bc_notified == 0);
    CHECK(ogs_list_count(&amf_self()->amf_mbs_context_list) == 1 && amf_mbs_context_find_by_ref(bc_reply[1].ref));

    num_bc_sent = 0;
    bc_request(6, OGS_SBI_HTTP_METHOD_DELETE, bc_reply[1].ref, NULL, NULL);
    CHECK(num_bc_sent == 2 && bc_was_sent(a, NGAP_ProcedureCode_id_BroadcastSessionRelease) &&
            bc_was_sent(b, NGAP_ProcedureCode_id_BroadcastSessionRelease));
    bc_answer(a, BC_RELEASE_RESPONSE);
    bc_answer(b, BC_RELEASE_RESPONSE);
    CHECK(bc_reply[6].status == OGS_SBI_HTTP_STATUS_NO_CONTENT && ogs_list_empty(&amf_self()->amf_mbs_context_list));

    bc_recording = false;
    amf_gnb_remove(a);
    amf_gnb_remove(b);
}

/* TS 38.413 V19.4.0 clause 8.17.2.1: “The purpose of the Broadcast Session Modification procedure is to request the NG-RAN node to
 * update the MBS session resources or the area related to a previously established broadcast MBS session.” The second context of
 * a session gives its areas to a node that has the first with those of both. When the node has none, as it refused the
 * first or started anew, it gets a Setup Request: the operation of the MB-SMF is answered by that one. */
static void test_area_is_added_to_the_session_of_a_node(void)
{
    amf_gnb_t *a = add_serving_gnb(0x100, 1001, 1);
    const long setup = NGAP_ProcedureCode_id_BroadcastSessionSetup;
    const long modification = NGAP_ProcedureCode_id_BroadcastSessionModification;
    int restoration = amf_self()->mbs_restoration;
    amf_mbs_context_t *second;

    serve_tac_too(a, 2);
    bc_start();
    bc_request(0, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREAS(BC_AREA_ITEM("1", "000001")));
    bc_request(1, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREAS(BC_AREA_ITEM("2", "000002")));
    CHECK(num_bc_sent == 2 && bc_was_sent_areas(a, setup, "1") && bc_was_sent_areas(a, modification, "2,1"));

    /* the node refuses the first area: it has no session to modify */
    num_bc_sent = 0;
    bc_answer(a, BC_SETUP_FAILURE);
    CHECK(bc_reply[0].status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR && num_bc_sent == 0);
    bc_answer(a, BC_MODIFICATION_FAILURE);
    CHECK(num_bc_sent == 1 && bc_was_sent_areas(a, setup, "2") && bc_reply[1].status == 0);
    bc_answer(a, BC_SETUP_RESPONSE);
    CHECK(bc_reply[1].status == OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(strcmp(bc_reply[1].operation_status, "MBS_SESSION_START_COMPLETE") == 0);

    /* the node has the session, and refuses the area that is added: it goes on with the other */
    num_bc_sent = 0;
    bc_request(2, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREAS(BC_AREA_ITEM("1", "000001")));
    CHECK(num_bc_sent == 1 && bc_was_sent_areas(a, modification, "1,2"));
    bc_answer(a, BC_MODIFICATION_FAILURE);
    CHECK(num_bc_sent == 1 && bc_reply[2].status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
    CHECK(ogs_list_count(&amf_self()->amf_mbs_context_list) == 1);

    /* the node starts anew on the same association: set up for one context, with the areas of both for the other, and with
     * the container that came last, which has the transport of every area */
    bc_request(3, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREAS(BC_AREA_ITEM("1", "000001")));
    bc_answer(a, BC_MODIFICATION_RESPONSE);
    CHECK(bc_reply[3].status == OGS_SBI_HTTP_STATUS_CREATED);
    bc_container = "\x05\x06\x07\x08";
    bc_request(5, OGS_SBI_HTTP_METHOD_POST, bc_reply[1].ref, OGS_SBI_RESOURCE_NAME_UPDATE, "");
    bc_answer(a, BC_MODIFICATION_RESPONSE);
    CHECK(bc_reply[5].status == OGS_SBI_HTTP_STATUS_OK);
    bc_container = "\x01\x02\x03\x04";
    amf_self()->mbs_restoration = AMF_MBS_RESTORATION_BY_AMF;
    num_bc_sent = num_bc_notified = 0;
    amf_namf_handle_mbs_broadcast_ng_setup(a);
    CHECK(num_bc_sent == 2 && bc_was_sent_areas(a, setup, "2") && bc_was_sent_areas(a, modification, "1,2"));
    CHECK(bc_sent[0].container == 5 && bc_sent[1].container == 5);
    bc_answer(a, BC_SETUP_RESPONSE);
    bc_answer(a, BC_MODIFICATION_RESPONSE);
    CHECK(num_bc_notified == 2 && bc_notified[0].containers == 1 && bc_notified[1].containers == 1);
    amf_self()->mbs_restoration = restoration;

    /* refused by the node, the added area is not one of those it goes on with */
    bc_request(4, OGS_SBI_HTTP_METHOD_DELETE, bc_reply[3].ref, NULL, NULL);
    bc_answer(a, BC_MODIFICATION_RESPONSE);
    CHECK(bc_reply[4].status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    second = amf_mbs_context_find_by_ref(bc_reply[1].ref);
    CHECK(second && !amf_mbs_context_shares_gnb(second, a));

    bc_recording = false;
    remove_broadcast_contexts();
    amf_gnb_remove(a);
}

/* TS 23.247 V19.3.0 clause 6.5.2: "In SNPN (Stand-alone Non-Public Network), TMGI is used together with NID (Network
 * Identifier) defined in TS 23.003 [12] to identify an MBS Session." The sessions with the same TMGI in two SNPNs, and that of
 * the PLMN, are three sessions. */
static void test_session_of_an_snpn(void)
{
    static const char *const nids[] = { "", "123456789ab", "00000000001" };
    static const char *const not_valid[] = { "123456789a", "123456789abc", "123456789ag" };
    amf_gnb_t *a = add_serving_gnb(0x100, 1001, 1);
    ogs_list_t none;
    ogs_sbi_request_t *notification;
    amf_mbs_context_t *ctx;
    int i;

    ogs_list_init(&none);
    bc_start();
    for (i = 0; i < (int)OGS_ARRAY_SIZE(nids); i++) {
        bc_nid = nids[i];
        bc_request(i, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREA(BC_TAI("000001")));
        CHECK(num_bc_sent == i + 1 && strcmp(bc_sent[i].nid, nids[i]) == 0);
    }
    CHECK(ogs_list_count(&amf_self()->amf_mbs_context_list) == 3);
    for (i = (int)OGS_ARRAY_SIZE(nids) - 1; i >= 0; i--) {
        bc_nid = nids[i];
        bc_answer(a, BC_SETUP_RESPONSE);
        CHECK(bc_reply[i].status == OGS_SBI_HTTP_STATUS_CREATED && strcmp(bc_reply[i].nid, nids[i]) == 0);
        CHECK(i == 0 || bc_reply[i - 1].status == 0);

        ctx = amf_mbs_context_find_by_ref(bc_reply[i].ref);
        notification = ctx ? amf_namf_build_mbs_broadcast_context_status_notify(ctx, &none,
                OpenAPI_operation_status_MBS_SESSION_START_COMPLETE, false, NULL) : NULL;
        CHECK(notification && !strstr(notification->http.content, "\"nid\"") == !nids[i][0]);
        if (notification) {
            CHECK(strstr(notification->http.content, nids[i]) != NULL);
            ogs_sbi_request_free(notification);
        }
    }

    for (i = 0; i < (int)OGS_ARRAY_SIZE(not_valid); i++) {
        bc_nid = not_valid[i];
        CHECK(bc_request(4 + i, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREA(BC_TAI("000001"))) ==
                OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    }
    CHECK(ogs_list_count(&amf_self()->amf_mbs_context_list) == 3);

    bc_nid = "";
    bc_recording = false;
    remove_broadcast_contexts();
    amf_gnb_remove(a);
}

/* TS 23.527 V19.5.0 clause 8.3.2.4: "the MB-SMF may reselect an alternative AMF by sending a
 * Namf_MBSBroadcast_ContextUpdate Request message with an indication that the alternative AMF needs not trigger any NGAP
 * message to deliver the N2 container". The context of the failed AMF, that of this process before it forgets it, goes on here:
 * it can be updated, restored in a node that restarts and released. */
static void test_context_of_a_failed_amf_is_taken_over(void)
{
    static const char *const nids[] = { "", "123456789ab" };
    amf_gnb_t *a = add_serving_gnb(0x100, 1001, 1);
    amf_mbs_context_t *ctx;
    char ref[100], bad[110];
    int i;

    for (i = 0; i < (int)OGS_ARRAY_SIZE(nids); i++) {
        bc_nid = nids[i];
        bc_start();
        bc_request(0, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREAS(BC_AREA_ITEM("7", "000001")));
        bc_answer(a, BC_SETUP_RESPONSE);
        CHECK(bc_reply[0].status == OGS_SBI_HTTP_STATUS_CREATED);
        ogs_cpystrn(ref, bc_reply[0].ref, sizeof(ref));
        remove_broadcast_contexts();

        /* what is missing: the indication, the service area, a reference that tells the session */
        num_bc_sent = 0;
        CHECK(bc_request(1, OGS_SBI_HTTP_METHOD_POST, ref, OGS_SBI_RESOURCE_NAME_UPDATE,
                    BC_AREAS(BC_AREA_ITEM("7", "000001"))) == OGS_SBI_HTTP_STATUS_NOT_FOUND);
        CHECK(bc_request(2, OGS_SBI_HTTP_METHOD_POST, ref, OGS_SBI_RESOURCE_NAME_UPDATE,
                    "\"noNgapSignallingInd\":true") == OGS_SBI_HTTP_STATUS_NOT_FOUND);
        snprintf(bad, sizeof(bad), "%s-1", ref);
        CHECK(bc_request(3, OGS_SBI_HTTP_METHOD_POST, bad, OGS_SBI_RESOURCE_NAME_UPDATE,
                    "\"noNgapSignallingInd\":true," BC_AREAS(BC_AREA_ITEM("7", "000001"))) ==
                OGS_SBI_HTTP_STATUS_NOT_FOUND);
        CHECK(bc_request(4, OGS_SBI_HTTP_METHOD_POST, ref, OGS_SBI_RESOURCE_NAME_UPDATE,
                    "\"noNgapSignallingInd\":true," BC_AREAS("")) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
        CHECK(ogs_list_empty(&amf_self()->amf_mbs_context_list));

        CHECK(bc_request(5, OGS_SBI_HTTP_METHOD_POST, ref, OGS_SBI_RESOURCE_NAME_UPDATE,
                    "\"noNgapSignallingInd\":true,\"notifyUri\":\"http://127.0.0.31:9999/notify\","
                    BC_AREAS(BC_AREA_ITEM("7", "000001"))) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
        CHECK(num_bc_sent == 0);
        ctx = amf_mbs_context_find_by_ref(ref);
        CHECK(ctx && strcmp(ctx->tmgi.mbs_service_id, "000001") == 0 && strcmp(ctx->tmgi.nid, nids[i]) == 0 &&
                ogs_plmn_id_mcc(&ctx->tmgi.plmn_id) == 999 && ogs_plmn_id_mnc(&ctx->tmgi.plmn_id) == 70);
        CHECK(ctx && ctx->s_nssai.sst == 1 && ctx->s_nssai.sd.v == OGS_S_NSSAI_NO_SD_VALUE);
        CHECK(ctx && ctx->notify_uri && strcmp(ctx->notify_uri, "http://127.0.0.31:9999/notify") == 0);

        /* TS 23.527 V19.5.0 clause 8.3.2.4: "The AMF2 continues with the procedures as specified in clauses 8.3.2.2 and
         * 8.3.2.3." */
        amf_self()->mbs_restoration = AMF_MBS_RESTORATION_BY_AMF;
        amf_namf_handle_mbs_broadcast_ng_setup(a);
        amf_self()->mbs_restoration = AMF_MBS_RESTORATION_NONE;
        CHECK(num_bc_sent == 1 && bc_was_sent_areas(a, NGAP_ProcedureCode_id_BroadcastSessionSetup, "7") &&
                strcmp(bc_sent[0].nid, nids[i]) == 0);
        bc_answer(a, BC_SETUP_RESPONSE);
        remove_broadcast_contexts();

        bc_start();
        bc_request(0, OGS_SBI_HTTP_METHOD_POST, ref, OGS_SBI_RESOURCE_NAME_UPDATE,
                "\"noNgapSignallingInd\":true," BC_AREAS(BC_AREA_ITEM("7", "000001")));
        bc_request(1, OGS_SBI_HTTP_METHOD_POST, ref, OGS_SBI_RESOURCE_NAME_UPDATE, "");
        CHECK(num_bc_sent == 1 && bc_was_sent(a, NGAP_ProcedureCode_id_BroadcastSessionModification));
        bc_answer(a, BC_MODIFICATION_RESPONSE);
        CHECK(bc_reply[1].status == OGS_SBI_HTTP_STATUS_OK);
        bc_request(2, OGS_SBI_HTTP_METHOD_DELETE, ref, NULL, NULL);
        CHECK(bc_was_sent(a, NGAP_ProcedureCode_id_BroadcastSessionRelease));
        bc_answer(a, BC_RELEASE_RESPONSE);
        CHECK(bc_reply[2].status == OGS_SBI_HTTP_STATUS_NO_CONTENT && ogs_list_empty(&amf_self()->amf_mbs_context_list));
    }

    bc_nid = "";
    bc_recording = false;
    amf_gnb_remove(a);
}

/* The changes of AMF that the MB-SMF is told: how many, the last one, and what waits for its answer */
static int num_amf_changes;
static cJSON *amf_change;
static char amf_change_uri[128];
static ogs_sbi_client_cb_f amf_change_cb;
static void *amf_change_data;

bool __real_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb,
        ogs_sbi_request_t *request, void *data);
bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb,
        ogs_sbi_request_t *request, void *data);
bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb,
        ogs_sbi_request_t *request, void *data)
{
    if (!request->http.content || !strstr(request->http.content, "AMF_CHANGE"))
        return __real_ogs_sbi_send_request_to_client(client, client_cb, request, data);

    num_amf_changes++;
    cJSON_Delete(amf_change);
    amf_change = cJSON_Parse(request->http.content);
    ogs_cpystrn(amf_change_uri, request->h.uri, sizeof(amf_change_uri));
    ogs_free(amf_change_data);
    amf_change_cb = client_cb;
    amf_change_data = data;
    return true;
}

static void mb_smf_answers_change(int status, const char *cause)
{
    ogs_sbi_response_t *response = ogs_sbi_response_new();

    response->status = status;
    if (cause)
        response->http.content = ogs_msprintf("{\"status\":%d,\"cause\":\"%s\"}", status, cause);
    CHECK(amf_change_data != NULL);
    amf_change_cb(OGS_OK, response, amf_change_data);
    amf_change_data = NULL;
}

#define AMF_A "aaaaaaaa-0000-4000-8000-000000000001"
#define AMF_B "bbbbbbbb-0000-4000-8000-000000000002"
#define AMF_C "cccccccc-0000-4000-8000-000000000003"

/* The process is this AMF of the set from now on, with no context if the earlier one is lost */
static void become_amf(const char *id, bool is_lost)
{
    char *directory = amf_self()->mbs_shared_contexts;

    if (is_lost) {
        amf_self()->mbs_shared_contexts = NULL;
        remove_broadcast_contexts();
        amf_self()->mbs_shared_contexts = directory;
    }
    ogs_free(ogs_sbi_self()->nf_instance->id);
    ogs_sbi_self()->nf_instance->id = ogs_strdup(id);
}

/* The files of the directory for the contexts of an AMF, NULL for all of them */
static int num_shared_by(const char *id)
{
    DIR *directory = opendir(amf_self()->mbs_shared_contexts);
    struct dirent *entry;
    int num = 0;

    while ((entry = readdir(directory)))
        if (entry->d_name[0] != '.' && (!id || (strchr(entry->d_name, '.') && strcmp(strchr(entry->d_name, '.') + 1, id) == 0)))
            num++;
    closedir(directory);
    return num;
}

static void create_shared_context(amf_gnb_t *gnb, const char *area, char *ref, size_t size)
{
    bc_start();
    num_amf_changes = 0;
    bc_request(0, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, area);
    CHECK(num_shared_by(NULL) == 0);
    bc_answer(gnb, BC_SETUP_RESPONSE);
    CHECK(bc_reply[0].status == OGS_SBI_HTTP_STATUS_CREATED && num_shared_by(AMF_A) == 1 && num_shared_by(NULL) == 1);
    ogs_cpystrn(ref, bc_reply[0].ref, size);
}

/* TS 23.527 V19.5.0 clause 8.3.2.4: “another AMF is selected in the same AMF set by an AMF implementation specific mechanism, and this AMF sends a Namf_MBSBroadcast_ContextStatusNotify Request message to the MB-SMF to notify this optionally containing an updated binding indication; or” */
static void test_another_amf_of_the_set_takes_the_contexts(void)
{
    static const char *const areas[] = {
        "\"mbsServiceArea\":{\"taiList\":[" BC_TAI("000001") "],\"intendedServAreaList\":[\"AQID\",\"BAUG\"]},"
            "\"associatedSessionId\":\"together\"",
        BC_AREAS(BC_AREA_ITEM("7", "000001") "," BC_AREA_ITEM("9", "000002")),
    };
    amf_gnb_t *a = add_serving_gnb(0x100, 1001, 1);
    ogs_sbi_nf_instance_t *instance = ogs_sbi_nf_instance_add(), *earlier = ogs_sbi_self()->nf_instance;
    ogs_amf_id_t amf_id = amf_self()->served_guami[0].amf_id;
    char directory[] = "amf-set-XXXXXX", ref[100], from[200], to[200];
    amf_mbs_context_t *ctx;
    cJSON *event;
    int i;

    CHECK(!amf_mbs_share_is_usable("amf-set-none"));
    CHECK(mkdtemp(directory) && amf_mbs_share_is_usable(directory));
    ogs_sbi_nf_instance_set_id(instance, (char *)AMF_A);
    ogs_sbi_self()->nf_instance = instance;
    amf_self()->mbs_shared_contexts = directory;

    for (i = 0; i < (int)OGS_ARRAY_SIZE(areas); i++) {
        become_amf(AMF_A, false);
        create_shared_context(a, areas[i], ref, sizeof(ref));

        /* the update counts once a node takes it */
        bc_request(1, OGS_SBI_HTTP_METHOD_POST, ref, OGS_SBI_RESOURCE_NAME_UPDATE, "\"notifyUri\":\"http://127.0.0.31:9999/new\"");
        bc_answer(a, BC_MODIFICATION_RESPONSE);
        CHECK(bc_reply[1].status == OGS_SBI_HTTP_STATUS_OK);
        bc_request(2, OGS_SBI_HTTP_METHOD_POST, ref, OGS_SBI_RESOURCE_NAME_UPDATE, "\"notifyUri\":\"http://127.0.0.32:9999/newer\"");

        become_amf(AMF_B, true);
        num_bc_sent = 0;
        amf_namf_handle_mbs_broadcast_amf_lost(AMF_C);
        CHECK(ogs_list_empty(&amf_self()->amf_mbs_context_list) && num_shared_by(AMF_A) == 1);
        amf_self()->served_guami[0].amf_id.set2 ^= 1;
        amf_namf_handle_mbs_broadcast_amf_lost(AMF_A);
        CHECK(ogs_list_empty(&amf_self()->amf_mbs_context_list) && num_shared_by(AMF_A) == 1);
        amf_self()->served_guami[0].amf_id = amf_id;

        amf_namf_handle_mbs_broadcast_amf_lost(AMF_A);
        ctx = amf_mbs_context_find_by_ref(ref);
        CHECK(ctx && ogs_list_count(&amf_self()->amf_mbs_context_list) == 1 && num_shared_by(AMF_B) == 1 && num_shared_by(NULL) == 1);
        if (!ctx)
            break;
        CHECK(ctx->notify_uri && strcmp(ctx->notify_uri, "http://127.0.0.31:9999/new") == 0);
        CHECK(ctx->n2_mbs_sm_request->len == 4 && memcmp(ctx->n2_mbs_sm_request->data, bc_container, 4) == 0);
        CHECK(ctx->location_dependent == (i == 1) && ogs_list_count(&ctx->area_items) == 2 * i);
        CHECK(ogs_mbs_service_area_intended_count(ctx->mbs_service_area) == (i ? 0 : 2));
        CHECK(ctx->associated_session_id_len == (i ? 0 : strlen("\"together\"")));
        CHECK(num_bc_sent == 0 && amf_mbs_context_find_involved_gnb(ctx, a));

        /* the MB-SMF is told */
        event = cJSON_GetArrayItem(cJSON_GetObjectItem(amf_change, "operationEvents"), 0);
        CHECK(num_amf_changes == 1 && event && strcmp(cJSON_GetObjectItem(event, "opEventType")->valuestring, "AMF_CHANGE") == 0);
        CHECK(event && strcmp(cJSON_GetObjectItem(event, "amfId")->valuestring, AMF_B) == 0);
        CHECK(strcmp(amf_change_uri, "http://127.0.0.31:9999/new") == 0);
        CHECK(cJSON_GetObjectItem(amf_change, "mbsSessionId") && !cJSON_GetObjectItem(amf_change, "n2MbsSmInfoList"));

        /* a third AMF, or the same one, does not take it again */
        amf_namf_handle_mbs_broadcast_amf_lost(AMF_A);
        become_amf(AMF_C, false);
        amf_namf_handle_mbs_broadcast_amf_lost(AMF_A);
        CHECK(num_amf_changes == 1 && num_shared_by(AMF_B) == 1 && num_shared_by(NULL) == 1);

        /* nor does the first one when it is back */
        become_amf(AMF_A, false);
        amf_mbs_share_start();
        CHECK(num_shared_by(AMF_B) == 1);
        become_amf(AMF_B, false);
        mb_smf_answers_change(OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL);
        CHECK(amf_mbs_context_find_by_ref(ref) != NULL);

        /* the session goes on */
        bc_request(3, OGS_SBI_HTTP_METHOD_POST, ref, OGS_SBI_RESOURCE_NAME_UPDATE, "");
        CHECK(bc_was_sent(a, NGAP_ProcedureCode_id_BroadcastSessionModification));
        bc_answer(a, BC_MODIFICATION_RESPONSE);
        CHECK(bc_reply[3].status == OGS_SBI_HTTP_STATUS_OK && num_shared_by(AMF_B) == 1);

        if (i == 0) {
            /* the NRF loses this AMF, which is running, and another one takes the context: it does nothing more with it */
            snprintf(from, sizeof(from), "%s/%s." AMF_B, directory, ref);
            snprintf(to, sizeof(to), "%s/%s." AMF_C, directory, ref);
            CHECK(rename(from, to) == 0);
            num_bc_sent = 0;
            CHECK(bc_request(4, OGS_SBI_HTTP_METHOD_DELETE, ref, NULL, NULL) == OGS_SBI_HTTP_STATUS_NOT_FOUND);
            CHECK(num_bc_sent == 0 && ogs_list_empty(&amf_self()->amf_mbs_context_list) && num_shared_by(AMF_C) == 1);

            /* it takes it back, but the session had ended */
            amf_namf_handle_mbs_broadcast_amf_lost(AMF_C);
            CHECK(num_amf_changes == 2 && amf_mbs_context_find_by_ref(ref));
            mb_smf_answers_change(OGS_SBI_HTTP_STATUS_NOT_FOUND, NULL);
            CHECK(bc_was_sent(a, NGAP_ProcedureCode_id_BroadcastSessionRelease));
        } else {
            CHECK(bc_request(4, OGS_SBI_HTTP_METHOD_DELETE, ref, NULL, NULL) == 0 && num_shared_by(AMF_B) == 1);
            bc_answer(a, BC_RELEASE_RESPONSE);
            CHECK(bc_reply[4].status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
        }
        CHECK(ogs_list_empty(&amf_self()->amf_mbs_context_list) && num_shared_by(NULL) == 0);
    }

    /* an update that needs no NG-RAN node counts for the other AMFs too */
    become_amf(AMF_A, true);
    create_shared_context(a, BC_AREA(BC_TAI("000001")), ref, sizeof(ref));
    num_bc_sent = 0;
    CHECK(bc_request(1, OGS_SBI_HTTP_METHOD_POST, ref, OGS_SBI_RESOURCE_NAME_UPDATE, "\"n2MbsInfoChangeInd\":false,"
                "\"notifyUri\":\"http://127.0.0.33:9999/new\"," BC_AREA(BC_TAI("000001"))) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(num_bc_sent == 0);
    become_amf(AMF_B, true);
    amf_namf_handle_mbs_broadcast_amf_lost(AMF_A);
    CHECK(num_amf_changes == 1 && strcmp(amf_change_uri, "http://127.0.0.33:9999/new") == 0);
    mb_smf_answers_change(OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL);
    bc_request(2, OGS_SBI_HTTP_METHOD_DELETE, ref, NULL, NULL);
    bc_answer(a, BC_RELEASE_RESPONSE);
    CHECK(bc_reply[2].status == OGS_SBI_HTTP_STATUS_NO_CONTENT && num_shared_by(NULL) == 0);

    /* the MB-SMF chooses the AMF before this one hears that the other is lost: there is one context */
    become_amf(AMF_A, true);
    create_shared_context(a, areas[1], ref, sizeof(ref));
    become_amf(AMF_B, true);
    CHECK(bc_request(1, OGS_SBI_HTTP_METHOD_POST, ref, OGS_SBI_RESOURCE_NAME_UPDATE,
                "\"noNgapSignallingInd\":true,\"notifyUri\":\"http://127.0.0.31:9999/notify\","
                BC_AREAS(BC_AREA_ITEM("7", "000001"))) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(num_shared_by(AMF_B) == 1 && num_shared_by(NULL) == 1 && num_amf_changes == 1);
    amf_namf_handle_mbs_broadcast_amf_lost(AMF_A);
    CHECK(ogs_list_count(&amf_self()->amf_mbs_context_list) == 1 && num_amf_changes == 1);

    /* an AMF that starts again has no context, and nobody takes the ones it had */
    become_amf(AMF_B, true);
    amf_mbs_share_start();
    CHECK(num_shared_by(NULL) == 0);

    /* the MB-SMF has already created the session again in this AMF: the earlier context is of no use */
    become_amf(AMF_A, true);
    create_shared_context(a, areas[1], ref, sizeof(ref));
    become_amf(AMF_B, true);
    bc_request(1, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, areas[1]);
    bc_answer(a, BC_SETUP_RESPONSE);
    CHECK(num_shared_by(AMF_A) == 1 && num_shared_by(AMF_B) == 1);
    amf_namf_handle_mbs_broadcast_amf_lost(AMF_A);
    CHECK(ogs_list_count(&amf_self()->amf_mbs_context_list) == 1 && !amf_mbs_context_find_by_ref(ref));
    CHECK(num_shared_by(AMF_B) == 1 && num_amf_changes == 0);
    become_amf(AMF_B, true);
    amf_mbs_share_start();

    /* It is for a third AMF, if both of them had the session. This one knows the AMF set by another of its GUAMIs. */
    CHECK(num_shared_by(AMF_A) == 1 && num_shared_by(NULL) == 1);
    become_amf(AMF_C, true);
    num_bc_sent = 0;
    amf_self()->served_guami[1] = amf_self()->served_guami[0];
    amf_self()->served_guami[0].amf_id.set2 ^= 1;
    amf_self()->num_of_served_guami = 2;
    amf_namf_handle_mbs_broadcast_amf_lost(AMF_A);
    amf_self()->served_guami[0].amf_id = amf_id;
    amf_self()->num_of_served_guami = 1;
    CHECK(num_amf_changes == 1 && amf_mbs_context_find_by_ref(ref) && num_shared_by(AMF_C) == 1 && num_shared_by(NULL) == 1);

    /* The MB-SMF has the session in another AMF, where the NG-RAN nodes have it from: they are not told */
    mb_smf_answers_change(OGS_SBI_HTTP_STATUS_BAD_REQUEST, "RESOURCE_CONTEXT_NOT_FOUND");
    CHECK(!amf_mbs_context_find_by_ref(ref) && num_bc_sent == 0 && num_shared_by(NULL) == 0);

    CHECK(rmdir(directory) == 0);
    amf_self()->mbs_shared_contexts = NULL;
    cJSON_Delete(amf_change);
    amf_change = NULL;
    bc_recording = false;
    ogs_sbi_nf_instance_remove(instance);
    ogs_sbi_self()->nf_instance = earlier;
    amf_gnb_remove(a);
}

/* A ContextCreate with the Area Session IDs of two contexts, or for the session as a whole, replaces both */
static void test_context_create_replaces_every_context_with_its_areas(void)
{
    static const char *const areas[] = {
        BC_AREAS(BC_AREA_ITEM("1", "000001") "," BC_AREA_ITEM("2", "000001")), BC_AREA(BC_TAI("000001")),
    };
    amf_gnb_t *a = add_serving_gnb(0x100, 1001, 1), *b = add_serving_gnb(0x200, 1002, 2);
    int i;

    serve_tac_too(a, 2);
    for (i = 0; i < (int)OGS_ARRAY_SIZE(areas); i++) {
        bc_start();
        bc_request(0, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREAS(BC_AREA_ITEM("1", "000001")));
        bc_request(1, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREAS(BC_AREA_ITEM("2", "000002")));
        num_bc_sent = 0;
        bc_request(2, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, areas[i]);
        CHECK(bc_reply[0].status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR &&
                bc_reply[1].status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
        CHECK(num_bc_sent == 2 && bc_was_sent(a, NGAP_ProcedureCode_id_BroadcastSessionSetup) &&
                bc_was_sent(b, NGAP_ProcedureCode_id_BroadcastSessionRelease));
        CHECK(ogs_list_count(&amf_self()->amf_mbs_context_list) == 1);

        bc_answer(a, BC_SETUP_FAILURE);
        bc_answer(a, BC_MODIFICATION_FAILURE);
        CHECK(bc_reply[2].status == 0);
        bc_answer(a, BC_SETUP_RESPONSE);
        CHECK(bc_reply[2].status == OGS_SBI_HTTP_STATUS_CREATED);
        remove_broadcast_contexts();
    }

    bc_recording = false;
    amf_gnb_remove(a);
    amf_gnb_remove(b);
}

static void receive_release_required(amf_gnb_t *gnb)
{
    ogs_ngap_message_t pdu;
    NGAP_BroadcastSessionReleaseRequired_t *message = CALLOC(1, sizeof(*message));
    ogs_tmgi_t tmgi = make_tmgi("000001");

    memset(&pdu, 0, sizeof(pdu));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = CALLOC(1, sizeof(*pdu.choice.initiatingMessage));
    pdu.choice.initiatingMessage->procedureCode = NGAP_ProcedureCode_id_BroadcastSessionReleaseRequired;
    pdu.choice.initiatingMessage->criticality = NGAP_Criticality_reject;
    pdu.choice.initiatingMessage->value.present = NGAP_InitiatingMessage__value_PR_BroadcastSessionReleaseRequired;
    pdu.choice.initiatingMessage->value.choice.BroadcastSessionReleaseRequired = message;
    message->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_BroadcastSessionReleaseRequired);
    ogs_ngap_5gs_tmgi_to_ASN(&tmgi, &ADD_IE(BroadcastSessionReleaseRequired, MBS_SessionID, MBS_SessionID, reject)->tMGI);

    ngap_handle_broadcast_session_release_required(gnb, &pdu);
    ogs_ngap_free(&pdu);
}

/* TS 38.413 V19.4.0 clause 8.17.4.1: "The purpose of the Broadcast Session Release Required procedure is to trigger the AMF to
 * release the MBS session resources related to a previously established broadcast MBS session." The message has no
 * Area Session ID: the node is released once, and every MB-SMF is told. */
static void test_node_asks_for_the_release_of_every_context(void)
{
    amf_gnb_t *a = add_serving_gnb(0x100, 1001, 1), *b = add_serving_gnb(0x200, 1002, 2);

    serve_tac_too(a, 2);
    bc_start();
    bc_request(0, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREAS(BC_AREA_ITEM("1", "000001")));
    bc_request(1, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREAS(BC_AREA_ITEM("2", "000002")));
    bc_answer(a, BC_SETUP_RESPONSE);
    bc_answer(a, BC_MODIFICATION_RESPONSE);
    bc_answer(b, BC_SETUP_RESPONSE);

    num_bc_sent = num_bc_notified = 0;
    receive_release_required(a);
    CHECK(num_bc_sent == 1 && bc_was_sent(a, NGAP_ProcedureCode_id_BroadcastSessionRelease));
    bc_answer(a, BC_RELEASE_RESPONSE);
    CHECK(num_bc_notified == 2 && bc_notified[0].containers == 1 && bc_notified[1].containers == 1);
    /* only A had the first one */
    CHECK(bc_notified[0].released_ind && !bc_notified[1].released_ind);
    CHECK(!amf_mbs_context_find_by_ref(bc_reply[0].ref) && amf_mbs_context_find_by_ref(bc_reply[1].ref));

    /* A holds nothing now */
    num_bc_sent = 0;
    bc_request(2, OGS_SBI_HTTP_METHOD_DELETE, bc_reply[1].ref, NULL, NULL);
    CHECK(num_bc_sent == 1 && bc_was_sent(b, NGAP_ProcedureCode_id_BroadcastSessionRelease));

    bc_recording = false;
    remove_broadcast_contexts();
    amf_gnb_remove(a);
    amf_gnb_remove(b);
}

/* TS 38.413 V19.4.0 clause 8.18.1.3: "In case the shared NG-U transport cannot be setup successfully, the AMF shall respond with
 * the DISTRIBUTION SETUP FAILURE message to the NG-RAN node with an appropriate cause value." */
static void test_failed_setup_tells_the_node_why(void)
{
    ogs_tmgi_t t1 = make_tmgi("000001");
    amf_gnb_t *a = add_gnb(0x100, 1001);
    ogs_sbi_nf_instance_t *instance;
    char expected[128];
    int i;
    ogs_pkbuf_t *error_indication = NULL;

    instance = ogs_sbi_nf_instance_add();
    ogs_sbi_nf_instance_set_id(instance, (char *)"11111111-2222-3333-4444-555555555555");
    instance->nf_type = OpenAPI_nf_type_AMF;
    ogs_sbi_self()->nf_instance = instance;
    with_xacts = true;
    setup_area = 7;
    num_released = num_setup_responses = 0;

#define EXPECT_FAILURE(gROUP, cAUSE, mISSING, tRANSFER) do { \
        ogs_snprintf(expected, sizeof(expected), "area 7 group %d cause %ld missing %ld transfer %d", \
                gROUP, (long)(cAUSE), (long)(mISSING), tRANSFER); \
        CHECK(num_setup_failures == 1 && strcmp(last_failure, expected) == 0); \
        num_updated = num_setup_failures = 0; \
    } while (0)

    num_updated = num_setup_failures = 0;
    setup_lacks = LACKS_TRANSFER;
    receive_distribution_setup_request(a, &t1);
    CHECK(num_updated == 0);
    EXPECT_FAILURE(NGAP_Cause_PR_protocol, NGAP_CauseProtocol_abstract_syntax_error_reject,
            NGAP_ProtocolIE_ID_id_MBS_DistributionSetupRequestTransfer, 0);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_multicast_gnb_context_list));

    /* with no MBS Session ID there is no failure to send, but the ERROR INDICATION */
    setup_lacks = LACKS_SESSION;
    CHECK(!ogs_list_first(&a->sctp.write_queue));
    receive_distribution_setup_request(a, &t1);
    CHECK(num_updated == 0 && num_setup_failures == 0);
    error_indication = ogs_list_first(&a->sctp.write_queue);
    CHECK(error_indication && error_indication->data[1] == NGAP_ProcedureCode_id_ErrorIndication);
    setup_lacks = 0;

    receive_distribution_setup_request(a, &t1);
    receive_discovery_of_no_mb_smf(0);
    EXPECT_FAILURE(NGAP_Cause_PR_radioNetwork, NGAP_CauseRadioNetwork_unknown_MBS_Session_ID, 0, 0);

    for (i = 0; i < 4; i++) {
        static const char *const causes[] = { "UNKNOWN_TMGI", "UNKNOWN_MBS_SESSION", "UNKNOWN_MBS_SERVICE_AREA", NULL };

        answer_cause = causes[i];
        receive_distribution_setup_request(a, &t1);
        receive_context_update_answer(0, OGS_SBI_HTTP_STATUS_NOT_FOUND);
        if (i < 2)
            EXPECT_FAILURE(NGAP_Cause_PR_radioNetwork, NGAP_CauseRadioNetwork_unknown_MBS_Session_ID, 0, 0);
        else
            EXPECT_FAILURE(NGAP_Cause_PR_misc, NGAP_CauseMisc_unspecified, 0, 0);
    }
    answer_cause = NULL;

    /* the MBS Distribution Setup Unsuccessful Transfer of the MB-SMF goes on to the node */
    answer_type = OpenAPI_ngap_ie_type_MBS_DIS_SETUP_FAIL;
    receive_distribution_setup_request(a, &t1);
    receive_context_update_answer(0, OGS_SBI_HTTP_STATUS_OK);
    CHECK(num_updated == 1);
    EXPECT_FAILURE(NGAP_Cause_PR_transport, NGAP_CauseTransport_unspecified, 0, 4);
    answer_type = OpenAPI_ngap_ie_type_MBS_DIS_SETUP_RSP;
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_multicast_gnb_context_list));

    /* the MB-SMF accepts the setup and has nothing for the node: it is told that the AMF leaves, the node is answered once */
    receive_distribution_setup_request(a, &t1);
    receive_context_update_answer(0, OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(num_updated == 2 && strstr(updated_body[1], "\"leaveInd\":true"));
    receive_context_update_answer(1, OGS_SBI_HTTP_STATUS_NO_CONTENT);
    EXPECT_FAILURE(NGAP_Cause_PR_misc, NGAP_CauseMisc_unspecified, 0, 0);
    CHECK(num_released == 0 && num_setup_responses == 0);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_multicast_gnb_context_list));
#undef EXPECT_FAILURE

    setup_area = -1;
    with_xacts = false;
    amf_gnb_remove(a);
    ogs_sbi_nf_instance_remove(instance);
    ogs_sbi_self()->nf_instance = NULL;
}

/* TS 38.413 V19.4.0 clause 8.17.4.2: "Upon reception of the BROADCAST SESSION RELEASE REQUIRED message, the AMF shall realize that
 * the NG-RAN node is lacking adequate MBS session resources for a previously established broadcast MBS session and initiate the
 * release of the MBS session resources." Also when the context is in another AMF. */
static void test_node_asks_for_the_release_of_an_unknown_session(void)
{
    amf_gnb_t *a = add_serving_gnb(0x100, 1001, 1);

    bc_start();
    receive_release_required(a);
    CHECK(num_bc_sent == 1 && bc_was_sent(a, NGAP_ProcedureCode_id_BroadcastSessionRelease));
    bc_answer(a, BC_RELEASE_RESPONSE);
    CHECK(num_bc_sent == 1 && num_bc_notified == 0);

    bc_recording = false;
    amf_gnb_remove(a);
}

/* A node that leaves the area of one MB-SMF goes on with that of the other, and one that is lost while it does answers nothing */
static void test_node_leaves_one_of_the_contexts(void)
{
    amf_gnb_t *a = add_serving_gnb(0x100, 1001, 1), *b = add_serving_gnb(0x200, 1002, 3);
    amf_mbs_context_t *ctx;

    serve_tac_too(a, 2);
    bc_start();
    bc_request(0, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREAS(BC_AREA_ITEM("1", "000001")));
    bc_request(1, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREAS(BC_AREA_ITEM("2", "000002")));
    bc_answer(a, BC_SETUP_RESPONSE);
    bc_answer(a, BC_MODIFICATION_RESPONSE);

    num_bc_sent = 0;
    bc_request(2, OGS_SBI_HTTP_METHOD_POST, bc_reply[0].ref, OGS_SBI_RESOURCE_NAME_UPDATE,
            BC_AREAS(BC_AREA_ITEM("1", "000003")));
    CHECK(num_bc_sent == 1 && bc_was_sent_areas(b, NGAP_ProcedureCode_id_BroadcastSessionSetup, "1"));
    bc_answer(b, BC_SETUP_RESPONSE);
    CHECK(num_bc_sent == 2 && bc_was_sent_areas(a, NGAP_ProcedureCode_id_BroadcastSessionModification, "2"));

    num_bc_notified = 0;
    amf_namf_handle_mbs_broadcast_gnb_lost(a);
    CHECK(num_bc_notified == 0);
    ctx = amf_mbs_context_find_by_ref(bc_reply[0].ref);
    CHECK(ctx && ogs_list_empty(&amf_mbs_context_find_involved_gnb(ctx, a)->request_list));

    bc_recording = false;
    remove_broadcast_contexts();
    amf_gnb_remove(a);
    amf_gnb_remove(b);
}

static ogs_pkbuf_t *transport_transfer(int area_session_id)
{
    NGAP_BroadcastTransportRequestTransfer_t transfer;
    NGAP_MBS_SessionTNLInfoNGRANItem_t *item = CALLOC(1, sizeof(*item));
    ogs_tmgi_t tmgi = make_tmgi("000001");

    memset(&transfer, 0, sizeof(transfer));
    transfer.mBS_SessionID = CALLOC(1, sizeof(*transfer.mBS_SessionID));
    ogs_ngap_5gs_tmgi_to_ASN(&tmgi, &transfer.mBS_SessionID->tMGI);
    transfer.mBS_SessionTNLInfoNGRAN = CALLOC(1, sizeof(*transfer.mBS_SessionTNLInfoNGRAN));
    transfer.mBS_SessionTNLInfoNGRAN->present = NGAP_MBS_SessionTNLInfoNGRAN_PR_locationdependent;
    transfer.mBS_SessionTNLInfoNGRAN->choice.locationdependent =
        CALLOC(1, sizeof(*transfer.mBS_SessionTNLInfoNGRAN->choice.locationdependent));
    item->mBS_AreaSessionID = area_session_id;
    ASN_SEQUENCE_ADD(&transfer.mBS_SessionTNLInfoNGRAN->choice.locationdependent->list, item);
    return ogs_asn_encode(&asn_DEF_NGAP_BroadcastTransportRequestTransfer, &transfer);
}

/* The Broadcast Transport Request Transfer goes to the MB-SMF of its Area Session ID, and one of no MB-SMF is refused */
static void test_transport_request_goes_to_the_mb_smf_of_its_area(void)
{
    amf_gnb_t *a = add_serving_gnb(0x100, 1001, 1);
    ogs_tmgi_t tmgi = make_tmgi("000001");
    int area;

    bc_start();
    bc_request(0, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREAS(BC_AREA_ITEM("1", "000001")));
    bc_request(1, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREAS(BC_AREA_ITEM("2", "000001")));

    for (area = 3; area >= 1; area--) {
        ogs_pkbuf_t *transfer = transport_transfer(area);
        amf_mbs_area_item_t *item;

        CHECK(transfer != NULL);
        bc_transport_context = NULL;
        bc_recording = area != 3;       /* an answer of the AMF is not one of the messages that are recorded */
        amf_namf_handle_mbs_broadcast_transport_request(a, &tmgi, transfer->data, transfer->len);
        ogs_pkbuf_free(transfer);
        if (area == 3) {
            CHECK(!bc_transport_context && !ogs_list_empty(&a->sctp.write_queue));
            continue;
        }
        item = bc_transport_context ? ogs_list_first(&bc_transport_context->area_items) : NULL;
        CHECK(item && item->area_session_id == area);
    }

    bc_recording = false;
    remove_broadcast_contexts();
    amf_gnb_remove(a);
}

/* TS 23.247 V19.3.0 clause 7.3.2: "The AMF sends Namf_MBSBroadcast_ContextRelease response (TMGI) to the MB-SMF." It follows the
 * release in the NG-RAN: the late answer of a node to an earlier Setup, or its failure, does not end the ContextRelease. */
static void test_late_setup_response_is_not_the_answer_to_the_release(void)
{
    amf_gnb_t *a = add_serving_gnb(0x100, 1001, 1), *b = add_serving_gnb(0x200, 1002, 1);
    bc_answer_e late;

    for (late = BC_SETUP_RESPONSE; late <= BC_SETUP_FAILURE; late++) {
        bc_start();
        bc_request(0, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREA(BC_TAI("000001")));
        bc_answer(a, BC_SETUP_RESPONSE);
        CHECK(bc_reply[0].status == OGS_SBI_HTTP_STATUS_CREATED);

        num_bc_sent = 0;
        CHECK(bc_request(1, OGS_SBI_HTTP_METHOD_DELETE, bc_reply[0].ref, NULL, NULL) == 0);
        CHECK(num_bc_sent == 2 && bc_was_sent(b, NGAP_ProcedureCode_id_BroadcastSessionRelease));
        bc_answer(b, late);
        CHECK(bc_reply[1].status == 0 && num_bc_notified == 0);
        CHECK(ogs_list_count(&amf_self()->amf_mbs_context_list) == 1);
        bc_answer(b, BC_RELEASE_RESPONSE);
        CHECK(bc_reply[1].status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
        bc_answer(a, BC_RELEASE_RESPONSE);
        CHECK(ogs_list_empty(&amf_self()->amf_mbs_context_list));
    }

    bc_recording = false;
    amf_gnb_remove(a);
    amf_gnb_remove(b);
}

/* The answers of a node that is lost do not come: every operation that waits for one goes on, each as if the node had
 * refused its request (TS 29.518 V19.8.0 clauses 5.6.2.2 and 5.6.2.3 end when the AMF has the response of all NG-RANs) */
static void test_lost_node_completes_every_operation(void)
{
    amf_gnb_t *a = add_serving_gnb(0x100, 1001, 1), *b = add_serving_gnb(0x200, 1002, 1);

    bc_start();
    bc_request(0, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREA(BC_TAI("000001")));
    bc_answer(a, BC_SETUP_RESPONSE);
    bc_request(1, OGS_SBI_HTTP_METHOD_POST, bc_reply[0].ref, OGS_SBI_RESOURCE_NAME_UPDATE, "");
    bc_answer(a, BC_MODIFICATION_RESPONSE);
    CHECK(bc_reply[1].status == OGS_SBI_HTTP_STATUS_OK && !bc_reply[1].operation_status[0] && num_bc_notified == 0);

    amf_namf_handle_mbs_broadcast_gnb_lost(b);
    CHECK(num_bc_notified == 2);
    CHECK(bc_notified[0].operation_status == OpenAPI_operation_status_MBS_SESSION_START_COMPLETE);
    CHECK(bc_notified[1].operation_status == OpenAPI_operation_status_MBS_SESSION_UPDATE_COMPLETE);

    bc_recording = false;
    remove_broadcast_contexts();
    amf_gnb_remove(a);
    amf_gnb_remove(b);
}

/* The gNB ID finds the last association that took it, also when an earlier one goes or takes another ID */
static void test_gnb_id_finds_the_last_association(void)
{
    amf_gnb_t *a = add_gnb(0x100, 1001), *b = add_gnb(0x100, 1002), *c = add_gnb(0x100, 1003);

    CHECK(amf_gnb_set_gnb_id(a, 0x100, 22) == OGS_OK && amf_gnb_set_gnb_id(b, 0x100, 22) == OGS_OK);
    CHECK(amf_gnb_set_gnb_id(c, 0x100, 22) == OGS_OK);
    amf_gnb_remove(a);
    CHECK(amf_gnb_find_by_gnb_id(0x100) == c);
    CHECK(amf_gnb_set_gnb_id(b, 0x200, 22) == OGS_OK);
    CHECK(amf_gnb_find_by_gnb_id(0x100) == c && amf_gnb_find_by_gnb_id(0x200) == b);
    amf_gnb_remove(c);
    amf_gnb_remove(b);
    CHECK(!amf_gnb_find_by_gnb_id(0x100) && !amf_gnb_find_by_gnb_id(0x200));

    /* the first one with an ID changes its own */
    a = add_gnb(0x100, 1001);
    b = add_gnb(0x100, 1002);
    CHECK(amf_gnb_set_gnb_id(a, 0x100, 22) == OGS_OK && amf_gnb_set_gnb_id(b, 0x100, 22) == OGS_OK);
    CHECK(amf_gnb_set_gnb_id(a, 0x200, 22) == OGS_OK);
    CHECK(amf_gnb_find_by_gnb_id(0x100) == b && amf_gnb_find_by_gnb_id(0x200) == a);
    amf_gnb_remove(a);
    amf_gnb_remove(b);
    CHECK(!amf_gnb_find_by_gnb_id(0x100) && !amf_gnb_find_by_gnb_id(0x200));
}

/* TS 38.413 V19.4.0 clause 8.7.1.1: "This procedure erases any existing application level configuration data in the two
 * nodes, replaces it by the one received and clears AMF overload state information at the NG-RAN node." A gNB that connects
 * anew before the loss of its association is noticed: the old association goes first, then the session is restored. */
static void test_gnb_connects_anew_before_its_loss_is_noticed(void)
{
    amf_gnb_t *old = add_gnb(0x100, 1001), *other = add_gnb(0x200, 1002), *anew = NULL;
    ogs_sockaddr_t old_addr = *old->sctp.addr;
    amf_mbs_context_t *ctx;

    amf_self()->mbs_report_ng_ran_failure = true;
    amf_self()->mbs_restoration = AMF_MBS_RESTORATION_BY_AMF;
    bc_start();
    num_bc_events = 0;
    receive_ng_setup_request(old, 0x100, 1);
    receive_ng_setup_request(other, 0x200, 1);
    CHECK(old->state.ng_setup_success && other->state.ng_setup_success);
    bc_request(0, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREA(BC_TAI("000001")));
    bc_answer(old, BC_SETUP_RESPONSE);
    bc_answer(other, BC_SETUP_RESPONSE);

    anew = add_gnb(0x100, 1003);
    num_bc_sent = 0;
    receive_ng_setup_request(anew, 0x100, 1);
    CHECK(anew->state.ng_setup_success);
    CHECK(amf_gnb_find_by_addr(&old_addr) == NULL && ogs_list_count(&amf_self()->gnb_list) == 2);
    CHECK(amf_gnb_find_by_gnb_id(0x100) == anew && amf_gnb_find_by_gnb_id(0x200) == other);
    CHECK(num_bc_events == 1 && bc_events[0].gnb == old && bc_events[0].num_bc_sent == 0 &&
            bc_events[0].indication == OpenAPI_ngran_failure_indication_NG_RAN_FAILURE_WITHOUT_RESTART);
    CHECK(num_bc_sent == 1 && bc_was_sent(anew, NGAP_ProcedureCode_id_BroadcastSessionSetup));
    ctx = ogs_list_first(&amf_self()->amf_mbs_context_list);
    CHECK(ctx && ogs_list_count(&ctx->involved_gnb_list) == 2);

    bc_recording = false;
    amf_self()->mbs_report_ng_ran_failure = false;
    amf_self()->mbs_restoration = AMF_MBS_RESTORATION_NONE;
    remove_broadcast_contexts();
    amf_gnb_remove(anew);
    amf_gnb_remove(other);
}

/* TS 23.527 V19.5.0 clause 8.3.2.2: "This procedure can also be used in other scenarios where an existing MBS session
 * needs to be started in a new NG-RAN, e.g. an NG-RAN that is reconfigured by OAM to support a new TA that is part of the
 * MBS service area of an existing MBS session." */
static void test_gnb_that_adds_a_tracking_area_gets_the_session(void)
{
    amf_gnb_t *a = add_serving_gnb(0x100, 1001, 1), *b = add_serving_gnb(0x200, 1002, 2);

    bc_start();
    num_bc_events = 0;
    bc_request(0, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREA(BC_TAI("000002")));
    CHECK(num_bc_sent == 1 && bc_was_sent(b, NGAP_ProcedureCode_id_BroadcastSessionSetup));
    bc_answer(b, BC_SETUP_RESPONSE);

    /* a TA out of the service area; and one in it when nobody restores the sessions */
    num_bc_sent = 0;
    amf_self()->mbs_restoration = AMF_MBS_RESTORATION_BY_AMF;
    receive_ran_configuration_update(a, 3);
    amf_self()->mbs_restoration = AMF_MBS_RESTORATION_NONE;
    receive_ran_configuration_update(a, 2);
    CHECK(a->num_of_supported_ta_list == 2 && a->supported_ta_list[1].tac.v == 2);
    CHECK(num_bc_sent == 0 && num_bc_events == 0);

    amf_self()->mbs_restoration = AMF_MBS_RESTORATION_BY_MBSMF;
    receive_ran_configuration_update(a, 2);
    CHECK(num_bc_sent == 0 && num_bc_events == 1 && bc_events[0].gnb == a &&
            bc_events[0].indication == OpenAPI_ngran_failure_indication_NG_RAN_RESTART_OR_START);

    /* it gets the session once, and B, which has it, does not get it again */
    amf_self()->mbs_restoration = AMF_MBS_RESTORATION_BY_AMF;
    receive_ran_configuration_update(a, 2);
    CHECK(num_bc_sent == 1 && bc_was_sent(a, NGAP_ProcedureCode_id_BroadcastSessionSetup));
    bc_answer(a, BC_SETUP_RESPONSE);
    receive_ran_configuration_update(a, 2);
    receive_ran_configuration_update(b, 2);
    CHECK(num_bc_sent == 1 && num_bc_events == 1);

    bc_recording = false;
    amf_self()->mbs_restoration = AMF_MBS_RESTORATION_NONE;
    remove_broadcast_contexts();
    amf_gnb_remove(a);
    amf_gnb_remove(b);
}

/* TS 29.571 V19.8.0 clause 5.9.4.2: "Each character in the string shall take a value of "0" to "9", "a" to "f" or "A" to "F"".
 * The SMF writes the MBS Service ID with small letters, NGAP gives it with capital ones: the N2MessageTransfer goes to the node
 * that established the shared delivery, and the answer of the node is that of the transfer. */
static void test_multicast_session_whatever_the_case_of_the_service_id(void)
{
    ogs_tmgi_t of_ngap = make_tmgi("00001A"), of_the_smf = make_tmgi("00001a");
    amf_gnb_t *gnb = make_gnb(0x100);
    amf_mbs_multicast_gnb_context_t *ctx;
    OpenAPI_mbs_n2_message_transfer_req_data_t *request = n2_message_transfer_request("1", NULL);
    ogs_pkbuf_t *pdu = ogs_pkbuf_alloc(NULL, 8);

    ogs_assert(request && pdu);
    ogs_pkbuf_put_data(pdu, "\x01\x02\x03\x04", 4);
    amf_namf_mbs_comm_set_ngap_sender(record_sender);
    amf_namf_mbs_comm_set_transfer_responder(record_responder);
    ogs_list_add(&amf_self()->gnb_list, gnb);
    gnb->sctp.sock = ogs_calloc(1, sizeof(ogs_sock_t));
    gnb->sctp.sock->fd = INVALID_SOCKET;
    ctx = amf_mbs_multicast_gnb_context_create(&of_ngap, false, 0, gnb);
    ogs_assert(ctx);
    ctx->established = true;
    CHECK(amf_mbs_multicast_gnb_context_find(&of_the_smf, false, 0, gnb) == ctx);

    num_sent_to = 0;
    num_responses = 0;
    amf_namf_mbs_comm_transfer(21, request, &of_the_smf, pdu);
    CHECK(was_sent_to(gnb) && num_responses == 0);
    amf_namf_mbs_comm_ran_answered(gnb, &of_ngap, OpenAPI_mbs_ngap_ie_type_MBS_SES_ACT_REQ, NULL);
    CHECK(num_responses == 1 && response_stream[0] == 21 && response_status[0] == OGS_SBI_HTTP_STATUS_OK);

    while (!ogs_list_empty(&amf_self()->amf_mbs_comm_transfer_list))
        amf_mbs_comm_transfer_remove(ogs_list_first(&amf_self()->amf_mbs_comm_transfer_list));
    amf_mbs_multicast_gnb_context_remove(ctx);
    ogs_list_remove(&amf_self()->gnb_list, gnb);
    ogs_free(gnb->sctp.sock);
    ogs_free(gnb);
    ogs_pkbuf_free(pdu);
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);
    amf_namf_mbs_comm_set_ngap_sender(NULL);
    amf_namf_mbs_comm_set_transfer_responder(NULL);
}

/* TS 29.571 V19.8.0 clause 5.9.2: AreaSessionId is a Uint16. A value out of its range is refused, not taken for the one that
 * its 16 lower bits make. */
static void test_n2_message_transfer_refuses_an_area_session_id_out_of_range(void)
{
    static const struct { int area_session_id; int status; } cases[] = {
        { 65536 + 5, OGS_SBI_HTTP_STATUS_BAD_REQUEST },
        { -1, OGS_SBI_HTTP_STATUS_BAD_REQUEST },
        { 65535, OGS_SBI_HTTP_STATUS_NOT_FOUND },       /* taken: no node of the session is known */
    };
    int i;

    bc_start();
    for (i = 0; i < (int)OGS_ARRAY_SIZE(cases); i++) {
        ogs_sbi_message_t message;

        memset(&message, 0, sizeof(message));
        message.MbsN2MessageTransferReqData = n2_message_transfer_request("1", NULL);
        message.MbsN2MessageTransferReqData->n2_mbs_sm_info->ngap_ie_type = OpenAPI_mbs_ngap_ie_type_MBS_SES_UPD_REQ;
        message.MbsN2MessageTransferReqData->is_area_session_id = true;
        message.MbsN2MessageTransferReqData->area_session_id = cases[i].area_session_id;
        message.part[0].content_id = (char *)"c";
        message.part[0].pkbuf = ogs_pkbuf_alloc(NULL, 4);
        ogs_pkbuf_put_data(message.part[0].pkbuf, "\x01\x02\x03\x04", 4);
        message.num_of_part = 1;
        amf_namf_mbs_comm_handle_n2_message_transfer(bc_stream_of(i), &message);
        CHECK(bc_reply[i].status == cases[i].status);
        ogs_pkbuf_free(message.part[0].pkbuf);
        OpenAPI_mbs_n2_message_transfer_req_data_free(message.MbsN2MessageTransferReqData);
    }
    bc_recording = false;
}

/* The shutdown of the AMF removes every context, with what each holds. */
static void test_final_frees_contexts(void)
{
    ogs_tmgi_t t1 = make_tmgi("000001"), t2 = make_tmgi("000002");
    amf_gnb_t *gnb = make_gnb(0x100);
    amf_mbs_context_t *a = amf_mbs_context_create(&t1), *b = amf_mbs_context_create(&t2);

    CHECK(a && b);
    if (a && b) {
        fill(a, gnb);
        fill(b, gnb);
        CHECK(ogs_list_count(&amf_self()->amf_mbs_context_list) == 2);
    }
    ogs_free(gnb);

    amf_context_final();
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_context_list));
}

/* TS 29.518 V19.8.0 clause 6.5.3.3.4.2.1: "This {mbsContextRef} identifies the individual broadcast MBS session context to be
 * updated." The one that the MB-SMF has from before a restart of the AMF is not that of a session created after it. */
static void test_context_ref_of_before_a_restart(void)
{
    ogs_tmgi_t t1 = make_tmgi("000001"), t2 = make_tmgi("000002");
    amf_mbs_context_t *ctx;
    char ref[64];

    amf_context_init();
    ctx = amf_mbs_context_create(&t1);
    ogs_cpystrn(ref, ctx->mbs_context_ref, sizeof(ref));
    amf_context_final();

    amf_context_init();
    ctx = amf_mbs_context_create(&t2);
    CHECK(ctx && strcmp(ctx->mbs_context_ref, ref) != 0);
    bc_start();
    CHECK(bc_request(0, OGS_SBI_HTTP_METHOD_POST, ref, OGS_SBI_RESOURCE_NAME_UPDATE, "") == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK(bc_request(1, OGS_SBI_HTTP_METHOD_DELETE, ref, NULL, NULL) == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK(ogs_list_count(&amf_self()->amf_mbs_context_list) == 1);
    bc_recording = false;
    amf_context_final();
}

static void nf_status(const char *id, const char *type, const char *address, const char *recovery_time)
{
    char *text = ogs_msprintf("{\"event\":\"NF_PROFILE_CHANGED\",\"nfInstanceUri\":\"http://127.0.0.10:7777/nnrf-nfm/v1/nf-instances/%s\","
            "\"nfProfile\":{\"nfInstanceId\":\"%s\",\"nfType\":\"%s\",\"nfStatus\":\"REGISTERED\",\"recoveryTime\":\"%s\",\"ipv4Addresses\":"
            "[\"%s\"],\"nfServiceList\":{\"1\":{\"serviceInstanceId\":\"1\",\"serviceName\":\"nmbsmf-mbssession\",\"versions\":[{"
            "\"apiVersionInUri\":\"v1\",\"apiFullVersion\":\"1.0.0\"}],\"scheme\":\"http\",\"nfServiceStatus\":\"REGISTERED\","
            "\"ipEndPoints\":[{\"ipv4Address\":\"%s\",\"port\":9999}]}}}}", id, id, type, recovery_time, address, address);
    cJSON *json = cJSON_Parse(text);
    ogs_sbi_message_t message;

    bc_reply[7].status = 0;
    memset(&message, 0, sizeof(message));
    message.NotificationData = OpenAPI_notification_data_parseFromJSON(json);
    CHECK(message.NotificationData && ogs_nnrf_nfm_handle_nf_status_notify(bc_stream_of(7), &message));
    OpenAPI_notification_data_free(message.NotificationData);
    cJSON_Delete(json);
    ogs_free(text);
}

/* TS 23.527 V19.5.0 clause 6.2.3: “NF A may consider that all the resources created in the NF B before the NF B recovery time as
 * have been lost.” The notifications of the contexts are for 127.0.0.30:9999. */
static void test_restarted_mb_smf_leaves_no_session(void)
{
#define ID(digit) "00000000-cccc-41ed-8000-00000000000" digit
    amf_gnb_t *a = add_serving_gnb(0x100, 1001, 1);

    bc_start();
    bc_request(0, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREA(BC_TAI("000001")));
    bc_answer(a, BC_SETUP_RESPONSE);
    CHECK(bc_reply[0].status == OGS_SBI_HTTP_STATUS_CREATED);

    nf_status(ID("1"), "MB_SMF", "127.0.0.30", "2020-01-01T00:00:00Z");
    nf_status(ID("2"), "MB_SMF", "127.0.0.31", "2099-01-01T00:00:00Z");
    nf_status(ID("3"), "SMF", "127.0.0.30", "2099-01-01T00:00:00Z");
    CHECK(amf_mbs_context_find_by_ref(bc_reply[0].ref) && !bc_was_sent(a, NGAP_ProcedureCode_id_BroadcastSessionRelease));

    nf_status(ID("1"), "MB_SMF", "127.0.0.30", "2099-01-01T00:00:00Z");
    CHECK(!amf_mbs_context_find_by_ref(bc_reply[0].ref) && bc_was_sent(a, NGAP_ProcedureCode_id_BroadcastSessionRelease));

    bc_recording = false;
    remove_broadcast_contexts();
    ogs_sbi_nf_instance_remove(ogs_sbi_nf_instance_find((char *)ID("1")));
    ogs_sbi_nf_instance_remove(ogs_sbi_nf_instance_find((char *)ID("2")));
    ogs_sbi_nf_instance_remove(ogs_sbi_nf_instance_find((char *)ID("3")));
    amf_gnb_remove(a);
#undef ID
}

/* The MB-SMF restarts and the AMF fails: the one that takes the context, whenever it does, sees that the MB-SMF has lost the session. An
 * AMF that lost its contexts to another one has no say in them. */
static void test_restarted_mb_smf_and_the_shared_contexts(void)
{
#define MB_SMF_ID "00000000-cccc-41ed-8000-000000000004"
    amf_gnb_t *a = add_serving_gnb(0x100, 1001, 1);
    ogs_sbi_nf_instance_t *instance = ogs_sbi_nf_instance_add(), *earlier = ogs_sbi_self()->nf_instance;
    char directory[] = "amf-set-XXXXXX", ref[100], from[200], to[200];
    char *restart = NULL;

    CHECK(mkdtemp(directory) != NULL);
    ogs_sbi_nf_instance_set_id(instance, (char *)AMF_A);
    ogs_sbi_self()->nf_instance = instance;
    amf_self()->mbs_shared_contexts = directory;

    create_shared_context(a, BC_AREA(BC_TAI("000001")), ref, sizeof(ref));
    ogs_usleep(2000);
    restart = ogs_sbi_gmtime_string(ogs_time_now());
    ogs_usleep(2000);
    become_amf(AMF_B, true);
    amf_namf_handle_mbs_broadcast_amf_lost(AMF_A);
    CHECK(num_amf_changes == 1 && amf_mbs_context_find_by_ref(ref));
    num_bc_sent = 0;
    nf_status(MB_SMF_ID, "MB_SMF", "127.0.0.30", restart);
    CHECK(!amf_mbs_context_find_by_ref(ref) && bc_was_sent(a, NGAP_ProcedureCode_id_BroadcastSessionRelease));
    CHECK(num_shared_by(NULL) == 0);
    ogs_free(restart);

    become_amf(AMF_A, false);
    create_shared_context(a, BC_AREA(BC_TAI("000001")), ref, sizeof(ref));
    snprintf(from, sizeof(from), "%s/%s." AMF_A, directory, ref);
    snprintf(to, sizeof(to), "%s/%s." AMF_B, directory, ref);
    CHECK(rename(from, to) == 0);
    num_bc_sent = 0;
    nf_status(MB_SMF_ID, "MB_SMF", "127.0.0.30", "2099-01-01T00:00:00Z");
    CHECK(!amf_mbs_context_find_by_ref(ref) && num_bc_sent == 0 && num_shared_by(AMF_B) == 1);

    become_amf(AMF_B, false);
    amf_mbs_share_start();
    CHECK(rmdir(directory) == 0);
    amf_self()->mbs_shared_contexts = NULL;
    cJSON_Delete(amf_change);
    amf_change = NULL;
    ogs_free(amf_change_data);
    amf_change_data = NULL;
    bc_recording = false;
    ogs_sbi_nf_instance_remove(ogs_sbi_nf_instance_find((char *)MB_SMF_ID));
    ogs_sbi_nf_instance_remove(instance);
    ogs_sbi_self()->nf_instance = earlier;
    amf_gnb_remove(a);
#undef MB_SMF_ID
}

static bool is_guami(const cJSON *list, int i, const char *amf_id)
{
    const cJSON *guami = cJSON_GetArrayItem(list, i);

    return guami && !strcmp(ogs_sbi_json_get_string(guami, "amfId"), amf_id) &&
        !strcmp(ogs_sbi_json_get_string(ogs_sbi_json_get(guami, "plmnId"), "mnc"), "70");
}

/* TS 29.510 V19.8.0 clause 6.1.6.2.11: “The "backupInfoAmfFailure" attribute and "backupInfoAmfRemoval" attribute indicates the GUAMIs for
 * which the AMF can act as Backup, when the serving AMF has failed or under planned removal.” */
static void test_guamis_of_the_backup_are_registered(void)
{
    OpenAPI_nf_profile_t *profile = NULL;
    cJSON *json = NULL;
    const cJSON *info = NULL;
    ogs_sbi_nf_instance_t *instance = ogs_sbi_nf_instance_add();

    ogs_sbi_nf_instance_set_id(instance, (char *)"11111111-2222-3333-4444-555555555555");
    ogs_sbi_nf_instance_set_type(instance, OpenAPI_nf_type_AMF);
    ogs_sbi_self()->nf_instance = instance;
    ogs_sbi_nf_instance_build_default(instance);
    CHECK(amf_context_nf_info() == OGS_OK);
    profile = ogs_nnrf_nfm_build_nf_profile(instance, OpenAPI_service_name_NULL, NULL, false);
    json = OpenAPI_nf_profile_convertToJSON(profile);
    info = ogs_sbi_json_get(json, "amfInfo");
    CHECK(cJSON_GetArraySize(ogs_sbi_json_get(info, "backupInfoAmfFailure")) == 2 &&
            is_guami(ogs_sbi_json_get(info, "backupInfoAmfFailure"), 0, "020045") &&
            is_guami(ogs_sbi_json_get(info, "backupInfoAmfFailure"), 1, "020080"));
    CHECK(cJSON_GetArraySize(ogs_sbi_json_get(info, "backupInfoAmfRemoval")) == 1 &&
            is_guami(ogs_sbi_json_get(info, "backupInfoAmfRemoval"), 0, "020046"));
    cJSON_Delete(json);
    ogs_nnrf_nfm_free_nf_profile(profile);
    ogs_sbi_nf_instance_remove(instance);
    ogs_sbi_self()->nf_instance = NULL;
}

/* TS 29.500 V19.7.1 clause 5.2.9: “reject the request with a 400 Bad Request”, before the MBS context is looked for */
static void test_unsupported_query_parameter(void)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    ogs_fsm_t sm;
    amf_event_t e;

    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_DELETE);
    request->h.uri = ogs_strdup("/namf-mbs-bc/v1/mbs-contexts/no-such-ref");
    ogs_sbi_header_set(request->http.params, "a", "1");
    memset(&sm, 0, sizeof(sm));
    memset(&e, 0, sizeof(e));
    e.h.id = OGS_EVENT_SBI_SERVER;
    e.h.sbi.request = request;
    e.h.sbi.data = OGS_UINT_TO_POINTER(BC_FIRST_STREAM);

    bc_start();
    bc_stream_of(0);
    amf_state_operational(&sm, &e);
    CHECK(bc_reply[0].status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    bc_recording = false;
    ogs_sbi_request_free(request);
}

int main(void)
{
    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }

    test_removed_context_leaves_nothing();
    test_find_by_tmgi_ignores_the_case_of_the_service_id();
    test_notify_uri_is_replaced();
    test_multicast_context_update_carries_ran_node_id();
    test_multicast_release_removes_the_node();
    test_release_of_the_last_node_waits_for_the_mb_smf();
    test_release_during_the_setup_waits_for_the_mb_smf();
    test_mb_smf_is_that_of_the_session_and_the_area();
    test_the_transfers_of_the_node_go_to_the_mb_smf();
    test_lost_node_leaves_the_shared_delivery();
    test_shared_delivery_of_every_session_in_several_nodes();
    test_failed_setup_tells_the_node_why();
    test_distribution_setup_failure_ies();
    test_distribution_release_response_carries_the_area();
    test_n2_message_transfer_distribution();
    test_notify_of_a_failure_of_the_ran_node();
    test_n2_message_transfer_response_waits_for_the_ran();
    test_report_of_the_nodes_not_reached();
    test_method_not_taken_by_an_mbs_broadcast_resource();
    test_unsupported_query_parameter();
    test_context_create_is_answered_by_the_first_success();
    test_area_without_tai_list();
    test_late_setup_response_is_not_the_answer_to_the_update();
    test_context_update_is_answered_by_the_first_success();
    test_update_of_a_node_with_a_path_failure();
    test_refused_update_does_not_release_the_node_that_leaves();
    test_update_that_every_node_refuses_changes_nothing();
    test_request_is_answered_when_its_response_time_ends();
    test_repeated_context_create_takes_the_nodes_of_the_replaced_one();
    test_late_setup_response_is_not_the_answer_to_the_release();
    test_contexts_of_a_location_dependent_session();
    test_area_is_added_to_the_session_of_a_node();
    test_session_of_an_snpn();
    test_context_of_a_failed_amf_is_taken_over();
    test_another_amf_of_the_set_takes_the_contexts();
    test_context_create_replaces_every_context_with_its_areas();
    test_node_asks_for_the_release_of_every_context();
    test_node_asks_for_the_release_of_an_unknown_session();
    test_node_leaves_one_of_the_contexts();
    test_transport_request_goes_to_the_mb_smf_of_its_area();
    test_lost_node_completes_every_operation();
    test_multicast_session_whatever_the_case_of_the_service_id();
    test_n2_message_transfer_refuses_an_area_session_id_out_of_range();
    test_gnb_id_finds_the_last_association();
    test_gnb_connects_anew_before_its_loss_is_noticed();
    test_gnb_that_adds_a_tracking_area_gets_the_session();
    test_restarted_mb_smf_leaves_no_session();
    test_restarted_mb_smf_and_the_shared_contexts();
    test_guamis_of_the_backup_are_registered();
    test_final_frees_contexts();
    test_context_ref_of_before_a_restart();

    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-mbs-context: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
