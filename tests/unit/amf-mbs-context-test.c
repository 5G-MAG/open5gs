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
#include "namf-handler.h"
#include "ngap-build.h"
#include "ngap-handler.h"
#include "nmbsmf-build.h"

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
        rec->restoring = true;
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
static void test_multicast_context_update_carries_ran_node_id(void)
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

/* TS 23.247 V19.3.0 clause 7.2.2.4 step 6: "The AMF removes the information of the RAN node from the context of the multicast
 * MBS session (or location dependent part of the multicast MBS session if an Area Session ID was received)." The entry is
 * found by the node and the session (and area), not by the association. */
static void test_multicast_release_removes_the_node(void)
{
    ogs_tmgi_t t1 = make_tmgi("000001"), t2 = make_tmgi("000002");
    amf_gnb_t *a = make_gnb(0x100), *b = make_gnb(0x200);
    amf_mbs_multicast_gnb_context_t *a1, *b1, *a1_area, *a2;

    a1 = amf_mbs_multicast_gnb_context_create(&t1, false, 0, a);
    b1 = amf_mbs_multicast_gnb_context_create(&t1, false, 0, b);
    a1_area = amf_mbs_multicast_gnb_context_create(&t1, true, 5, a);
    a2 = amf_mbs_multicast_gnb_context_create(&t2, false, 0, a);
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
    CHECK(amf_mbs_multicast_gnb_context_find(&t1, false, 0, a) == NULL);
    /* the same node for the same session has no entry any more; the other node, area and session keep theirs */
    CHECK(!amf_mbs_multicast_gnb_context_release(&t1, false, 0, a));
    CHECK(amf_mbs_multicast_gnb_context_find(&t1, false, 0, b) == b1);
    CHECK(amf_mbs_multicast_gnb_context_find(&t1, true, 5, a) == a1_area);
    CHECK(amf_mbs_multicast_gnb_context_find(&t2, false, 0, a) == a2);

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
    test_final_frees_contexts();

    ogs_sbi_context_final();
    ogs_app_terminate();

    printf("amf-mbs-context: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
