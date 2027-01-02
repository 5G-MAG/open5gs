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
    "    ue: 1024\n"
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

/* TS 29.532 V19.3.0 table 6.2.6.2.5-1, ranNodeId: "This IE shall be included by the AMF. When present, it shall
 * indicate the RAN Node ID of the RAN having sent the N2 information." The node is the one of the entry, also after its
 * association ended (the entry holds the identity, not the association). */
static void test_5b567e6e5bc5_multicast_context_update_carries_ran_node_id(void)
{
    ogs_tmgi_t tmgi = make_tmgi("000001");
    amf_gnb_t *gnb = make_gnb(0x100);
    amf_mbs_multicast_gnb_context_t *ctx;
    ogs_sbi_nf_instance_t *instance;
    ogs_sbi_request_t *request;
    cJSON *json, *ran, *gnb_id;

    ogs_local_conf()->time.message.duration = ogs_time_from_sec(10);
    instance = ogs_sbi_nf_instance_add();
    ogs_sbi_nf_instance_set_id(instance, (char *)"11111111-2222-3333-4444-555555555555");
    ogs_sbi_self()->nf_instance = instance;

    ctx = amf_mbs_multicast_gnb_context_create(&tmgi, NULL, false, 0, gnb);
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
            /* TS 29.532 V19.3.0 table 6.2.6.2.5-1, requestedAction: "This IE shall be set by an SMF." */
            CHECK(json && !cJSON_GetObjectItemCaseSensitive(json, "requestedAction"));
            if (json) cJSON_Delete(json);
        }
        if (request) ogs_sbi_request_free(request);

        /* the same node connecting anew finds its entry again */
        CHECK(amf_mbs_multicast_gnb_context_create(&tmgi, NULL, false, 0, gnb) == ctx);
        amf_mbs_multicast_gnb_context_remove(ctx);
    }
    ogs_free(gnb);
    ogs_sbi_nf_instance_remove(instance);
    ogs_sbi_self()->nf_instance = NULL;
}

/* The NID of the MBS Session ID of the next DISTRIBUTION RELEASE REQUEST, NULL for none */
static const char *release_request_nid;

/* A DISTRIBUTION RELEASE REQUEST of the NG-RAN node \p gnb as the AMF receives it: encoded and decoded, then handed to the
 * handler of the NGAP state machine. The node has a socket that is not open, so what the AMF answers is dropped. */
static void receive_distribution_release_request_with_transfer(
        amf_gnb_t *gnb, const ogs_tmgi_t *tmgi, bool has_area, uint16_t area, bool has_transfer)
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
    ogs_ngap_mbs_session_id_to_ASN((ogs_tmgi_t *)tmgi, release_request_nid, session_id);

    if (has_area) {
        ie = ogs_calloc(1, sizeof(*ie));
        ASN_SEQUENCE_ADD(request->protocolIEs, ie);
        ie->id = NGAP_ProtocolIE_ID_id_MBS_AreaSessionID;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present = NGAP_DistributionReleaseRequestIEs__value_PR_MBS_AreaSessionID;
        ie->value.choice.MBS_AreaSessionID = ogs_calloc(1, sizeof(NGAP_MBS_AreaSessionID_t));
        *ie->value.choice.MBS_AreaSessionID = area;
    }

    if (has_transfer) {
        /* the MBS Distribution Release Request Transfer of the node, opaque to the AMF */
        static const uint8_t transfer[] = { 0x00, 0x01, 0x02, 0x03 };

        ie = ogs_calloc(1, sizeof(*ie));
        ASN_SEQUENCE_ADD(request->protocolIEs, ie);
        ie->id = NGAP_ProtocolIE_ID_id_MBS_DistributionReleaseRequestTransfer;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present =
            NGAP_DistributionReleaseRequestIEs__value_PR_OCTET_STRING_CONTAINING_MBS_DistributionReleaseRequestTransfer_;
        ogs_asn_buffer_to_OCTET_STRING((void *)transfer, sizeof(transfer),
                &ie->value.choice.OCTET_STRING_CONTAINING_MBS_DistributionReleaseRequestTransfer_);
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

static void receive_distribution_release_request(
        amf_gnb_t *gnb, const ogs_tmgi_t *tmgi, bool has_area, uint16_t area)
{
    receive_distribution_release_request_with_transfer(gnb, tmgi, has_area, area, false);
}

/* TS 23.247 V19.3.0 clause 7.2.2.4 step 6: "The AMF removes the information of the RAN node from the context of the multicast
 * MBS session (or location dependent part of the multicast MBS session if an Area Session ID was received)." The entry is
 * found by the node and the session (and area), not by the association. */
static void test_c42b662810b6_multicast_release_removes_the_node(void)
{
    ogs_tmgi_t t1 = make_tmgi("000001"), t2 = make_tmgi("000002");
    amf_gnb_t *a = make_gnb(0x100), *b = make_gnb(0x200);
    amf_mbs_multicast_gnb_context_t *a1, *b1, *a1_area, *a2;

    a1 = amf_mbs_multicast_gnb_context_create(&t1, NULL, false, 0, a);
    b1 = amf_mbs_multicast_gnb_context_create(&t1, NULL, false, 0, b);
    a1_area = amf_mbs_multicast_gnb_context_create(&t1, NULL, true, 5, a);
    a2 = amf_mbs_multicast_gnb_context_create(&t2, NULL, false, 0, a);
    CHECK(a1 && b1 && a1_area && a2 && ogs_list_count(&amf_self()->amf_mbs_multicast_gnb_context_list) == 4);
    CHECK(a1 != b1 && a1 != a1_area && a1 != a2);

    /* the node connects anew: another association, the same node; its DISTRIBUTION RELEASE REQUEST is the entry point */
    a->id = 77;
    a->sctp.sock = ogs_calloc(1, sizeof(ogs_sock_t));
    a->sctp.sock->fd = INVALID_SOCKET;
    b->sctp.sock = ogs_calloc(1, sizeof(ogs_sock_t));
    b->sctp.sock->fd = INVALID_SOCKET;

    receive_distribution_release_request(a, &t1, false, 0);
    CHECK(ogs_list_count(&amf_self()->amf_mbs_multicast_gnb_context_list) == 3);
    CHECK(amf_mbs_multicast_gnb_context_find(&t1, NULL, false, 0, a) == NULL);
    /* the same node for the same session has no entry any more; the other node, area and session keep theirs */
    CHECK(!amf_mbs_multicast_gnb_context_release(&t1, NULL, false, 0, a));
    CHECK(amf_mbs_multicast_gnb_context_find(&t1, NULL, false, 0, b) == b1);
    CHECK(amf_mbs_multicast_gnb_context_find(&t1, NULL, true, 5, a) == a1_area);
    CHECK(amf_mbs_multicast_gnb_context_find(&t2, NULL, false, 0, a) == a2);

    /* a release for another area of the session releases nothing */
    receive_distribution_release_request(a, &t1, true, 6);
    CHECK(ogs_list_count(&amf_self()->amf_mbs_multicast_gnb_context_list) == 3);
    receive_distribution_release_request(a, &t1, true, 5);
    CHECK(ogs_list_count(&amf_self()->amf_mbs_multicast_gnb_context_list) == 2);
    receive_distribution_release_request(b, &t1, false, 0);
    receive_distribution_release_request(a, &t2, false, 0);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_multicast_gnb_context_list));

    ogs_free(a->sctp.sock);
    ogs_free(b->sctp.sock);
    ogs_free(a);
    ogs_free(b);
}

/* What the AMF sent for the shared delivery of a multicast session: the ContextUpdate requests to the MB-SMF (caught by
 * wrapping their sending, ld --wrap) and the answers to the nodes */
static amf_mbs_multicast_gnb_context_t *updated[4];
static int num_updated;
static amf_gnb_t *released_to[8];
static int released_area[8];        /* the MBS Area Session ID of each answer, -1 without one */
static int num_released;
static char released_nid[8][16];    /* the NID of each answer, empty without one */
static int num_setup_failures;

int __wrap_amf_mbs_multicast_gnb_context_sbi_discover_and_send(
        OpenAPI_service_name_e service_name, ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(void *context, void *data), amf_mbs_multicast_gnb_context_t *mc_ctx, void *data);
int __wrap_ngap_send_distribution_release_response(
        amf_gnb_t *gnb, ogs_tmgi_t *tmgi, const char *nid, bool has_area_session_id, uint16_t area_session_id);
int __wrap_ngap_send_distribution_setup_failure(amf_gnb_t *gnb, ogs_tmgi_t *tmgi, const char *nid, NGAP_Cause_PR group, long cause);

int __wrap_amf_mbs_multicast_gnb_context_sbi_discover_and_send(
        OpenAPI_service_name_e service_name, ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(void *context, void *data), amf_mbs_multicast_gnb_context_t *mc_ctx, void *data)
{
    CHECK(service_name == OpenAPI_service_name_nmbsmf_mbssession);
    CHECK(build == amf_nmbsmf_mbs_session_build_context_update);
    if (num_updated < (int)OGS_ARRAY_SIZE(updated))
        updated[num_updated++] = mc_ctx;
    return OGS_OK;
}

int __wrap_ngap_send_distribution_release_response(
        amf_gnb_t *gnb, ogs_tmgi_t *tmgi, const char *nid, bool has_area_session_id, uint16_t area_session_id)
{
    if (num_released < (int)OGS_ARRAY_SIZE(released_to)) {
        snprintf(released_nid[num_released], sizeof(released_nid[0]), "%s", nid ? nid : "");
        released_area[num_released] = has_area_session_id ? area_session_id : -1;
        released_to[num_released++] = gnb;
    }
    return OGS_OK;
}

int __wrap_ngap_send_distribution_setup_failure(amf_gnb_t *gnb, ogs_tmgi_t *tmgi, const char *nid, NGAP_Cause_PR group, long cause)
{
    num_setup_failures++;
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
static void test_8a34310b7ca7_c42b662810b6_release_of_the_last_node_waits_for_the_mb_smf(void)
{
    ogs_tmgi_t t1 = make_tmgi("000001");
    amf_gnb_t *a = add_gnb(0x100, 1001), *b = add_gnb(0x200, 1002);
    amf_mbs_multicast_gnb_context_t *ctx, *next;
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

    ctx = amf_mbs_multicast_gnb_context_create(&t1, NULL, false, 0, a);
    ctx->established = true;
    a1 = ctx->id;
    ctx = amf_mbs_multicast_gnb_context_create(&t1, NULL, true, 5, a);
    ctx->established = true;
    a1_area = ctx->id;
    ctx = amf_mbs_multicast_gnb_context_create(&t1, NULL, false, 0, b);
    ctx->established = true;

    /* another node of the AMF still serves the session: the node is answered at once, the MB-SMF is not told */
    receive_distribution_release_request(b, &t1, false, 0);
    CHECK(num_updated == 0);
    CHECK(num_released == 1 && released_to[0] == b && released_area[0] == -1);
    CHECK(amf_mbs_multicast_gnb_context_find(&t1, NULL, false, 0, b) == NULL);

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
    CHECK(amf_mbs_multicast_gnb_context_create(&t1, NULL, false, 0, a) == NULL);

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

    /* a node whose setup is under way is answered at once, as before */
    ctx = amf_mbs_multicast_gnb_context_create(&t1, NULL, false, 0, b);
    CHECK(ctx != NULL);
    receive_distribution_release_request(b, &t1, false, 0);
    CHECK(num_updated == 2);
    CHECK(num_released == 4 && released_to[3] == b && released_area[3] == -1);
    /* and with its area, which goes back in the answer */
    ctx = amf_mbs_multicast_gnb_context_create(&t1, NULL, true, 7, b);
    CHECK(ctx != NULL);
    receive_distribution_release_request(b, &t1, true, 7);
    CHECK(num_updated == 2);
    CHECK(num_released == 5 && released_area[4] == 7);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_multicast_gnb_context_list));

    ogs_list_for_each_safe(&amf_self()->amf_mbs_multicast_gnb_context_list, next, ctx)
        amf_mbs_multicast_gnb_context_remove(ctx);
    amf_gnb_remove(a);
    amf_gnb_remove(b);
    ogs_sbi_nf_instance_remove(instance);
    ogs_sbi_self()->nf_instance = NULL;
}

/* The ContextUpdate as the MB-SMF receives it: the JSON and the part n2MbsSmInfo refers to (ogs_sbi_parse_request()) */
static int parse_context_update(ogs_sbi_message_t *parsed, ogs_sbi_request_t *request)
{
    request->h.uri = ogs_strdup("/" OGS_SBI_SERVICE_NAME_NMBSMF_MBS_SESSION "/v1/mbs-sessions/contexts/update");
    memset(parsed, 0, sizeof(*parsed));
    return ogs_sbi_parse_request(parsed, request);
}

/* The AMF relays the MBS Distribution Release Request Transfer as received, and sets no requestedAction, which TS 29.532
 * V19.3.0 table 6.2.6.2.5-1 leaves to the SMF: "This IE shall be set by an SMF." */
static void check_release_container(const OpenAPI_nmbsmf_context_update_req_data_t *data, const ogs_sbi_message_t *parsed)
{
    static const uint8_t sent[] = { 0x00, 0x01, 0x02, 0x03 };

    CHECK(data != NULL);
    if (!data)
        return;
    CHECK(data->requested_action == OpenAPI_context_update_action_NULL);
    CHECK(data->ran_node_id != NULL);
    CHECK(data->n2_mbs_sm_info != NULL);
    if (data->n2_mbs_sm_info)
        CHECK(data->n2_mbs_sm_info->ngap_ie_type == OpenAPI_ngap_ie_type_MBS_DIS_REL_REQ);
    CHECK(parsed->num_of_part == 1);
    CHECK(parsed->part[0].pkbuf && parsed->part[0].pkbuf->len == sizeof(sent) &&
            memcmp(parsed->part[0].pkbuf->data, sent, sizeof(sent)) == 0);
}

/* Step 3, TS 23.247 V19.3.0 clause 7.2.2.4: "If the N2 SM information is received or it is the last RAN node controlled by
 * the AMF serving the multicast MBS session, the AMF invokes Nmbsmf_MBSSession_ContextUpdate request". The container of
 * the node goes to the MB-SMF whether or not the node is the last one (TS 29.532 V19.3.0 clause 5.3.2.5.1), the leave
 * indication only when it is. */
static void test_release_relays_the_container_of_the_node(void)
{
    ogs_tmgi_t t1 = make_tmgi("000001");
    amf_gnb_t *a = add_gnb(0x100, 1001), *b = add_gnb(0x200, 1002);
    amf_mbs_multicast_gnb_context_t *ctx, *next;
    ogs_pool_id_t a1, b1;
    ogs_sbi_nf_instance_t *instance;
    ogs_sbi_request_t *request;
    ogs_sbi_message_t answer, parsed;

    instance = ogs_sbi_nf_instance_add();
    ogs_sbi_nf_instance_set_id(instance, (char *)"11111111-2222-3333-4444-555555555555");
    instance->nf_type = OpenAPI_nf_type_AMF;
    ogs_sbi_self()->nf_instance = instance;
    num_updated = num_released = num_setup_failures = 0;

    ctx = amf_mbs_multicast_gnb_context_create(&t1, NULL, false, 0, a);
    ctx->established = true;
    a1 = ctx->id;
    ctx = amf_mbs_multicast_gnb_context_create(&t1, NULL, false, 0, b);
    ctx->established = true;
    b1 = ctx->id;

    /* the node is not the last one and sent its container: the MB-SMF gets the container and no leave indication, and
     * the node is answered after the MB-SMF, steps 5 to 7 */
    receive_distribution_release_request_with_transfer(b, &t1, false, 0, true);
    ctx = amf_mbs_multicast_gnb_context_find_by_id(b1);
    CHECK(num_updated == 1 && ctx && updated[0] == ctx);
    CHECK(num_released == 0);
    if (ctx) {
        request = amf_nmbsmf_mbs_session_build_context_update(ctx, NULL);
        CHECK(request != NULL);
        if (request) {
            CHECK(parse_context_update(&parsed, request) == OGS_OK);
            CHECK(parsed.NmbsmfContextUpdateReqData && !parsed.NmbsmfContextUpdateReqData->is_leave_ind);
            check_release_container(parsed.NmbsmfContextUpdateReqData, &parsed);
            ogs_sbi_message_free(&parsed);
            ogs_sbi_request_free(request);
        }
    }

    /* a repeated release before the answer starts nothing */
    receive_distribution_release_request_with_transfer(b, &t1, false, 0, true);
    CHECK(num_updated == 1 && num_released == 0);

    memset(&answer, 0, sizeof(answer));
    answer.res_status = OGS_SBI_HTTP_STATUS_NO_CONTENT;
    ctx = amf_mbs_multicast_gnb_context_find_by_id(b1);
    if (ctx)
        amf_nmbsmf_mbs_session_handle_context_update(ctx, &answer);
    CHECK(amf_mbs_multicast_gnb_context_find_by_id(b1) == NULL);
    CHECK(num_released == 1 && released_to[0] == b && released_area[0] == -1);
    CHECK(amf_mbs_multicast_gnb_context_find_by_id(a1) != NULL);

    /* the last node with its container: both go in one request */
    receive_distribution_release_request_with_transfer(a, &t1, false, 0, true);
    ctx = amf_mbs_multicast_gnb_context_find_by_id(a1);
    CHECK(num_updated == 2 && ctx && updated[1] == ctx);
    CHECK(num_released == 1);
    if (ctx) {
        request = amf_nmbsmf_mbs_session_build_context_update(ctx, NULL);
        CHECK(request != NULL);
        if (request) {
            CHECK(parse_context_update(&parsed, request) == OGS_OK);
            CHECK(parsed.NmbsmfContextUpdateReqData && parsed.NmbsmfContextUpdateReqData->is_leave_ind &&
                    parsed.NmbsmfContextUpdateReqData->leave_ind);
            check_release_container(parsed.NmbsmfContextUpdateReqData, &parsed);
            ogs_sbi_message_free(&parsed);
            ogs_sbi_request_free(request);
        }
        amf_nmbsmf_mbs_session_handle_context_update(ctx, &answer);
    }
    CHECK(amf_mbs_multicast_gnb_context_find_by_id(a1) == NULL);
    CHECK(num_released == 2 && released_to[1] == a);
    CHECK(num_setup_failures == 0);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_multicast_gnb_context_list));

    ogs_list_for_each_safe(&amf_self()->amf_mbs_multicast_gnb_context_list, next, ctx)
        amf_mbs_multicast_gnb_context_remove(ctx);
    amf_gnb_remove(a);
    amf_gnb_remove(b);
    ogs_sbi_nf_instance_remove(instance);
    ogs_sbi_self()->nf_instance = NULL;
}

/* An MBS session in an SNPN is identified by the TMGI and the NID: the entries of the nodes are kept apart by it, and the same TMGI
 * without a NID, or with another one, is another session.
 *
 * TS 29.571 V19.8.0 clause 5.9.4.1: “Network Identity used together with the TMGI to identify an MBS session in an SNPN”
 */
static void test_0489ebda6ff7_the_nid_is_part_of_the_identity_of_a_multicast_mbs_session(void)
{
    ogs_tmgi_t t1 = make_tmgi("000001");
    amf_gnb_t *a = make_gnb(0x100), *b = make_gnb(0x200);
    amf_mbs_multicast_gnb_context_t *plain, *nid1, *nid2, *nid1_b;

    plain = amf_mbs_multicast_gnb_context_create(&t1, NULL, false, 0, a);
    nid1 = amf_mbs_multicast_gnb_context_create(&t1, "00000000001", false, 0, a);
    nid2 = amf_mbs_multicast_gnb_context_create(&t1, "0000000000A", false, 0, a);
    CHECK(plain && nid1 && nid2 && plain != nid1 && plain != nid2 && nid1 != nid2);
    CHECK(ogs_list_count(&amf_self()->amf_mbs_multicast_gnb_context_list) == 3);
    CHECK(plain && plain->nid == NULL);
    CHECK(nid1 && nid1->nid && strcmp(nid1->nid, "00000000001") == 0);

    /* each is found by its own identity; the digits of a NID are the same in either case; another NID has no entry */
    CHECK(amf_mbs_multicast_gnb_context_find(&t1, NULL, false, 0, a) == plain);
    CHECK(amf_mbs_multicast_gnb_context_find(&t1, "00000000001", false, 0, a) == nid1);
    CHECK(amf_mbs_multicast_gnb_context_find(&t1, "0000000000a", false, 0, a) == nid2);
    CHECK(amf_mbs_multicast_gnb_context_find(&t1, "00000000002", false, 0, a) == NULL);
    CHECK(amf_mbs_multicast_gnb_context_create(&t1, "0000000000a", false, 0, a) == nid2);
    CHECK(ogs_list_count(&amf_self()->amf_mbs_multicast_gnb_context_list) == 3);

    /* the node that is the last one of the AMF for a session is judged among the entries of that session only */
    nid1_b = amf_mbs_multicast_gnb_context_create(&t1, "00000000001", false, 0, b);
    CHECK(nid1_b && !amf_mbs_multicast_gnb_context_is_last(nid1) && !amf_mbs_multicast_gnb_context_is_last(nid1_b));
    CHECK(amf_mbs_multicast_gnb_context_release(&t1, "00000000001", false, 0, b));
    CHECK(amf_mbs_multicast_gnb_context_is_last(nid1));
    CHECK(amf_mbs_multicast_gnb_context_is_last(plain));

    /* a release names the NID too */
    CHECK(!amf_mbs_multicast_gnb_context_release(&t1, "00000000002", false, 0, a));
    CHECK(amf_mbs_multicast_gnb_context_release(&t1, "00000000001", false, 0, a));
    CHECK(amf_mbs_multicast_gnb_context_find(&t1, NULL, false, 0, a) == plain);
    CHECK(amf_mbs_multicast_gnb_context_find(&t1, "0000000000A", false, 0, a) == nid2);
    CHECK(amf_mbs_multicast_gnb_context_release(&t1, NULL, false, 0, a));
    CHECK(amf_mbs_multicast_gnb_context_release(&t1, "0000000000A", false, 0, a));
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_multicast_gnb_context_list));

    ogs_free(a);
    ogs_free(b);
}

/* The DISTRIBUTION RELEASE REQUEST of a node names the NID with the TMGI: it releases the entry of that session only, and the
 * answer carries the NID of the request.
 *
 * TS 29.571 V19.8.0 clause 5.9.4.1: “Network Identity used together with the TMGI to identify an MBS session in an SNPN”
 */
static void test_0489ebda6ff7_the_release_request_of_a_session_in_an_snpn_releases_that_session_only(void)
{
    ogs_tmgi_t t1 = make_tmgi("000001");
    amf_gnb_t *a = make_gnb(0x100);
    amf_mbs_multicast_gnb_context_t *plain, *nid1;

    plain = amf_mbs_multicast_gnb_context_create(&t1, NULL, false, 0, a);
    nid1 = amf_mbs_multicast_gnb_context_create(&t1, "00000000001", false, 0, a);
    CHECK(plain && nid1 && ogs_list_count(&amf_self()->amf_mbs_multicast_gnb_context_list) == 2);
    a->sctp.sock = ogs_calloc(1, sizeof(ogs_sock_t));
    a->sctp.sock->fd = INVALID_SOCKET;
    num_released = 0;

    /* the release of the session with the NID leaves the session without it */
    release_request_nid = "00000000001";
    receive_distribution_release_request(a, &t1, false, 0);
    release_request_nid = NULL;
    CHECK(ogs_list_count(&amf_self()->amf_mbs_multicast_gnb_context_list) == 1);
    CHECK(amf_mbs_multicast_gnb_context_find(&t1, NULL, false, 0, a) == plain);
    CHECK(amf_mbs_multicast_gnb_context_find(&t1, "00000000001", false, 0, a) == NULL);
    CHECK(num_released == 1 && strcmp(released_nid[0], "00000000001") == 0);

    /* a release for another NID releases nothing, and is answered all the same */
    release_request_nid = "00000000002";
    receive_distribution_release_request(a, &t1, false, 0);
    release_request_nid = NULL;
    CHECK(ogs_list_count(&amf_self()->amf_mbs_multicast_gnb_context_list) == 1);
    CHECK(num_released == 2 && strcmp(released_nid[1], "00000000002") == 0);

    receive_distribution_release_request(a, &t1, false, 0);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_multicast_gnb_context_list));
    CHECK(num_released == 3 && released_nid[2][0] == '\0');

    ogs_free(a->sctp.sock);
    ogs_free(a);
}

/* The NID of the MBS Session ID, as the NG-RAN node reads it from an NGAP message of the AMF for a multicast MBS session */
static char *nid_of_session_id(NGAP_MBS_SessionID_t *session_id)
{
    return session_id ? ogs_ngap_ASN_to_mbs_session_nid(session_id) : NULL;
}

/* The MBS Session ID of an NGAP message that the AMF built, decoded: the NID that it carries (NULL for none) */
static char *nid_in_message(ogs_pkbuf_t *pkbuf, bool *found)
{
    ogs_ngap_message_t decoded;
    char *nid = NULL;
    int i;

    *found = false;
    memset(&decoded, 0, sizeof(decoded));
    CHECK(pkbuf != NULL);
    if (!pkbuf)
        return NULL;
    CHECK(ogs_ngap_decode(&decoded, pkbuf) == OGS_OK);
    ogs_pkbuf_free(pkbuf);

    if (decoded.present == NGAP_NGAP_PDU_PR_successfulOutcome &&
            decoded.choice.successfulOutcome->value.present == NGAP_SuccessfulOutcome__value_PR_DistributionReleaseResponse) {
        NGAP_DistributionReleaseResponse_t *m = decoded.choice.successfulOutcome->value.choice.DistributionReleaseResponse;

        for (i = 0; m && i < OGS_ASN_LIST_COUNT(m->protocolIEs); i++) {
            NGAP_DistributionReleaseResponseIEs_t *ie = OGS_ASN_LIST_GET(m->protocolIEs, i);

            if (ie->value.present == NGAP_DistributionReleaseResponseIEs__value_PR_MBS_SessionID) {
                *found = true;
                nid = nid_of_session_id(ie->value.choice.MBS_SessionID);
            }
        }
    } else if (decoded.present == NGAP_NGAP_PDU_PR_unsuccessfulOutcome &&
            decoded.choice.unsuccessfulOutcome->value.present == NGAP_UnsuccessfulOutcome__value_PR_DistributionSetupFailure) {
        NGAP_DistributionSetupFailure_t *m = decoded.choice.unsuccessfulOutcome->value.choice.DistributionSetupFailure;

        for (i = 0; m && i < OGS_ASN_LIST_COUNT(m->protocolIEs); i++) {
            NGAP_DistributionSetupFailureIEs_t *ie = OGS_ASN_LIST_GET(m->protocolIEs, i);

            if (ie->value.present == NGAP_DistributionSetupFailureIEs__value_PR_MBS_SessionID) {
                *found = true;
                nid = nid_of_session_id(ie->value.choice.MBS_SessionID);
            }
        }
    } else if (decoded.present == NGAP_NGAP_PDU_PR_initiatingMessage &&
            decoded.choice.initiatingMessage->value.present ==
            NGAP_InitiatingMessage__value_PR_MulticastSessionActivationRequest) {
        NGAP_MulticastSessionActivationRequest_t *m =
            decoded.choice.initiatingMessage->value.choice.MulticastSessionActivationRequest;

        for (i = 0; m && i < OGS_ASN_LIST_COUNT(m->protocolIEs); i++) {
            NGAP_MulticastSessionActivationRequestIEs_t *ie = OGS_ASN_LIST_GET(m->protocolIEs, i);

            if (ie->value.present == NGAP_MulticastSessionActivationRequestIEs__value_PR_MBS_SessionID) {
                *found = true;
                nid = nid_of_session_id(ie->value.choice.MBS_SessionID);
            }
        }
    }
    ogs_ngap_free(&decoded);
    return nid;
}

/* The NGAP messages that the AMF builds for a multicast MBS session of an SNPN carry the NID in the MBS Session ID, and those of a
 * session without one carry none.
 *
 * TS 29.571 V19.8.0 clause 5.9.4.1: “Network Identity used together with the TMGI to identify an MBS session in an SNPN”
 */
static void test_0489ebda6ff7_the_ngap_messages_of_a_multicast_session_carry_its_nid(void)
{
    ogs_tmgi_t t1 = make_tmgi("000001");
    static const uint8_t transfer[] = { 0x00, 0x01, 0x02, 0x03 };
    bool found;
    char *nid;
    ogs_pkbuf_t *container;

    nid = nid_in_message(ngap_build_distribution_release_response(&t1, "00000000001", false, 0), &found);
    CHECK(found && nid && strcasecmp(nid, "00000000001") == 0);
    if (nid) ogs_free(nid);
    nid = nid_in_message(ngap_build_distribution_release_response(&t1, NULL, false, 0), &found);
    CHECK(found && nid == NULL);

    nid = nid_in_message(ngap_build_distribution_setup_failure(&t1, "0000000000A", NGAP_Cause_PR_misc,
                NGAP_CauseMisc_unspecified), &found);
    CHECK(found && nid && strcasecmp(nid, "0000000000A") == 0);
    if (nid) ogs_free(nid);
    nid = nid_in_message(ngap_build_distribution_setup_failure(&t1, NULL, NGAP_Cause_PR_misc,
                NGAP_CauseMisc_unspecified), &found);
    CHECK(found && nid == NULL);

    container = ogs_pkbuf_alloc(NULL, 16);
    ogs_pkbuf_put_data(container, transfer, sizeof(transfer));
    nid = nid_in_message(ngap_build_multicast_session_activation_request(&t1, "00000000001", container), &found);
    CHECK(found && nid && strcasecmp(nid, "00000000001") == 0);
    if (nid) ogs_free(nid);
    nid = nid_in_message(ngap_build_multicast_session_activation_request(&t1, NULL, container), &found);
    CHECK(found && nid == NULL);
    ogs_pkbuf_free(container);
}

/* The Notify request of a failure of an NG-RAN node names the MBS session as the request did, with its NID.
 *
 * TS 29.571 V19.8.0 clause 5.9.4.1: “Network Identity used together with the TMGI to identify an MBS session in an SNPN”
 */
static void test_0489ebda6ff7_the_notify_request_of_a_session_in_an_snpn_carries_its_nid(void)
{
    ogs_tmgi_t t1 = make_tmgi("000001");
    OpenAPI_list_t *failures = OpenAPI_list_create();
    ogs_sbi_request_t *request;

    request = amf_namf_build_mbs_comm_notify_failures(&t1, "00000000001", false, 0, "http://127.0.0.31:8888/n", NULL, failures);
    CHECK(request && request->http.content && strstr(request->http.content, "\"nid\":\"00000000001\""));
    if (request) ogs_sbi_request_free(request);
    request = amf_namf_build_mbs_comm_notify_failures(&t1, NULL, false, 0, "http://127.0.0.31:8888/n", NULL, failures);
    CHECK(request && request->http.content && !strstr(request->http.content, "\"nid\""));
    if (request) ogs_sbi_request_free(request);
    OpenAPI_list_free(failures);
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
        ogs_pkbuf_t *pkbuf = ngap_build_distribution_release_response(&t1, NULL, pass == 1, 5);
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
    ctx = amf_mbs_multicast_gnb_context_create(&t1, NULL, false, 0, a);
    ctx->established = true;
    ctx = amf_mbs_multicast_gnb_context_create(&t1, NULL, false, 0, b);
    ctx->established = true;
    ctx = amf_mbs_multicast_gnb_context_create(&t1, NULL, true, 5, c);
    ctx->established = true;
    ctx = amf_mbs_multicast_gnb_context_create(&t1, NULL, false, 0, d);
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
    amf_mbs_multicast_gnb_context_release(&t1, NULL, false, 0, a);
    amf_mbs_multicast_gnb_context_release(&t1, NULL, false, 0, b);
    amf_mbs_multicast_gnb_context_release(&t1, NULL, true, 5, c);
    amf_mbs_multicast_gnb_context_release(&t1, NULL, false, 0, d);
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
    ctx = amf_mbs_multicast_gnb_context_create(&t1, NULL, false, 0, a);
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

    amf_mbs_multicast_gnb_context_release(&t1, NULL, false, 0, a);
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
    CHECK(amf_mbs_comm_pending_find(&t1, NULL, a) != NULL && amf_mbs_comm_pending_find(&t1, NULL, b) == NULL);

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
    CHECK(amf_mbs_comm_pending_find(&t1, NULL, a) == NULL);
    receive_answer(a, &t1, ANSWER_ACTIVATION_FAILURE, NGAP_CauseRadioNetwork_unspecified);
    CHECK(num_notification == 0);

    /* a node that was handed nothing for a request with a URI is not notified about */
    receive_answer(b, &t1, ANSWER_ACTIVATION_FAILURE, NGAP_CauseRadioNetwork_unspecified);
    CHECK(num_notification == 0);

    /* an answer with success takes the record out: a later failure is not notified */
    request = n2_message_transfer_request_ex("1", list_a, uri, NULL);
    amf_namf_mbs_comm_distribute_request(request, &t1, pdu, &result);
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);
    CHECK(amf_mbs_comm_pending_find(&t1, NULL, a) != NULL);
    receive_answer(a, &t1, ANSWER_ACTIVATION_RESPONSE, 0);
    CHECK(amf_mbs_comm_pending_find(&t1, NULL, a) == NULL);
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
    CHECK(amf_mbs_comm_pending_find(&t1, NULL, a) == NULL);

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

/* The failureList of the last response, as the JSON of its RanFailure items; NULL when the response had none */
static char *response_failure_list;

static void record_responder(ogs_pool_id_t stream_id, int status, OpenAPI_n2_information_transfer_result_e result,
        uint64_t features, OpenAPI_list_t *failures)
{
    (void)features;
    if (num_responses < (int)OGS_ARRAY_SIZE(response_stream)) {
        response_stream[num_responses] = stream_id;
        response_status[num_responses] = status;
        response_result[num_responses] = result;
    }
    num_responses++;
    if (response_failure_list) {
        ogs_free(response_failure_list);
        response_failure_list = NULL;
    }
    if (failures && failures->count > 0) {
        OpenAPI_mbs_n2_message_transfer_rsp_data_t data;
        cJSON *json;
        char *printed;

        memset(&data, 0, sizeof(data));
        data.result = result;
        data.failure_list = failures;
        json = OpenAPI_mbs_n2_message_transfer_rsp_data_convertToJSON(&data);
        printed = json ? cJSON_PrintUnformatted(json) : NULL;
        if (printed) {
            response_failure_list = ogs_strdup(printed);
            cJSON_free(printed);
        }
        if (json)
            cJSON_Delete(json);
    }
}

/* The time to answer the only transfer under way ends */
static void transfer_times_out(void)
{
    amf_mbs_comm_transfer_t *transfer = ogs_list_first(&amf_self()->amf_mbs_comm_transfer_list);

    CHECK(transfer && ogs_list_count(&amf_self()->amf_mbs_comm_transfer_list) == 1);
    /* the transfer started its timer when it was sent */
    CHECK(transfer && transfer->timer && transfer->timer->running);
    if (transfer)
        amf_namf_mbs_comm_transfer_timeout(transfer->id);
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
    amf_namf_mbs_comm_ran_answered(a, &t1, NULL, OpenAPI_mbs_ngap_ie_type_MBS_SES_UPD_REQ, NULL);
    CHECK(num_responses == 1 && response_stream[0] == 13);
    amf_namf_mbs_comm_ran_answered(a, &t1, NULL, OpenAPI_mbs_ngap_ie_type_MBS_SES_UPD_REQ, NULL);
    CHECK(num_responses == 2 && response_stream[1] == 14);
    amf_namf_mbs_comm_ran_answered(b, &t1, NULL, OpenAPI_mbs_ngap_ie_type_MBS_SES_UPD_REQ, NULL);
    amf_namf_mbs_comm_ran_answered(b, &t1, NULL, OpenAPI_mbs_ngap_ie_type_MBS_SES_UPD_REQ, NULL);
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

/* TS 29.518 V19.8.0 clause 5.7.2.2: "the AMF shall report failure(s) of the N2 MBS related N2 procedure with an NG RAN node in this list by including the failureList IE in the"
 *
 * TS 29.518 V19.8.0 clause 6.6.6.2.6: "This IE shall be present if the AMF cannot deliver the MBS related N2 message to the NG-RAN node. (NOTE)"
 *
 * Case f3ea636e5fd2. With amf.mbs.n2_failure_list_in_response the failures that the AMF knows when it answers the N2MessageTransfer with
 * the 200 OK (a node of the list that it cannot reach, a node that answered with a failure before the first success) are the failureList
 * of that response, and are not notified besides; a failure that comes after the response is notified, as without the option. Without
 * the option the 200 OK has no failureList and the failures are notified. */
static void test_f3ea636e5fd2_the_200_ok_of_the_n2_message_transfer_carries_the_failure_list(void)
{
    ogs_tmgi_t t1 = make_tmgi("000001");
    amf_gnb_t *a = make_gnb(0x100), *b = make_gnb(0x200);
    OpenAPI_mbs_n2_message_transfer_req_data_t *request;
    ogs_pkbuf_t *pdu = ogs_pkbuf_alloc(NULL, 8);
    const char *uri = "http://127.0.0.30:9999/namf-mbs-comm/v1/mbs-comm-notify";
    const char *list = "[" RAN_ID_JSON("000100") "," RAN_ID_JSON("000500") "," RAN_ID_JSON("000200") "]";

    ogs_pkbuf_put_data(pdu, "\x01\x02\x03\x04", 4);
    amf_namf_mbs_comm_set_ngap_sender(record_sender);
    amf_namf_mbs_comm_set_transfer_responder(record_responder);
    amf_namf_mbs_comm_set_notify_sender(record_notify_sender);
    ogs_list_add(&amf_self()->gnb_list, a);
    ogs_list_add(&amf_self()->gnb_list, b);
    a->sctp.sock = ogs_calloc(1, sizeof(ogs_sock_t));
    a->sctp.sock->fd = INVALID_SOCKET;
    b->sctp.sock = ogs_calloc(1, sizeof(ogs_sock_t));
    b->sctp.sock->fd = INVALID_SOCKET;
    request = n2_message_transfer_request_ex("1", list, uri, NULL);
    CHECK(request != NULL);

    /* without the option: no failureList in the 200 OK, the node the AMF cannot reach is notified */
    CHECK(!amf_self()->mbs_n2_failure_list_in_response);
    num_responses = 0;
    amf_namf_mbs_comm_transfer(31, request, &t1, pdu);
    CHECK(num_notification == 1 && strstr(notification[0]->http.content, "000500") != NULL);
    receive_answer(a, &t1, ANSWER_ACTIVATION_RESPONSE, 0);
    CHECK(num_responses == 1 && response_status[0] == OGS_SBI_HTTP_STATUS_OK && response_failure_list == NULL);
    receive_answer(b, &t1, ANSWER_ACTIVATION_RESPONSE, 0);
    forget_notifications();

    /* with it: the node it cannot reach, and the node that failed before the first success, are in the 200 OK; nothing is notified */
    amf_self()->mbs_n2_failure_list_in_response = true;
    num_responses = 0;
    amf_namf_mbs_comm_transfer(32, request, &t1, pdu);
    CHECK(num_notification == 0);
    receive_answer(a, &t1, ANSWER_ACTIVATION_FAILURE, NGAP_CauseRadioNetwork_unknown_MBS_Session_ID);
    CHECK(num_responses == 0 && num_notification == 0);
    receive_answer(b, &t1, ANSWER_ACTIVATION_RESPONSE, 0);
    CHECK(num_responses == 1 && response_stream[0] == 32 && response_status[0] == OGS_SBI_HTTP_STATUS_OK);
    CHECK(response_failure_list != NULL);
    if (response_failure_list) {
        CHECK(strstr(response_failure_list, "\"failureList\"") != NULL);
        CHECK(strstr(response_failure_list, "\"gNBValue\":\"000500\"") != NULL);
        CHECK(strstr(response_failure_list, "\"ranFailureIndication\":\"NG_RAN_NOT_REACHABLE\"") != NULL);
        CHECK(strstr(response_failure_list, "\"gNBValue\":\"000100\"") != NULL);
        CHECK(strstr(response_failure_list, "\"ranFailureCause\"") != NULL);
        CHECK(strstr(response_failure_list, "\"gNBValue\":\"000200\"") == NULL);
    }
    CHECK(num_notification == 0);

    /* a failure after the response is notified as before */
    num_responses = 0;
    amf_namf_mbs_comm_transfer(33, request, &t1, pdu);
    CHECK(num_notification == 0);
    receive_answer(b, &t1, ANSWER_ACTIVATION_RESPONSE, 0);
    CHECK(num_responses == 1 && response_failure_list != NULL && strstr(response_failure_list, "000100") == NULL);
    receive_answer(a, &t1, ANSWER_ACTIVATION_FAILURE, NGAP_CauseRadioNetwork_unspecified);
    CHECK(num_notification == 1 && strstr(notification[0]->http.content, "000100") != NULL);
    forget_notifications();
    amf_self()->mbs_n2_failure_list_in_response = false;

    OpenAPI_mbs_n2_message_transfer_req_data_free(request);
    if (response_failure_list) {
        ogs_free(response_failure_list);
        response_failure_list = NULL;
    }
    ogs_list_remove(&amf_self()->gnb_list, a);
    ogs_list_remove(&amf_self()->gnb_list, b);
    amf_namf_mbs_comm_set_ngap_sender(NULL);
    amf_namf_mbs_comm_set_transfer_responder(NULL);
    amf_namf_mbs_comm_set_notify_sender(NULL);
    ogs_pkbuf_free(pdu);
    ogs_free(a->sctp.sock);
    ogs_free(b->sctp.sock);
    ogs_free(a);
    ogs_free(b);
}

/* The shutdown of the AMF removes every context, with what each holds. */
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

/*
 * Case 9c52423ca8db: the AMF holds the MBS sessions of 800 concurrently operating groups, and a multicast session is activated at
 * every NG-RAN node of the area, so the contexts it keeps for the nodes are those of 800 sessions at each of two nodes.
 * TS 22.261 V19.15.0 clause 6.13.2: “The 5G system shall be able to support broadcast/multicast of voice, data and video group communication, allowing at least 800 concurrently operating groups per geographic area.”
 */
static void test_9c52423ca8db_the_amf_holds_800_groups_at_every_node(void)
{
    enum { GROUPS = 800 };
    amf_gnb_t *a = make_gnb(0x200), *b = make_gnb(0x201);
    amf_mbs_multicast_gnb_context_t *ctx = NULL, *next = NULL;
    amf_mbs_context_t **broadcast = ogs_calloc(GROUPS, sizeof(*broadcast));
    char service_id[8];
    int i, refused = 0, refused_broadcast = 0;

    CHECK(ogs_global_conf()->max.mbs.mbs_sessions >= GROUPS);
    for (i = 0; i < GROUPS; i++) {
        ogs_tmgi_t tmgi;

        snprintf(service_id, sizeof(service_id), "%06x", 0x1000 + i);
        tmgi = make_tmgi(service_id);
        if (!amf_mbs_multicast_gnb_context_create(&tmgi, NULL, false, 0, a))
            refused++;
        if (!amf_mbs_multicast_gnb_context_create(&tmgi, NULL, false, 0, b))
            refused++;
        broadcast[i] = amf_mbs_context_create(&tmgi);
        if (!broadcast[i])
            refused_broadcast++;
    }
    CHECK(refused == 0);
    CHECK(refused_broadcast == 0);
    CHECK(ogs_list_count(&amf_self()->amf_mbs_multicast_gnb_context_list) == 2 * GROUPS - refused);

    ogs_list_for_each_safe(&amf_self()->amf_mbs_multicast_gnb_context_list, next, ctx)
        amf_mbs_multicast_gnb_context_remove(ctx);
    for (i = 0; i < GROUPS; i++)
        if (broadcast[i])
            amf_mbs_context_remove(broadcast[i]);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_multicast_gnb_context_list));
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_context_list));
    ogs_free(broadcast);
    ogs_free(a);
    ogs_free(b);
}

/* === Broadcast operations: the MB-SMF asks on recorded streams, the NG-RAN nodes answer in NGAP === */

#define BC_FIRST_STREAM 100
static ogs_sbi_stream_common_t bc_streams[8];       /* the stream of request n has the id BC_FIRST_STREAM + n */
static struct {
    int status;                                     /* 0 while the request is not answered */
    char operation_status[32];
    char ref[64];                                   /* the mbsContextRef of the Location header */
} bc_reply[8];

static struct {
    amf_gnb_t *gnb;
    long procedure;
    char areas[32];     /* the Area Session IDs of the MBS Service Area, in order */
    uint8_t container;  /* the first byte of the MBS Session Setup or Modification Request Transfer, 0 for none */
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
bool __wrap_amf_sbi_send_mbs_broadcast_transport_request(
        amf_mbs_context_t *mbs_context, amf_gnb_t *gnb, const uint8_t *transfer, size_t transfer_len);
void *__real_ogs_sbi_stream_find_by_id(ogs_pool_id_t id);
void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id);

static bool bc_recording;

static void read_areas(const NGAP_MBS_ServiceArea_t *area, char *areas, size_t size)
{
    int i, len = 0;

    if (area->present != NGAP_MBS_ServiceArea_PR_locationdependent)
        return;
    for (i = 0; i < area->choice.locationdependent->list.count; i++)
        len += snprintf(areas + len, size - len, "%s%ld", i ? "," : "",
                (long)area->choice.locationdependent->list.array[i]->mBS_AreaSessionID);
}

/* The Area Session IDs and the first byte of the container of the Broadcast Session Setup or Modification Request \p MESSAGE */
#define READ_REQUEST(MESSAGE) do { \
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
        } \
    } while (0)

int __wrap_ngap_send_to_gnb(amf_gnb_t *gnb, ogs_pkbuf_t *pkbuf, uint16_t stream_no)
{
    int i;
    ogs_ngap_message_t message;

    if (!bc_recording)
        return __real_ngap_send_to_gnb(gnb, pkbuf, stream_no);

    memset(&message, 0, sizeof(message));
    CHECK(ogs_ngap_decode(&message, pkbuf) == OGS_OK && message.present == NGAP_NGAP_PDU_PR_initiatingMessage);
    if (num_bc_sent < (int)OGS_ARRAY_SIZE(bc_sent)) {
        bc_sent[num_bc_sent].gnb = gnb;
        bc_sent[num_bc_sent].procedure = message.choice.initiatingMessage->procedureCode;
        bc_sent[num_bc_sent].areas[0] = 0;
        bc_sent[num_bc_sent].container = 0;
        if (bc_sent[num_bc_sent].procedure == NGAP_ProcedureCode_id_BroadcastSessionSetup)
            READ_REQUEST(BroadcastSessionSetupRequest);
        else if (bc_sent[num_bc_sent].procedure == NGAP_ProcedureCode_id_BroadcastSessionModification)
            READ_REQUEST(BroadcastSessionModificationRequest);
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

/* The context that the MB-SMF of the last Broadcast Transport Request Transfer has */
static amf_mbs_context_t *bc_transport_context;

bool __wrap_amf_sbi_send_mbs_broadcast_transport_request(
        amf_mbs_context_t *mbs_context, amf_gnb_t *gnb, const uint8_t *transfer, size_t transfer_len)
{
    bc_transport_context = mbs_context;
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

    CHECK(bc_reply[n].status == 0);
    bc_reply[n].status = response->status;
    if (location)
        ogs_cpystrn(bc_reply[n].ref, strrchr(location, '/') + 1, sizeof(bc_reply[n].ref));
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

/* The N2 MBS SM container of the requests of the MB-SMF, four bytes */
static const char *bc_container = "\x01\x02\x03\x04";

/* Request n of the MB-SMF on /mbs-contexts for the session "000001": \p body holds the attributes that the request has
 * besides the N2 MBS SM information, as JSON members */
static int bc_request(int n, const char *method, const char *ref, const char *operation, const char *body)
{
    static ogs_sockaddr_t addr;
    ogs_sbi_message_t message;
    char text[2000];
    cJSON *json = NULL;

    memset(&message, 0, sizeof(message));
    message.h.service.name = (char *)OGS_SBI_SERVICE_NAME_NAMF_MBS_BC;
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.method = (char *)method;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_MBS_CONTEXTS;
    message.h.resource.component[1] = (char *)ref;
    message.h.resource.component[2] = (char *)operation;

    if (body) {
        snprintf(text, sizeof(text), "{%s%s\"n2MbsSmInfo\":{\"ngapIeType\":\"MBS_SES_REQ\",\"ngapData\":{\"contentId\":\"n2\"}}%s%s}",
                ref ? "" : "\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}},",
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

    amf_namf_handle_mbs_broadcast_request((ogs_sbi_stream_t *)&bc_streams[n], &message);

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
        ogs_ngap_5gs_tmgi_to_ASN(&tmgi, &ie->value.choice.MBS_SessionID->tMGI); \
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

/* The gNB serves the TAC \p tac too */
static void serve_tac_too(amf_gnb_t *gnb, uint32_t tac)
{
    gnb->supported_ta_list[1] = gnb->supported_ta_list[0];
    gnb->supported_ta_list[1].tac.v = tac;
    gnb->num_of_supported_ta_list = 2;
}

static void remove_broadcast_contexts(void)
{
    amf_mbs_context_t *ctx = NULL, *next = NULL;

    ogs_list_for_each_safe(&amf_self()->amf_mbs_context_list, next, ctx)
        amf_mbs_context_remove(ctx);
}

/*
 * A node that serves the areas of two contexts of an MBS session (one for each Area Session ID of a location dependent
 * service) answers the requests in the order it was sent them, and the answer names the MBS session only. Two updates that the
 * node has not answered, that of the context created second first: its first answer is for that one.
 *
 * TS 38.413 V19.4.0 clause 9.2.16.5: “MBS Session ID | M | | 9.3.1.206 | | YES | reject”
 */
static void test_answer_of_a_node_is_for_its_oldest_request(void)
{
    amf_gnb_t *a = add_serving_gnb(0x100, 1001, 1);

    serve_tac_too(a, 2);
    bc_start();
    bc_request(0, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREAS(BC_AREA_ITEM("1", "000001")));
    bc_request(1, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREAS(BC_AREA_ITEM("2", "000002")));
    CHECK(num_bc_sent == 2 && bc_was_sent_areas(a, NGAP_ProcedureCode_id_BroadcastSessionSetup, "1") &&
            bc_was_sent_areas(a, NGAP_ProcedureCode_id_BroadcastSessionModification, "2,1"));
    bc_answer(a, BC_SETUP_RESPONSE);
    bc_answer(a, BC_MODIFICATION_RESPONSE);
    CHECK(bc_reply[0].status == OGS_SBI_HTTP_STATUS_CREATED && bc_reply[1].status == OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(strcmp(bc_reply[0].ref, bc_reply[1].ref) != 0);

    bc_request(2, OGS_SBI_HTTP_METHOD_POST, bc_reply[1].ref, OGS_SBI_RESOURCE_NAME_UPDATE, "");
    bc_request(3, OGS_SBI_HTTP_METHOD_POST, bc_reply[0].ref, OGS_SBI_RESOURCE_NAME_UPDATE, "");
    CHECK(bc_reply[2].status == 0 && bc_reply[3].status == 0);
    bc_answer(a, BC_MODIFICATION_RESPONSE);
    CHECK(bc_reply[2].status == OGS_SBI_HTTP_STATUS_OK && bc_reply[3].status == 0);
    bc_answer(a, BC_MODIFICATION_RESPONSE);
    CHECK(bc_reply[3].status == OGS_SBI_HTTP_STATUS_OK);

    bc_recording = false;
    remove_broadcast_contexts();
    amf_gnb_remove(a);
}

/*
 * A node that has the session for the Area Session IDs of one context gets a Modification Request with them and those of the
 * second context that starts, and not a second Setup Request for a session that it has. When the node has no session, as it
 * refused the first context, the Setup Request follows; and a node that has it and refuses the areas that are added goes on with
 * the others.
 *
 * TS 38.413 V19.4.0 clause 8.17.2.1: “The purpose of the Broadcast Session Modification procedure is to request the NG-RAN node to update the MBS session resources or the area related to a previously established broadcast MBS session.”
 *
 * TS 38.413 V19.4.0 clause 8.17.2.2: “If the MBS Service Area IE is included in the BROADCAST SESSION MODIFICATION REQUEST message, the NG-RAN node shall update the MBS service area as needed and send the BROADCAST SESSION MODIFICATION RESPONSE message.”
 */
static void test_area_is_added_to_the_session_of_a_node(void)
{
    amf_gnb_t *a = add_serving_gnb(0x100, 1001, 1);
    const long setup = NGAP_ProcedureCode_id_BroadcastSessionSetup;
    const long modification = NGAP_ProcedureCode_id_BroadcastSessionModification;

    serve_tac_too(a, 2);
    bc_start();
    bc_request(0, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREAS(BC_AREA_ITEM("1", "000001")));
    bc_request(1, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREAS(BC_AREA_ITEM("2", "000002")));
    CHECK(num_bc_sent == 2 && bc_was_sent_areas(a, setup, "1") && bc_was_sent_areas(a, modification, "2,1"));
    CHECK(bc_sent[1].container == 1);

    /* the node refuses the first context: it has no session to modify */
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

    bc_recording = false;
    remove_broadcast_contexts();
    amf_gnb_remove(a);
}

/*
 * A node that enters the area of a context when it is updated, and has the session for another context, is given the areas of
 * both in a Modification Request: it has the broadcast MBS session already.
 *
 * TS 38.413 V19.4.0 clause 9.2.16.4: “MBS Service Area | O | | 9.3.1.208 | | YES | reject”
 */
static void test_update_adds_an_area_to_a_node_that_has_the_session(void)
{
    amf_gnb_t *a = add_serving_gnb(0x100, 1001, 2), *b = add_serving_gnb(0x200, 1002, 3);
    const long modification = NGAP_ProcedureCode_id_BroadcastSessionModification;

    bc_start();
    bc_request(0, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREAS(BC_AREA_ITEM("1", "000003")));
    bc_request(1, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREAS(BC_AREA_ITEM("2", "000002")));
    bc_answer(b, BC_SETUP_RESPONSE);
    bc_answer(a, BC_SETUP_RESPONSE);
    CHECK(bc_reply[0].status == OGS_SBI_HTTP_STATUS_CREATED && bc_reply[1].status == OGS_SBI_HTTP_STATUS_CREATED);

    num_bc_sent = 0;
    bc_request(2, OGS_SBI_HTTP_METHOD_POST, bc_reply[1].ref, OGS_SBI_RESOURCE_NAME_UPDATE,
            BC_AREAS("{\"areaSessionId\":2,\"mbsServiceArea\":{\"taiList\":[" BC_TAI("000002") "," BC_TAI("000003") "]}}"));
    CHECK(bc_was_sent_areas(b, modification, "2,1") && !bc_was_sent(b, NGAP_ProcedureCode_id_BroadcastSessionSetup));
    bc_answer(b, BC_MODIFICATION_RESPONSE);
    CHECK(bc_reply[2].status == OGS_SBI_HTTP_STATUS_OK);

    bc_recording = false;
    remove_broadcast_contexts();
    amf_gnb_remove(a);
    amf_gnb_remove(b);
}

/*
 * The MBS Service Area IE of a Modification Request replaces the service area that the node has for the session, so the update
 * of the areas of one context names, for a node that serves the areas of two, the Area Session IDs of both: the node does not
 * lose those of the other. An update without areas leaves them out.
 *
 * TS 38.413 V19.4.0 clause 9.2.16.4: “This message is sent by the AMF to modify MBS session resources or the MBS session broadcast area of a previously established broadcast MBS session.”
 */
static void test_update_of_one_context_names_the_areas_of_the_others(void)
{
    amf_gnb_t *a = add_serving_gnb(0x100, 1001, 1);
    const long modification = NGAP_ProcedureCode_id_BroadcastSessionModification;

    serve_tac_too(a, 2);
    bc_start();
    bc_request(0, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREAS(BC_AREA_ITEM("1", "000001")));
    bc_request(1, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREAS(BC_AREA_ITEM("2", "000002")));
    bc_answer(a, BC_SETUP_RESPONSE);
    bc_answer(a, BC_MODIFICATION_RESPONSE);

    num_bc_sent = 0;
    bc_request(2, OGS_SBI_HTTP_METHOD_POST, bc_reply[1].ref, OGS_SBI_RESOURCE_NAME_UPDATE,
            BC_AREAS(BC_AREA_ITEM("2", "000002") "," BC_AREA_ITEM("3", "000002")));
    CHECK(num_bc_sent == 1 && bc_was_sent_areas(a, modification, "2,3,1"));
    bc_answer(a, BC_MODIFICATION_RESPONSE);
    CHECK(bc_reply[2].status == OGS_SBI_HTTP_STATUS_OK);

    num_bc_sent = 0;
    bc_request(3, OGS_SBI_HTTP_METHOD_POST, bc_reply[0].ref, OGS_SBI_RESOURCE_NAME_UPDATE, "");
    CHECK(num_bc_sent == 1 && bc_was_sent_areas(a, modification, ""));
    bc_answer(a, BC_MODIFICATION_RESPONSE);
    CHECK(bc_reply[3].status == OGS_SBI_HTTP_STATUS_OK);

    bc_recording = false;
    remove_broadcast_contexts();
    amf_gnb_remove(a);
}

/*
 * The Broadcast Session Release Request names the MBS session and no Area Session ID, and releases all its resources in the node.
 * The release of one of two contexts that a node serves is a Modification Request with the areas of the other; the release of the
 * other, which the node serves alone, is the Release Request. The answer of the node to the one is the Modification Response.
 *
 * TS 38.413 V19.4.0 clause 8.17.3.2: “The NG-RAN node node shall stop broadcasting and release all MBS session resources associated with the broadcast session.”
 */
static void test_release_of_a_context_leaves_the_area_of_the_other(void)
{
    amf_gnb_t *a = add_serving_gnb(0x100, 1001, 1), *b = add_serving_gnb(0x200, 1002, 2);
    const long modification = NGAP_ProcedureCode_id_BroadcastSessionModification;
    const long release = NGAP_ProcedureCode_id_BroadcastSessionRelease;

    serve_tac_too(a, 2);
    bc_start();
    bc_request(0, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREAS(BC_AREA_ITEM("1", "000001")));
    bc_request(1, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREAS(BC_AREA_ITEM("2", "000002")));
    bc_answer(a, BC_SETUP_RESPONSE);
    bc_answer(a, BC_MODIFICATION_RESPONSE);
    bc_answer(b, BC_SETUP_RESPONSE);
    CHECK(bc_reply[0].status == OGS_SBI_HTTP_STATUS_CREATED && bc_reply[1].status == OGS_SBI_HTTP_STATUS_CREATED);

    num_bc_sent = num_bc_notified = 0;
    bc_request(2, OGS_SBI_HTTP_METHOD_DELETE, bc_reply[0].ref, NULL, NULL);
    CHECK(num_bc_sent == 1 && bc_was_sent_areas(a, modification, "2") && bc_reply[2].status == 0);
    bc_answer(a, BC_RELEASE_RESPONSE);
    CHECK(bc_reply[2].status == 0);
    bc_answer(a, BC_MODIFICATION_RESPONSE);
    CHECK(bc_reply[2].status == OGS_SBI_HTTP_STATUS_NO_CONTENT && num_bc_notified == 0);
    CHECK(ogs_list_count(&amf_self()->amf_mbs_context_list) == 1 && amf_mbs_context_find_by_ref(bc_reply[1].ref));

    num_bc_sent = 0;
    bc_request(3, OGS_SBI_HTTP_METHOD_DELETE, bc_reply[1].ref, NULL, NULL);
    CHECK(num_bc_sent == 2 && bc_was_sent(a, release) && bc_was_sent(b, release));
    bc_answer(a, BC_RELEASE_RESPONSE);
    bc_answer(b, BC_RELEASE_RESPONSE);
    CHECK(bc_reply[3].status == OGS_SBI_HTTP_STATUS_NO_CONTENT && ogs_list_empty(&amf_self()->amf_mbs_context_list));

    bc_recording = false;
    amf_gnb_remove(a);
    amf_gnb_remove(b);
}

/*
 * A node that leaves the area of one context of a session, as its MB-SMF updates it, and has that of another, is sent a
 * Modification Request with the areas of the other and not the Release Request, which would release the session of the node for both.
 * Nothing waits for its answer, and a node that is lost before it answers leaves nothing owed.
 *
 * TS 38.413 V19.4.0 clause 8.17.3.2: “The NG-RAN node node shall stop broadcasting and release all MBS session resources associated with the broadcast session.”
 */
static void test_node_leaves_the_area_of_one_of_the_contexts(void)
{
    amf_gnb_t *a = add_serving_gnb(0x100, 1001, 1), *b = add_serving_gnb(0x200, 1002, 3);
    amf_mbs_context_t *ctx;
    amf_mbs_gnb_t *involved;

    serve_tac_too(a, 2);
    bc_start();
    bc_request(0, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREAS(BC_AREA_ITEM("1", "000001")));
    bc_request(1, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREAS(BC_AREA_ITEM("2", "000002")));
    bc_answer(a, BC_SETUP_RESPONSE);
    bc_answer(a, BC_MODIFICATION_RESPONSE);

    num_bc_sent = 0;
    bc_request(2, OGS_SBI_HTTP_METHOD_POST, bc_reply[0].ref, OGS_SBI_RESOURCE_NAME_UPDATE,
            BC_AREAS(BC_AREA_ITEM("1", "000003")));
    CHECK(num_bc_sent == 2 && bc_was_sent_areas(b, NGAP_ProcedureCode_id_BroadcastSessionSetup, "1") &&
            bc_was_sent_areas(a, NGAP_ProcedureCode_id_BroadcastSessionModification, "2") &&
            !bc_was_sent(a, NGAP_ProcedureCode_id_BroadcastSessionRelease));
    ctx = amf_mbs_context_find_by_ref(bc_reply[0].ref);
    involved = ctx ? amf_mbs_context_find_involved_gnb(ctx, a) : NULL;
    CHECK(involved && involved->area_released && involved->area_release_pending && !ogs_list_empty(&involved->request_list));
    bc_answer(a, BC_MODIFICATION_RESPONSE);
    CHECK(involved && !involved->area_release_pending && ogs_list_empty(&involved->request_list));
    bc_answer(b, BC_SETUP_RESPONSE);
    CHECK(bc_reply[2].status == OGS_SBI_HTTP_STATUS_OK);

    /* a node that is lost before it answers */
    num_bc_sent = 0;
    bc_request(3, OGS_SBI_HTTP_METHOD_POST, bc_reply[0].ref, OGS_SBI_RESOURCE_NAME_UPDATE,
            BC_AREAS(BC_AREA_ITEM("1", "000001")));
    bc_request(4, OGS_SBI_HTTP_METHOD_POST, bc_reply[0].ref, OGS_SBI_RESOURCE_NAME_UPDATE,
            BC_AREAS(BC_AREA_ITEM("1", "000003")));
    num_bc_notified = 0;
    amf_namf_handle_mbs_broadcast_gnb_lost(a);
    CHECK(involved && ogs_list_empty(&involved->request_list) && !involved->area_release_pending);

    bc_recording = false;
    remove_broadcast_contexts();
    amf_gnb_remove(a);
    amf_gnb_remove(b);
}

static void receive_release_required(amf_gnb_t *gnb)
{
    ogs_ngap_message_t pdu;
    NGAP_BroadcastSessionReleaseRequired_t *message = CALLOC(1, sizeof(*message));
    NGAP_BroadcastSessionReleaseRequiredIEs_t *ie = CALLOC(1, sizeof(*ie));
    ogs_tmgi_t tmgi = make_tmgi("000001");

    memset(&pdu, 0, sizeof(pdu));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = CALLOC(1, sizeof(*pdu.choice.initiatingMessage));
    pdu.choice.initiatingMessage->procedureCode = NGAP_ProcedureCode_id_BroadcastSessionReleaseRequired;
    pdu.choice.initiatingMessage->criticality = NGAP_Criticality_reject;
    pdu.choice.initiatingMessage->value.present = NGAP_InitiatingMessage__value_PR_BroadcastSessionReleaseRequired;
    pdu.choice.initiatingMessage->value.choice.BroadcastSessionReleaseRequired = message;
    message->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_BroadcastSessionReleaseRequired);
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_MBS_SessionID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_BroadcastSessionReleaseRequiredIEs__value_PR_MBS_SessionID;
    ie->value.choice.MBS_SessionID = CALLOC(1, sizeof(NGAP_MBS_SessionID_t));
    ogs_ngap_5gs_tmgi_to_ASN(&tmgi, &ie->value.choice.MBS_SessionID->tMGI);

    ngap_handle_broadcast_session_release_required(gnb, &pdu);
    ogs_ngap_free(&pdu);
}

/*
 * The BROADCAST SESSION RELEASE REQUIRED message names the MBS session and no Area Session ID, so the node asks for the release of
 * the session for every context that it serves: it is sent one Release Request, and its Release Response is the answer for all.
 * Every MB-SMF is told, and the one whose context no other node serves has its context released.
 *
 * TS 38.413 V19.4.0 clause 8.17.4.1: “The purpose of the Broadcast Session Release Required procedure is to trigger the AMF to release the MBS session resources related to a previously established broadcast MBS session.”
 */
static void test_node_asks_for_the_release_of_every_context(void)
{
    amf_gnb_t *a = add_serving_gnb(0x100, 1001, 1), *b = add_serving_gnb(0x200, 1002, 2);
    bool report = amf_self()->mbs_report_required_release;

    serve_tac_too(a, 2);
    bc_start();
    bc_request(0, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREAS(BC_AREA_ITEM("1", "000001")));
    bc_request(1, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREAS(BC_AREA_ITEM("2", "000002")));
    bc_answer(a, BC_SETUP_RESPONSE);
    bc_answer(a, BC_MODIFICATION_RESPONSE);
    bc_answer(b, BC_SETUP_RESPONSE);

    amf_self()->mbs_report_required_release = true;
    num_bc_sent = num_bc_notified = 0;
    receive_release_required(a);
    CHECK(num_bc_sent == 1 && bc_was_sent(a, NGAP_ProcedureCode_id_BroadcastSessionRelease));
    bc_answer(a, BC_RELEASE_RESPONSE);
    amf_self()->mbs_report_required_release = report;
    CHECK(num_bc_notified == 2);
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

static ogs_pkbuf_t *transport_transfer(int area_session_id)
{
    NGAP_BroadcastTransportRequestTransfer_t transfer;
    NGAP_MBS_SessionTNLInfoNGRANItem_t *item = CALLOC(1, sizeof(*item));
    ogs_tmgi_t tmgi = make_tmgi("000001");
    ogs_pkbuf_t *pkbuf;

    memset(&transfer, 0, sizeof(transfer));
    transfer.mBS_SessionID = CALLOC(1, sizeof(*transfer.mBS_SessionID));
    ogs_ngap_5gs_tmgi_to_ASN(&tmgi, &transfer.mBS_SessionID->tMGI);
    transfer.mBS_SessionTNLInfoNGRAN = CALLOC(1, sizeof(*transfer.mBS_SessionTNLInfoNGRAN));
    transfer.mBS_SessionTNLInfoNGRAN->present = NGAP_MBS_SessionTNLInfoNGRAN_PR_locationdependent;
    transfer.mBS_SessionTNLInfoNGRAN->choice.locationdependent =
        CALLOC(1, sizeof(*transfer.mBS_SessionTNLInfoNGRAN->choice.locationdependent));
    item->mBS_AreaSessionID = area_session_id;
    ASN_SEQUENCE_ADD(&transfer.mBS_SessionTNLInfoNGRAN->choice.locationdependent->list, item);
    pkbuf = ogs_asn_encode(&asn_DEF_NGAP_BroadcastTransportRequestTransfer, &transfer);
    return pkbuf;
}

/*
 * The Broadcast Transport Request Transfer has the MBS Area Session ID of the tunnel that the node gives, and no other IE says
 * which MB-SMF it is for, so with several contexts for the session it goes to the MB-SMF of the context that has that Area
 * Session ID. One that is of no context is refused.
 *
 * TS 38.413 V19.4.0 clause 9.3.2.17: “>>>>MBS Area Session ID | M | | 9.3.1.207 |”
 */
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
        amf_namf_handle_mbs_broadcast_transport_request(a, &tmgi, NULL, transfer->data, transfer->len);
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

/*
 * A node that starts anew gets the session of the first context with a Setup Request and that of the others with a Modification
 * Request that adds their areas, all with the container that was received last: the node keeps the last one it is given.
 *
 * TS 23.527 V19.5.0 clause 8.3.2.2: “The AMF re-establishes the broadcast MBS session in the restarted NG-RAN, by sending an NGAP Broadcast Session Setup Request including the last N2 (NGAP) MBS Session Setup or Modification Request Transfer IE that was stored.”
 */
static void test_restoration_of_a_node_with_two_contexts(void)
{
    amf_gnb_t *a = add_serving_gnb(0x100, 1001, 1);
    const long setup = NGAP_ProcedureCode_id_BroadcastSessionSetup;
    const long modification = NGAP_ProcedureCode_id_BroadcastSessionModification;
    int restoration = amf_self()->mbs_restoration;

    serve_tac_too(a, 2);
    bc_start();
    bc_request(0, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREAS(BC_AREA_ITEM("1", "000001")));
    bc_request(1, OGS_SBI_HTTP_METHOD_POST, NULL, NULL, BC_AREAS(BC_AREA_ITEM("2", "000002")));
    bc_answer(a, BC_SETUP_RESPONSE);
    bc_answer(a, BC_MODIFICATION_RESPONSE);

    /* the container of the second context is the last one */
    bc_container = "\x05\x06\x07\x08";
    bc_request(2, OGS_SBI_HTTP_METHOD_POST, bc_reply[1].ref, OGS_SBI_RESOURCE_NAME_UPDATE, "");
    bc_container = "\x01\x02\x03\x04";
    bc_answer(a, BC_MODIFICATION_RESPONSE);
    CHECK(bc_reply[2].status == OGS_SBI_HTTP_STATUS_OK);

    amf_self()->mbs_restoration = AMF_MBS_RESTORATION_BY_AMF;
    num_bc_sent = num_bc_notified = 0;
    amf_namf_handle_mbs_broadcast_ng_setup(a);
    CHECK(num_bc_sent == 2 && bc_was_sent_areas(a, setup, "1") && bc_was_sent_areas(a, modification, "2,1"));
    CHECK(bc_sent[0].container == 5 && bc_sent[1].container == 5);
    bc_answer(a, BC_SETUP_RESPONSE);
    bc_answer(a, BC_MODIFICATION_RESPONSE);
    CHECK(num_bc_notified == 2 && bc_notified[0].containers == 1 && bc_notified[1].containers == 1);
    amf_self()->mbs_restoration = restoration;

    bc_recording = false;
    remove_broadcast_contexts();
    amf_gnb_remove(a);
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
    amf_mbs_context_remove(ogs_list_first(&amf_self()->amf_mbs_context_list));
    amf_gnb_remove(a);
    amf_gnb_remove(b);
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

static const char *json_string(const cJSON *object, const char *name)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, name);

    return cJSON_IsString(item) ? item->valuestring : "";
}

static bool is_guami(const cJSON *list, int i, const char *amf_id)
{
    const cJSON *guami = cJSON_GetArrayItem(list, i);

    return guami && !strcmp(json_string(guami, "amfId"), amf_id) &&
        !strcmp(json_string(cJSON_GetObjectItemCaseSensitive(guami, "plmnId"), "mnc"), "70");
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
    info = cJSON_GetObjectItemCaseSensitive(json, "amfInfo");
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(info, "backupInfoAmfFailure")) == 2 &&
            is_guami(cJSON_GetObjectItemCaseSensitive(info, "backupInfoAmfFailure"), 0, "020045") &&
            is_guami(cJSON_GetObjectItemCaseSensitive(info, "backupInfoAmfFailure"), 1, "020080"));
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(info, "backupInfoAmfRemoval")) == 1 &&
            is_guami(cJSON_GetObjectItemCaseSensitive(info, "backupInfoAmfRemoval"), 0, "020046"));
    cJSON_Delete(json);
    ogs_nnrf_nfm_free_nf_profile(profile);
    ogs_sbi_nf_instance_remove(instance);
    ogs_sbi_self()->nf_instance = NULL;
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
    test_5b567e6e5bc5_multicast_context_update_carries_ran_node_id();
    test_c42b662810b6_multicast_release_removes_the_node();
    test_8a34310b7ca7_c42b662810b6_release_of_the_last_node_waits_for_the_mb_smf();
    test_release_relays_the_container_of_the_node();
    test_distribution_release_response_carries_the_area();
    test_0489ebda6ff7_the_nid_is_part_of_the_identity_of_a_multicast_mbs_session();
    test_0489ebda6ff7_the_release_request_of_a_session_in_an_snpn_releases_that_session_only();
    test_0489ebda6ff7_the_ngap_messages_of_a_multicast_session_carry_its_nid();
    test_0489ebda6ff7_the_notify_request_of_a_session_in_an_snpn_carries_its_nid();
    test_n2_message_transfer_distribution();
    test_notify_of_a_failure_of_the_ran_node();
    test_n2_message_transfer_response_waits_for_the_ran();
    test_f3ea636e5fd2_the_200_ok_of_the_n2_message_transfer_carries_the_failure_list();
    test_method_not_taken_by_an_mbs_broadcast_resource();
    test_9c52423ca8db_the_amf_holds_800_groups_at_every_node();
    test_guamis_of_the_backup_are_registered();
    test_context_create_is_answered_by_the_first_success();
    test_late_setup_response_is_not_the_answer_to_the_update();
    test_late_setup_response_is_not_the_answer_to_the_release();
    test_answer_of_a_node_is_for_its_oldest_request();
    test_area_is_added_to_the_session_of_a_node();
    test_update_adds_an_area_to_a_node_that_has_the_session();
    test_update_of_one_context_names_the_areas_of_the_others();
    test_release_of_a_context_leaves_the_area_of_the_other();
    test_node_leaves_the_area_of_one_of_the_contexts();
    test_node_asks_for_the_release_of_every_context();
    test_transport_request_goes_to_the_mb_smf_of_its_area();
    test_restoration_of_a_node_with_two_contexts();
    test_lost_node_completes_every_operation();
    test_final_frees_contexts();

    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-mbs-context: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
