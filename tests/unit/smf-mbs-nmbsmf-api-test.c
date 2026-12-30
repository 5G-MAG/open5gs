/*
 * Row tests of the MB-SMF (src/smf) for the producer side of the Nmbsmf_TMGI and Nmbsmf_MBSSession APIs of TS 29.532
 * (resources, methods, data structures, response codes and application errors), the MBS policy control of the MB-SMF
 * (TS 29.537) and the NF profile of the MB-SMF.
 *
 * The requests enter where an SBI server hands them to the SMF: smf_state_operational() with an SBI server event that
 * carries a real HTTP request (method, path, query parameters, headers, body) on a fake stream. The answer is what
 * the SBI server would send: status, headers and body. Nothing but the stream is replaced.
 *
 * Every test name carries the 12-hex id of the requirement row of board 84 that it proves.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test smf-mbs-nmbsmf-api`.
 */

#include <ctype.h>
#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-pfcp.h"
#include "ogs-gtp.h"
#include "ogs-sbi.h"
#include "context.h"
#include "smf-sm.h"
#include "sbi-path.h"
#include "pfcp-path.h"
#include "nmbsmf-handler.h"
#include "mbs-subsc.h"
#include "mbs-pcf.h"
#include "mbs-http.h"
#include "n4mb-handler.h"
#include "ngap-build.h"
#include "asn_internal.h"
#include "mbs-legs.h"
#include "mbs-n3mb.h"
#include "metrics.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

#define CHECK_STR(expected, actual) do { \
    const char *a_ = (actual); \
    checks++; \
    if (!a_ || strcmp((expected), a_) != 0) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: expected [%s] got [%s]\n", \
                __FILE__, __LINE__, (expected), a_ ? a_ : "(null)"); \
    } \
} while (0)

static const char *test_config =
    "logger:\n"
    "  level: error\n"
    "global:\n"
    "  max:\n"
    "    ue: 1024\n"
    "    mbs:\n"
    "      mbs_sessions: 1024\n"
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
    "  mbsTmgiValidity: 600\n"
    "  nid: 0123456789A\n"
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
    char dir[] = "/tmp/smf-mbs-nmbsmf-api-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "smf-mbs-nmbsmf-api", "-c", path, NULL };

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

/* ---- the fake SBI stream: the requests go to smf_state_operational(), the answers are kept ---- */

typedef struct {
    ogs_sbi_stream_common_t common;
    bool open;
} fake_stream_t;

#define MAX_STREAMS 256
static fake_stream_t fake_streams[MAX_STREAMS];
static int num_streams;
static ogs_sbi_server_t *fake_server;
static ogs_sbi_server_actions_t fake_actions;

void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id);
void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id)
{
    if (id < 1 || id > (ogs_pool_id_t)num_streams || !fake_streams[id - 1].open)
        return NULL;
    return &fake_streams[id - 1];
}

typedef struct {
    int status;                 /* 0: no answer */
    char *location;
    char *allow;
    char *content_type;
    char *body;
    int count;                  /* answers sent on the stream */
} answer_t;
static answer_t answer;

static void answer_clear(void)
{
    ogs_free(answer.location);
    ogs_free(answer.allow);
    ogs_free(answer.content_type);
    ogs_free(answer.body);
    memset(&answer, 0, sizeof(answer));
}

static bool fake_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    const char *v;

    (void)stream;
    answer_clear();
    answer.status = response->status;
    if ((v = ogs_sbi_header_get(response->http.headers, OGS_SBI_LOCATION))) answer.location = ogs_strdup(v);
    if ((v = ogs_sbi_header_get(response->http.headers, OGS_SBI_ALLOW))) answer.allow = ogs_strdup(v);
    if ((v = ogs_sbi_header_get(response->http.headers, OGS_SBI_CONTENT_TYPE))) answer.content_type = ogs_strdup(v);
    if (response->http.content) answer.body = ogs_strdup(response->http.content);
    answer.count++;
    ogs_sbi_response_free(response);
    return true;
}

/* The request as an SBI server hands it over: path and query parameters apart, as the client of the consumer built them */
static void drive(const char *method, const char *path, const char *content_type, const char *body,
        const char *param_name, const char *param_value)
{
    fake_stream_t *stream = &fake_streams[num_streams];
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    smf_event_t e;
    ogs_fsm_t fsm;

    ogs_assert(num_streams < MAX_STREAMS);
    memset(stream, 0, sizeof(*stream));
    stream->common.id = ++num_streams;
    stream->common.server = fake_server;
    stream->open = true;

    answer_clear();
    ogs_assert(request);
    request->h.method = ogs_strdup(method);
    request->h.uri = ogs_strdup(path);
    if (param_name)
        ogs_sbi_header_set(request->http.params, param_name, param_value);
    if (body) {
        request->http.content = ogs_strdup(body);
        request->http.content_length = strlen(body);
        ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, content_type ? content_type : OGS_SBI_CONTENT_JSON_TYPE);
    }

    memset(&e, 0, sizeof(e));
    memset(&fsm, 0, sizeof(fsm));
    e.h.id = OGS_EVENT_SBI_SERVER;
    e.h.sbi.request = request;
    e.h.sbi.data = OGS_UINT_TO_POINTER(stream->common.id);
    smf_state_operational(&fsm, &e);
    ogs_sbi_request_free(request);
}

static cJSON *answer_json(void)
{
    return answer.body ? cJSON_Parse(answer.body) : NULL;
}

static const char *json_cause(void)
{
    static char cause[64];
    cJSON *json = answer_json();
    cJSON *item = json ? cJSON_GetObjectItem(json, "cause") : NULL;

    cause[0] = 0;
    if (item && cJSON_IsString(item))
        ogs_cpystrn(cause, item->valuestring, sizeof(cause));
    if (json) cJSON_Delete(json);
    return cause;
}

/* ---- what the MB-SMF sends out is caught: the PFCP requests to an MB-UPF and the StatusNotify to a subscriber ---- */

#define MAX_SENT 16
typedef struct {
    ogs_pfcp_node_t *node;
    uint8_t type;
    uint64_t seid;              /* the SEID of the header: that of the MB-UPF */
    ogs_pool_id_t stream_id;    /* the SBI stream that waits for the answer of the MB-UPF */
} sent_t;
static sent_t sent[MAX_SENT];
static int num_sent;

typedef struct {
    char *method;
    char *uri;
    char *content;
} notified_t;
static notified_t notified[MAX_SENT];
static int num_notified;

static void sent_clear(void)
{
    int i;

    for (i = 0; i < num_notified && i < MAX_SENT; i++) {
        ogs_free(notified[i].method);
        ogs_free(notified[i].uri);
        ogs_free(notified[i].content);
    }
    memset(notified, 0, sizeof(notified));
    memset(sent, 0, sizeof(sent));
    num_sent = 0;
    num_notified = 0;
}

ogs_pfcp_xact_t *__wrap_ogs_pfcp_xact_local_create(ogs_pfcp_node_t *node, void (*cb)(ogs_pfcp_xact_t *, void *), void *data);
int __wrap_ogs_pfcp_xact_update_tx(ogs_pfcp_xact_t *xact, ogs_pfcp_header_t *hdesc, ogs_pkbuf_t *pkbuf);
int __wrap_ogs_pfcp_xact_commit(ogs_pfcp_xact_t *xact);
void __wrap_smf_mbs_nrf_session_created(smf_mbs_sess_t *mbs_sess);
bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb,
        ogs_sbi_request_t *request, void *data);

ogs_pfcp_xact_t *__wrap_ogs_pfcp_xact_local_create(ogs_pfcp_node_t *node, void (*cb)(ogs_pfcp_xact_t *, void *), void *data)
{
    ogs_pfcp_xact_t *xact = ogs_calloc(1, sizeof(*xact));

    (void)cb;
    (void)data;
    xact->node = node;
    return xact;
}

int __wrap_ogs_pfcp_xact_update_tx(ogs_pfcp_xact_t *xact, ogs_pfcp_header_t *hdesc, ogs_pkbuf_t *pkbuf)
{
    sent_t *s = &sent[num_sent < MAX_SENT ? num_sent : MAX_SENT - 1];

    s->node = xact->node;
    s->type = hdesc->type;
    s->seid = hdesc->seid;
    s->stream_id = xact->assoc_stream_id;
    num_sent++;
    ogs_pkbuf_free(pkbuf);
    return OGS_OK;
}

int __wrap_ogs_pfcp_xact_commit(ogs_pfcp_xact_t *xact)
{
    (void)xact;
    return OGS_OK;
}

/* the profile of the MB-SMF at the NRF is not under test (this MB-SMF has none) */
void __wrap_smf_mbs_nrf_session_created(smf_mbs_sess_t *mbs_sess)
{
    (void)mbs_sess;
}

bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb,
        ogs_sbi_request_t *request, void *data)
{
    (void)client;
    (void)client_cb;
    (void)data;
    if (num_notified < MAX_SENT) {
        notified[num_notified].method = request->h.method ? ogs_strdup(request->h.method) : NULL;
        notified[num_notified].uri = request->h.uri ? ogs_strdup(request->h.uri) : NULL;
        notified[num_notified].content = request->http.content ? ogs_strdup(request->http.content) : NULL;
        num_notified++;
    }
    /* the request stays with the caller, as it does when it goes to the client */
    return true;
}

/* ---- Nmbsmf_TMGI ---- */

#define TMGI_PATH "/nmbsmf-tmgi/v1/tmgi"

/* One TMGI allocated through the API; its JSON object (mbsServiceId and plmnId) is copied to \p tmgi_json */
static bool allocate_one(char *tmgi_json, size_t size, char *expiration, size_t exp_size)
{
    cJSON *json, *list, *first, *exp;
    char *printed;

    drive("POST", TMGI_PATH, NULL, "{\"tmgiNumber\":1}", NULL, NULL);
    if (answer.status != OGS_SBI_HTTP_STATUS_OK) return false;
    json = answer_json();
    if (!json) return false;
    list = cJSON_GetObjectItem(json, "tmgiList");
    first = list ? cJSON_GetArrayItem(list, 0) : NULL;
    exp = cJSON_GetObjectItem(json, "expirationTime");
    if (!first || !exp || !cJSON_IsString(exp)) { cJSON_Delete(json); return false; }
    printed = cJSON_PrintUnformatted(first);
    ogs_cpystrn(tmgi_json, printed, size);
    ogs_cpystrn(expiration, exp->valuestring, exp_size);
    cJSON_free(printed);
    cJSON_Delete(json);
    return true;
}

static void deallocate_list(const char *tmgi_list_json)
{
    drive("DELETE", TMGI_PATH, NULL, NULL, "tmgi-list", tmgi_list_json);
}

static void cleanup_tmgis(void)
{
    smf_tmgi_deallocate_all();
}

/*
 * - TS 29.532 V19.3.0 Table 6.1.3.1-1: "TMGI collection | /tmgi | POST | Allocate |"
 */
static void test_a74b44b1e33e_52f073ac21fa_5f1ab466958b_8027f4bea15f_post_on_the_tmgi_collection_is_the_allocate(void)
{
    int before = smf_tmgi_count();

    drive("POST", TMGI_PATH, NULL, "{\"tmgiNumber\":2}", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
    CHECK(smf_tmgi_count() == before + 2);
    cleanup_tmgis();
}

/*
 * - TS 29.532 V19.3.0 Table 6.1.3.1-1: "TMGI collection | /tmgi | DELETE | Deallocate |"
 * - TS 29.532 V19.3.0 Table 6.1.3.2.3.2-3: "n/a | | | 204 No Content | This case represents a successful deletion of TMGI list."
 */
static void test_0538241d2ddb_d421fb324e33_delete_on_the_tmgi_collection_is_the_deallocate(void)
{
    char tmgi[256], expiration[64], list[300];
    int before = smf_tmgi_count();

    CHECK(allocate_one(tmgi, sizeof(tmgi), expiration, sizeof(expiration)));
    CHECK(smf_tmgi_count() == before + 1);
    snprintf(list, sizeof(list), "[%s]", tmgi);
    deallocate_list(list);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(smf_tmgi_count() == before);
    cleanup_tmgis();
}

static void test_0735a4a372f6_7fc78bdf5320_a_successful_deallocation_answers_204_with_no_body(void)
{
    char tmgi[256], expiration[64], list[300];

    CHECK(allocate_one(tmgi, sizeof(tmgi), expiration, sizeof(expiration)));
    snprintf(list, sizeof(list), "[%s]", tmgi);
    deallocate_list(list);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(answer.body == NULL);
    cleanup_tmgis();
}


/* the first TMGI of the answer is the allocated one; true when the answer is a 200 with the TmgiAllocated of its description */
static int answer_tmgi_count(void)
{
    cJSON *json = answer_json(), *list;
    int n = 0;

    if (json && (list = cJSON_GetObjectItem(json, "tmgiList")) && cJSON_IsArray(list))
        n = cJSON_GetArraySize(list);
    if (json) cJSON_Delete(json);
    return n;
}

static bool answer_has_string(const char *key, char *out, size_t size)
{
    cJSON *json = answer_json(), *item;
    bool ok = false;

    if (json && (item = cJSON_GetObjectItem(json, key)) && cJSON_IsString(item)) {
        ogs_cpystrn(out, item->valuestring, size);
        ok = true;
    }
    if (json) cJSON_Delete(json);
    return ok;
}

/*
 * - TS 29.532 V19.3.0 Table 6.1.6.2.3-1: "nid | Nid | O | 0..1 | When present, this IE shall contain the NID, which together with the PLMN ID included in the TMGIs, identifies the SNPN which allocated the TMGIs. (see 3GPP TS 23.003 [7] and 3GPP TS 23.501 [8] clause 5.30.2.1). |"
 * The MB-SMF of this test is configured as the MB-SMF of an SNPN (smf.nid).
 */
static void test_03b51354555b_the_allocated_tmgis_carry_the_nid_of_the_snpn_of_the_mb_smf(void)
{
    char nid[32];

    CHECK_STR("0123456789A", smf_own_nid());
    drive("POST", TMGI_PATH, NULL, "{\"tmgiNumber\":1}", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
    CHECK(answer_has_string("nid", nid, sizeof(nid)));
    CHECK_STR("0123456789A", nid);
    cleanup_tmgis();
}

/*
 * - TS 29.532 V19.3.0 Table 6.1.6.2.2-1: "tmgiNumber | integer | C | 0..1 | This IE shall be present if TMGI allocation is requested. When present, this IE shall indicate the number of TMGIs requested to be allocated. Minimum: 1. Maximum: 255. |"
 */
static void test_983656e4dc0a_tmgi_number_is_taken_from_1_to_255(void)
{
    drive("POST", TMGI_PATH, NULL, "{\"tmgiNumber\":3}", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
    CHECK(answer_tmgi_count() == 3);
    cleanup_tmgis();

    drive("POST", TMGI_PATH, NULL, "{\"tmgiNumber\":255}", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
    CHECK(answer_tmgi_count() == 255);
    cleanup_tmgis();

    drive("POST", TMGI_PATH, NULL, "{\"tmgiNumber\":256}", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_FORBIDDEN);
    CHECK(smf_tmgi_count() == 0);
}

/*
 * - TS 29.532 V19.3.0 Table 6.1.3.2.3.1-3: “ProblemDetails | O | 0..1 | 403 Forbidden | When used to represent an unsuccessful TMGI allocation or TMGI refreshment, the "cause" attribute of the "ProblemDetails" may be used to include one of the following application error codes: - MANDATORY_IE_INCORRECT, if the required TMGI number for TMGI allocation is not valid.”
 */
static void test_aacc007eea8f_4e7bf6b036f8_an_invalid_tmgi_number_is_a_403_with_mandatory_ie_incorrect(void)
{
    static const char *bodies[] = { "{\"tmgiNumber\":0}", "{\"tmgiNumber\":256}", "{\"tmgiNumber\":1000}" };
    size_t i;

    for (i = 0; i < sizeof(bodies) / sizeof(bodies[0]); i++) {
        drive("POST", TMGI_PATH, NULL, bodies[i], NULL, NULL);
        CHECK(answer.status == OGS_SBI_HTTP_STATUS_FORBIDDEN);
        CHECK_STR("MANDATORY_IE_INCORRECT", json_cause());
        CHECK(smf_tmgi_count() == 0);
    }
}

/*
 * - TS 29.532 V19.3.0 Table 6.1.3.2.3.1-2: "TmgiAllocate | M | 1 | Representation of one or more TMGIs to be allocated by the MB-SMF. The Request Body shall contain: - the requested number of TMGIs (one or more), if TMGIs are requested to be allocated; or - a list of TMGIs, if the expiration time of previously allocated TMGI(s) needs to be refreshed."
 */
static void test_9c1bc879e4cb_52f073ac21fa_the_request_body_has_the_number_of_tmgis_or_a_list_of_them(void)
{
    char tmgi[256], expiration[64], body[320];

    drive("POST", TMGI_PATH, NULL, "{}", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("MANDATORY_IE_MISSING", json_cause());
    CHECK(smf_tmgi_count() == 0);

    drive("POST", TMGI_PATH, NULL, "{\"tmgiNumber\":1}", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
    cleanup_tmgis();

    CHECK(allocate_one(tmgi, sizeof(tmgi), expiration, sizeof(expiration)));
    snprintf(body, sizeof(body), "{\"tmgiList\":[%s]}", tmgi);
    drive("POST", TMGI_PATH, NULL, body, NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
    cleanup_tmgis();
}

/*
 * - TS 29.532 V19.3.0 Table 6.1.6.2.2-1: "tmgiList | array(Tmgi) | C | 1..N | This IE shall be present if the expiration time of previously allocated TMGIs needs to be refreshed. When present, this IE shall contain the list of TMGI(s) to be refreshed. |"
 */
static void test_603851942539_b753138e875d_the_tmgi_list_refreshes_the_expiration_time_of_the_tmgis(void)
{
    char tmgi[256], expiration[64], body[320], later[64];
    ogs_tmgi_t *held;
    char *soon;
    ogs_time_t expiry = 0, wanted;

    CHECK(allocate_one(tmgi, sizeof(tmgi), expiration, sizeof(expiration)));
    held = ogs_list_last(&smf_self()->tmgi_list);
    CHECK(held != NULL);
    if (!held) return;

    /* the TMGI is held with a nearer expiry than the validity of the MB-SMF */
    soon = smf_tmgi_gen_expiration_time(100);
    ogs_free(held->expiration_time);
    held->expiration_time = soon;

    snprintf(body, sizeof(body), "{\"tmgiList\":[%s]}", tmgi);
    wanted = ogs_time_now() + ogs_time_from_sec(600);
    drive("POST", TMGI_PATH, NULL, body, NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
    CHECK(answer_tmgi_count() == 1);
    CHECK(held->expiration_time && ogs_sbi_time_from_string(&expiry, held->expiration_time));
    CHECK(expiry > wanted - ogs_time_from_sec(3) && expiry < wanted + ogs_time_from_sec(3));
    CHECK(answer_has_string("expirationTime", later, sizeof(later)));
    CHECK_STR(held->expiration_time, later);
    cleanup_tmgis();

    /* a TMGI that the MB-SMF does not hold is not refreshed and not made */
    drive("POST", TMGI_PATH, NULL,
            "{\"tmgiList\":[{\"mbsServiceId\":\"ABCDEF\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}]}", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK(smf_tmgi_count() == 0);
}

/*
 * - TS 29.532 V19.3.0 Table 6.1.3.2.3.1-3: “ProblemDetails | O | 0..1 | 404 Not Found | When used to represent an unsuccessful TMGI allocation or TMGI refreshment, the "cause" attribute of the "ProblemDetails" may be used to include one of the following application error codes: - UNKNOWN_TMGI, if the TMGI to be refreshed is expired or not found in the MB-SMF.”
 */
static void test_ed40261e0ac6_a_tmgi_to_refresh_that_is_unknown_or_expired_is_a_404_with_unknown_tmgi(void)
{
    char tmgi[256], expiration[64], body[320];
    ogs_tmgi_t *held;

    drive("POST", TMGI_PATH, NULL,
            "{\"tmgiList\":[{\"mbsServiceId\":\"ABCDEF\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}]}", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK_STR("UNKNOWN_TMGI", json_cause());

    CHECK(allocate_one(tmgi, sizeof(tmgi), expiration, sizeof(expiration)));
    held = ogs_list_last(&smf_self()->tmgi_list);
    CHECK(held != NULL);
    if (!held) return;
    ogs_free(held->expiration_time);
    held->expiration_time = smf_tmgi_gen_expiration_time(-60);
    CHECK(smf_tmgi_is_expired(held));
    snprintf(body, sizeof(body), "{\"tmgiList\":[%s]}", tmgi);
    drive("POST", TMGI_PATH, NULL, body, NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK_STR("UNKNOWN_TMGI", json_cause());
    cleanup_tmgis();
}

/*
 * - TS 29.532 V19.3.0 Table 6.1.3.2.3.1-3: "TmgiAllocated | C | 1 | 200 OK | Successful allocation of one or more TMGI(s) and their expiration time. Alternatively, if the expiration time of the previously allocated TMGI(s) needs to be refreshed, the Response Body shall contain the list of the TMGI(s) and their new expiration time."
 */
static void test_bdeb1ea579aa_a7ac339ee8cb_the_200_holds_the_tmgis_and_their_expiration_time_for_an_allocation_and_a_refresh(void)
{
    char tmgi[256], expiration[64], body[320], refreshed[64];

    drive("POST", TMGI_PATH, NULL, "{\"tmgiNumber\":2}", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
    CHECK(answer_tmgi_count() == 2);
    CHECK(answer_has_string("expirationTime", expiration, sizeof(expiration)));
    cleanup_tmgis();

    CHECK(allocate_one(tmgi, sizeof(tmgi), expiration, sizeof(expiration)));
    snprintf(body, sizeof(body), "{\"tmgiList\":[%s]}", tmgi);
    drive("POST", TMGI_PATH, NULL, body, NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
    CHECK(answer_tmgi_count() == 1);
    CHECK(answer_has_string("expirationTime", refreshed, sizeof(refreshed)));
    cleanup_tmgis();
}

/*
 * - TS 29.532 V19.3.0 Table 6.1.6.2.3-1: "expirationTime | DateTime | M | 1 | Expiration time (in UTC) for the allocated TMGI(s). (NOTE) |"
 */
static void test_d9f832e75bc4_the_expiration_time_is_a_utc_date_time_of_the_validity_of_the_mb_smf(void)
{
    char expiration[64];
    ogs_time_t expiry = 0, wanted;

    wanted = ogs_time_now() + ogs_time_from_sec(600);
    drive("POST", TMGI_PATH, NULL, "{\"tmgiNumber\":1}", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
    CHECK(answer_has_string("expirationTime", expiration, sizeof(expiration)));
    CHECK(strlen(expiration) > 1 && expiration[strlen(expiration) - 1] == 'Z');
    CHECK(ogs_sbi_time_from_string(&expiry, expiration));
    CHECK(expiry > wanted - ogs_time_from_sec(3) && expiry < wanted + ogs_time_from_sec(3));
    cleanup_tmgis();
}

/*
 * - TS 29.532 V19.3.0 Table 6.1.6.2.3-1: "tmgiList | array(Tmgi) | M | 1..N | One or more TMGIs allocated by MB-SMF. (NOTE) |"
 */
static void test_e93bbb0bc877_the_tmgi_allocated_always_has_a_tmgi_list_of_one_or_more(void)
{
    char tmgi[256], expiration[64], body[320];

    drive("POST", TMGI_PATH, NULL, "{\"tmgiNumber\":1}", NULL, NULL);
    CHECK(answer_tmgi_count() >= 1);
    cleanup_tmgis();

    CHECK(allocate_one(tmgi, sizeof(tmgi), expiration, sizeof(expiration)));
    snprintf(body, sizeof(body), "{\"tmgiList\":[%s]}", tmgi);
    drive("POST", TMGI_PATH, NULL, body, NULL, NULL);
    CHECK(answer_tmgi_count() >= 1);
    cleanup_tmgis();
}

/*
 * - TS 29.532 V19.3.0 clause 5.2.2.2.1: "On success, the MB-SMF shall return a 200 OK response with a content (TmgiAllocated data structure), which contains the allocated TMGI(s) and their expiration time, i.e. one expiration time for all TMGIs."
 */
static void test_9821c1957576_one_expiration_time_goes_with_all_the_allocated_tmgis(void)
{
    char expiration[64];
    ogs_tmgi_t *tmgi;
    int held = 0;

    drive("POST", TMGI_PATH, NULL, "{\"tmgiNumber\":3}", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
    CHECK(answer_tmgi_count() == 3);
    CHECK(answer_has_string("expirationTime", expiration, sizeof(expiration)));
    ogs_list_for_each(&smf_self()->tmgi_list, tmgi) {
        held++;
        CHECK(tmgi->expiration_time != NULL);
        if (tmgi->expiration_time)
            CHECK_STR(expiration, tmgi->expiration_time);
    }
    CHECK(held == 3);
    cleanup_tmgis();
}

/*
 * - TS 29.532 V19.3.0 Table 6.1.3.2.3.1-3: "Data type | P | Cardinality | Response codes | Description"
 * - TS 29.532 V19.3.0 Table 6.1.3.2.3.1-2: "Data type | P | Cardinality | Description"
 * The request is a TmgiAllocate and the 200 a TmgiAllocated (TS29532_Nmbsmf_TMGI.yaml: required tmgiList and expirationTime).
 */
static void test_da5d30104855_0c4292410227_post_takes_a_tmgi_allocate_and_answers_a_tmgi_allocated(void)
{
    cJSON *json, *list, *tmgi, *plmn;

    drive("POST", TMGI_PATH, NULL, "{\"tmgiNumber\":2}", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
    CHECK(answer.content_type && strstr(answer.content_type, "application/json"));
    json = answer_json();
    CHECK(json != NULL);
    if (json) {
        list = cJSON_GetObjectItem(json, "tmgiList");
        CHECK(list && cJSON_IsArray(list) && cJSON_GetArraySize(list) == 2);
        CHECK(cJSON_GetObjectItem(json, "expirationTime") != NULL);
        tmgi = list ? cJSON_GetArrayItem(list, 0) : NULL;
        CHECK(tmgi && cJSON_IsString(cJSON_GetObjectItem(tmgi, "mbsServiceId")));
        plmn = tmgi ? cJSON_GetObjectItem(tmgi, "plmnId") : NULL;
        CHECK(plmn && cJSON_IsString(cJSON_GetObjectItem(plmn, "mcc")) && cJSON_IsString(cJSON_GetObjectItem(plmn, "mnc")));
        cJSON_Delete(json);
    }
    cleanup_tmgis();
}

/*
 * - TS 29.532 V19.3.0 Table 6.1.3.2.3.1-1: "n/a | | | | |"
 * The POST has no query parameter: one that comes with the request is refused and nothing is allocated.
 */
static void test_e8fe5b144547_post_on_the_tmgi_collection_has_no_query_parameter(void)
{
    drive("POST", TMGI_PATH, NULL, "{\"tmgiNumber\":1}", "no-such-parameter", "1");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("INVALID_QUERY_PARAM", json_cause());
    CHECK(smf_tmgi_count() == 0);
    drive("POST", TMGI_PATH, NULL, "{\"tmgiNumber\":1}", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
    cleanup_tmgis();
}

/*
 * - TS 29.532 V19.3.0 Table 6.1.3.2.3.2-1: "tmgi-list | array(Tmgi) | M | 1..N | The list of the TMGIs, which shall be deallocated by MB-SMF. |"
 */
static void test_47dfc5fc5681_a_delete_without_the_tmgi_list_is_refused(void)
{
    char tmgi[256], expiration[64];

    CHECK(allocate_one(tmgi, sizeof(tmgi), expiration, sizeof(expiration)));
    drive("DELETE", TMGI_PATH, NULL, NULL, NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("MANDATORY_QUERY_PARAM_MISSING", json_cause());
    CHECK(smf_tmgi_count() == 1);
    cleanup_tmgis();
}

/*
 * - TS 29.532 V19.3.0 clause 6.1.3.2.3.2: "This method shall support the URI query parameters specified in table 6.1.3.2.3.2-1."
 */
static void test_8741a17b93df_e4d193127bbb_the_delete_takes_the_tmgi_list_as_a_query_parameter(void)
{
    char tmgi[256], expiration[64], list[300];
    int before = smf_tmgi_count();

    CHECK(allocate_one(tmgi, sizeof(tmgi), expiration, sizeof(expiration)));
    CHECK(allocate_one(tmgi, sizeof(tmgi), expiration, sizeof(expiration)));
    CHECK(smf_tmgi_count() == before + 2);
    snprintf(list, sizeof(list), "[%s]", tmgi);
    deallocate_list(list);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(smf_tmgi_count() == before + 1);    /* the one that tmgi-list names, not the other */
    cleanup_tmgis();
}

/*
 * - TS 29.532 V19.3.0 Table 6.1.3.2.3.2-3: “ProblemDetails | O | 0..1 | 404 Not Found | When used to represent an unsuccessful deletion of TMGI, the "cause" attribute of the "ProblemDetails" may be used to include one of the following application error codes: - UNKNOWN_TMGI, if the TMGI to be deleted is not found in MB-SMF.”
 */
static void test_962d3b7e1c6a_c1d3d6191f56_a_tmgi_to_delete_that_is_not_found_is_a_404_with_unknown_tmgi_and_none_is_removed(void)
{
    char tmgi[256], expiration[64], list[400];

    CHECK(allocate_one(tmgi, sizeof(tmgi), expiration, sizeof(expiration)));
    snprintf(list, sizeof(list), "[%s,{\"mbsServiceId\":\"ABCDEF\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}]", tmgi);
    deallocate_list(list);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK_STR("UNKNOWN_TMGI", json_cause());
    CHECK(smf_tmgi_count() == 1);
    cleanup_tmgis();
}

/*
 * - TS 29.532 V19.3.0 clause 6.1.3.2.3.2: "This method shall support the request data structures specified in table 6.1.3.3.3.2-2 and the response data structures and response codes specified in table 6.1.3.2.3.2-3."
 * The request has no body ("n/a"); the answers are the 204 without a body and the 404.
 */
static void test_957699f526f8_the_delete_has_no_request_body_and_answers_204_or_404(void)
{
    char tmgi[256], expiration[64], list[300];

    CHECK(allocate_one(tmgi, sizeof(tmgi), expiration, sizeof(expiration)));
    snprintf(list, sizeof(list), "[%s]", tmgi);
    deallocate_list(list);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(answer.body == NULL);
    deallocate_list(list);                    /* gone now */
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    cleanup_tmgis();
}

/*
 * - TS 29.532 V19.3.0 clause 6.1.3.2.1: "This resource represents the collection of the individual TMGI values that can be assigned by the MB-SMF."
 */
static void test_a66ab21d8d0f_the_collection_holds_the_tmgis_that_the_mb_smf_assigned(void)
{
    ogs_tmgi_t *tmgi;
    int n = 0;

    drive("POST", TMGI_PATH, NULL, "{\"tmgiNumber\":3}", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
    CHECK(smf_tmgi_count() == 3);
    ogs_list_for_each(&smf_self()->tmgi_list, tmgi) {
        ogs_tmgi_t *other;

        n++;
        CHECK(smf_tmgi_find_by_tmgi(tmgi) == tmgi);
        CHECK(ogs_plmn_id_mcc(&tmgi->plmn_id) == 1 && ogs_plmn_id_mnc(&tmgi->plmn_id) == 1);    /* the PLMN of the MB-SMF */
        ogs_list_for_each(&smf_self()->tmgi_list, other)
            CHECK(other == tmgi || strcmp(other->mbs_service_id, tmgi->mbs_service_id) != 0);   /* each value once */
    }
    CHECK(n == 3);
    cleanup_tmgis();
}

/*
 * - TS 29.532 V19.3.0 clause 6.1.3.2.1: "This resource is modelled with the Collection resource archetype (see clause C.2 of 3GPP TS 29.501 [5])."
 * - TS 29.532 V19.3.0 Table 6.1.3.1-1: "TMGI collection | /tmgi | POST | Allocate |"
 * The collection offers the two methods of the overview table: PATCH is answered 405 with the Allow header, the methods
 * that the API has nowhere are not implemented.
 */
static void test_996252eff7c8_the_tmgi_collection_offers_post_and_delete_only(void)
{
    drive("PATCH", TMGI_PATH, NULL, NULL, NULL, NULL);
    CHECK(answer.status == 405);
    CHECK(answer.allow && strstr(answer.allow, "POST") && strstr(answer.allow, "DELETE"));
    /* the other methods are not ones of the API at all */
    drive("PUT", TMGI_PATH, NULL, NULL, NULL, NULL);
    CHECK(answer.status == 501);
    drive("GET", TMGI_PATH, NULL, NULL, NULL, NULL);
    CHECK(answer.status == 501);
    CHECK(smf_tmgi_count() == 0);
}

/*
 * - TS 29.532 V19.3.0 clause 6.1.3.1: "Figure 6.1.3.1-1 describes the resource URI structure of the Nmbsmf_TMGI API."
 * The structure is {apiRoot}/nmbsmf-tmgi/<apiVersion>/tmgi: v1 is served, another version and a deeper path are not.
 */
static void test_54885f1aef60_the_resource_uri_structure_is_nmbsmf_tmgi_api_version_tmgi(void)
{
    drive("POST", "/nmbsmf-tmgi/v1/tmgi", NULL, "{\"tmgiNumber\":1}", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
    cleanup_tmgis();

    drive("POST", "/nmbsmf-tmgi/v2/tmgi", NULL, "{\"tmgiNumber\":1}", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(smf_tmgi_count() == 0);

    drive("POST", "/nmbsmf-tmgi/v1/tmgi/extra", NULL, "{\"tmgiNumber\":1}", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK(smf_tmgi_count() == 0);
}

/*
 * - TS 29.532 V19.3.0 Table 6.1.3.2.2-1: "apiRoot | string | See clause 6.1.1"
 * The apiRoot is the scheme and authority of the SBI server of the configuration; the resource is under it.
 */
static void test_109556b692bc_the_tmgi_collection_is_served_under_the_api_root_of_the_server(void)
{
    ogs_sbi_server_t *server = ogs_list_first(&ogs_sbi_self()->server_list);
    ogs_sbi_header_t header;
    char *uri;

    CHECK(server != NULL);
    if (!server) return;
    memset(&header, 0, sizeof(header));
    header.service.name = (char *)OGS_SBI_SERVICE_NAME_NMBSMF_TMGI;
    header.api.version = (char *)OGS_SBI_API_V1;
    header.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_TMGI;
    uri = ogs_sbi_server_uri(server, &header);
    CHECK_STR("http://127.0.0.4:7777/nmbsmf-tmgi/v1/tmgi", uri);
    ogs_free(uri);
}

/* ---- Nmbsmf_MBSSession: the status subscriptions of MBS sessions ---- */

#define SUBSCS_PATH "/nmbsmf-mbssession/v1/mbs-sessions/subscriptions"
#define NOTIFY_URI "http://127.0.91.50:9000/notify"

/* A broadcast MBS session as the Create handler leaves it, for the requests that name it by its TMGI */
static smf_mbs_sess_t *new_session(void)
{
    char *expiration = smf_tmgi_gen_expiration_time(60);
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(expiration);
    smf_mbs_sess_t *mbs_sess;

    ogs_free(expiration);
    if (!tmgi) return NULL;
    mbs_sess = smf_mbs_sess_create(tmgi, true, NULL, "BROADCAST", NULL, NULL, false, NULL);
    if (!mbs_sess) return NULL;
    ogs_list_init(&mbs_sess->mbs_qos_flow_list);
    ogs_list_init(&mbs_sess->mbs_fsa_id_list);
    smf_mbs_sess_create_mbs_data_forwarding(mbs_sess);
    return mbs_sess;
}

/* The StatusSubscribeReqData for \p mbs_sess; a member is left out when its name is \p drop */
static char *subscribe_body(smf_mbs_sess_t *mbs_sess, const char *drop)
{
    char *id = ogs_msprintf("{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}",
            mbs_sess->tmgi->mbs_service_id);
    char *body = ogs_msprintf("{\"subscription\":{%s%s,%s%s}}",
            drop && !strcmp(drop, "mbsSessionId") ? "" : "\"mbsSessionId\":",
            drop && !strcmp(drop, "mbsSessionId") ? "\"x\":1" : id,
            drop && !strcmp(drop, "eventList") ? "\"x\":2," : "\"eventList\":[{\"eventType\":\"BROADCAST_DELIVERY_STATUS\"}],",
            drop && !strcmp(drop, "notifyUri") ? "\"x\":3" : "\"notifyUri\":\"" NOTIFY_URI "\",\"nfcInstanceId\":\"2f0d1d6c-9b5e-4a43-8c9e-6a3f4a0c1b11\"");

    ogs_free(id);
    return body;
}

/* the id of the subscription that the Location of the 201 names */
static const char *location_id(void)
{
    const char *last = answer.location ? strrchr(answer.location, '/') : NULL;

    return last ? last + 1 : NULL;
}

static smf_mbs_subsc_t *subscribe_ok(smf_mbs_sess_t *mbs_sess)
{
    char *body = subscribe_body(mbs_sess, NULL);

    drive("POST", SUBSCS_PATH, NULL, body, NULL, NULL);
    ogs_free(body);
    return answer.status == OGS_SBI_HTTP_STATUS_CREATED && location_id() ? smf_mbs_subsc_find_by_id(location_id()) : NULL;
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.3.4.3.1-5: "Location | string | M | 1 | Contains the URI of the newly created resource, according to the structure: {apiRoot}/nmbsmf-mbssession/<apiVersion>/mbs-sessions/subscriptions/{subscriptionId}"
 * - TS 29.532 V19.3.0 Table 6.2.3.4.3.1-3: "StatusSubscribeRspData | M | 1 | 201 Created | Data within the StatusSubscribe Response"
 */
static void test_26265f0ef4b7_eecea3a80d54_93b2800ae691_bd0499e751ff_59f6cacbe11d_1bc5781afc09_post_on_the_subscriptions_creates_one_and_answers_201_with_its_location_and_data(void)
{
    smf_mbs_sess_t *mbs_sess = new_session();
    smf_mbs_subsc_t *subsc;
    cJSON *json;
    char *expected;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    subsc = subscribe_ok(mbs_sess);
    CHECK(subsc != NULL);
    if (!subsc) return;
    expected = ogs_msprintf("http://127.0.0.4:7777/nmbsmf-mbssession/v1/mbs-sessions/subscriptions/%s", subsc->id);
    CHECK_STR(expected, answer.location);
    ogs_free(expected);
    json = answer_json();
    CHECK(json && cJSON_GetObjectItem(json, "subscription") != NULL);
    if (json) cJSON_Delete(json);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.3.4.3.1-1: "n/a | | | | |"
 */
static void test_08277d96c7cf_post_on_the_subscriptions_has_no_query_parameter(void)
{
    smf_mbs_sess_t *mbs_sess = new_session();
    char *body;
    int before = ogs_list_count(&smf_self()->smf_mbs_subsc_list);

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    body = subscribe_body(mbs_sess, NULL);
    drive("POST", SUBSCS_PATH, NULL, body, "no-such-parameter", "1");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("INVALID_QUERY_PARAM", json_cause());
    CHECK(ogs_list_count(&smf_self()->smf_mbs_subsc_list) == before);
    drive("POST", SUBSCS_PATH, NULL, body, NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    ogs_free(body);
}

/*
 * - TS 29.532 V19.3.0 clause 6.2.3.4.3.1: "This method creates an individual subscription resource for an MBS session in the MB-SMF with StatusSubscribe service operation."
 */
static void test_23749ebd09c9_post_creates_an_individual_status_subscription_for_the_mbs_session(void)
{
    smf_mbs_sess_t *mbs_sess = new_session();
    smf_mbs_subsc_t *subsc;
    int before = ogs_list_count(&smf_self()->smf_mbs_subsc_list);

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    subsc = subscribe_ok(mbs_sess);
    CHECK(subsc != NULL);
    CHECK(ogs_list_count(&smf_self()->smf_mbs_subsc_list) == before + 1);
    if (subsc) {
        CHECK(subsc->mbs_sess_id == mbs_sess->id);
        CHECK_STR(NOTIFY_URI, subsc->notify_uri);
    }
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.3.4.2-1: "apiRoot | string | See clause 6.2.1"
 * The collection of the subscriptions is served at /mbs-sessions/subscriptions; its other methods are answered 405.
 */
static void test_7fc508d96c68_the_subscriptions_collection_is_routed_and_post_creates(void)
{
    smf_mbs_sess_t *mbs_sess = new_session();
    char *body;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    body = subscribe_body(mbs_sess, NULL);
    drive("POST", SUBSCS_PATH, NULL, body, NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    drive("PATCH", SUBSCS_PATH, "application/json-patch+json", "[]", NULL, NULL);
    CHECK(answer.status == 405);
    CHECK(answer.allow && strstr(answer.allow, "POST"));
    ogs_free(body);
}

/*
 * - TS 29.532 V19.3.0 clause 5.3.2.6.2: "the Notification URI, indicating the address where the MB-SMF shall send the MBS session status notifications; and"
 */
static void test_2676d858537c_a_subscription_has_its_mbs_session_id_event_list_and_notification_uri(void)
{
    static const char *mandatory[] = { "mbsSessionId", "eventList", "notifyUri" };
    smf_mbs_sess_t *mbs_sess = new_session();
    smf_mbs_subsc_t *subsc;
    size_t i;
    int before;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    before = ogs_list_count(&smf_self()->smf_mbs_subsc_list);
    for (i = 0; i < sizeof(mandatory) / sizeof(mandatory[0]); i++) {
        char *body = subscribe_body(mbs_sess, mandatory[i]);

        drive("POST", SUBSCS_PATH, NULL, body, NULL, NULL);
        ogs_free(body);
        CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
        /* the IE is named by the MB-SMF, or the body is refused as malformed when the model cannot be read without it */
        CHECK(!strcmp(json_cause(), "MANDATORY_IE_MISSING") || !strcmp(json_cause(), "INVALID_MSG_FORMAT"));
    }
    CHECK(ogs_list_count(&smf_self()->smf_mbs_subsc_list) == before);

    /* the NF instance id of the subscribing NF is kept with the subscription */
    subsc = subscribe_ok(mbs_sess);
    CHECK(subsc != NULL);
    if (subsc)
        CHECK_STR("2f0d1d6c-9b5e-4a43-8c9e-6a3f4a0c1b11", subsc->nf_instance_id);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.3.4.3.1-3: “ProblemDetails | O | 0..1 | 404 Not Found | When used to represent an unsuccessful subscription to MBS session, the "cause" attribute of the "ProblemDetails" may be used to include one of the following application error codes: - UNKNOWN_MBS_SESSION, if the indicated MBS session is not found in the MB-SMF. - UNKNOWN_MBS_SERVICE_AREA, if the requested MBS Area Session ID is not found for a location dependent MBS session.”
 */
static void test_52a803154758_36b6f78a4b6a_a_subscription_to_an_unknown_mbs_session_is_a_404_with_unknown_mbs_session(void)
{
    drive("POST", SUBSCS_PATH, NULL,
            "{\"subscription\":{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"123456\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}},"
            "\"eventList\":[{\"eventType\":\"BROADCAST_DELIVERY_STATUS\"}],\"notifyUri\":\"" NOTIFY_URI "\"}}", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK_STR("UNKNOWN_MBS_SESSION", json_cause());
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.3.5.3.2-3: "n/a | | | 204 No Content | Successful deletion"
 */
static void test_5d3cfe91204d_6b58923269e4_6889e91e396f_66d63c5355b4_f537c48f15a9_3ecb616d1ab8_delete_on_the_subscription_is_the_status_unsubscribe_and_answers_204(void)
{
    smf_mbs_sess_t *mbs_sess = new_session();
    smf_mbs_subsc_t *subsc;
    char *path, *id;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    subsc = subscribe_ok(mbs_sess);
    CHECK(subsc != NULL);
    if (!subsc) return;
    id = ogs_strdup(subsc->id);
    path = ogs_msprintf(SUBSCS_PATH "/%s", id);
    drive("DELETE", path, NULL, NULL, NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(answer.body == NULL);
    CHECK(smf_mbs_subsc_find_by_id(id) == NULL);
    drive("DELETE", path, NULL, NULL, NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    ogs_free(path);
    ogs_free(id);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.3.5.3.1-3: "MbsSessionSubscription | M | 1 | 200 OK | Upon success, a response body shall be returned containing the updated Status Subscription."
 * - TS 29.532 V19.3.0 clause 5.3.2.6.3: "The following information may be requested to be modified with array(PatchItem) structure (see Table 6.2.3.5.3.1-2): - Notification URI (callback URI), indicating the address where the MB-SMF shall send the notifications;"
 */
static void test_6b1204b2035b_411f8dbfce6b_368401813cd4_1bc5781afc09_a_patch_of_the_subscription_answers_200_with_the_modified_subscription(void)
{
    smf_mbs_sess_t *mbs_sess = new_session();
    smf_mbs_subsc_t *subsc;
    char *path;
    cJSON *json;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    subsc = subscribe_ok(mbs_sess);
    CHECK(subsc != NULL);
    if (!subsc) return;
    path = ogs_msprintf(SUBSCS_PATH "/%s", subsc->id);
    drive("PATCH", path, "application/json-patch+json",
            "[{\"op\":\"replace\",\"path\":\"/notifyUri\",\"value\":\"http://127.0.91.51:9100/other\"},"
            "{\"op\":\"add\",\"path\":\"/expiryTime\",\"value\":\"2099-01-01T00:00:00Z\"}]", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
    json = answer_json();
    CHECK(json != NULL);
    if (json) {
        cJSON *exp = cJSON_GetObjectItem(json, "expiryTime");

        CHECK(exp && cJSON_IsString(exp) && !strcmp(exp->valuestring, "2099-01-01T00:00:00Z"));
        CHECK(cJSON_GetObjectItem(json, "mbsSessionId") != NULL);
        cJSON_Delete(json);
    }
    CHECK_STR("http://127.0.91.51:9100/other", subsc->notify_uri);
    ogs_free(path);
}

/*
 * - TS 29.532 V19.3.0 clause 5.3.2.6.3: "The following information may be requested to be modified with array(PatchItem) structure (see Table 6.2.3.5.3.1-2): - Notification URI (callback URI), indicating the address where the MB-SMF shall send the notifications;"
 */
static void test_4a2125a56dd0_6f2d940b5912_the_notification_uri_of_a_subscription_can_be_modified_but_its_session_id_cannot(void)
{
    smf_mbs_sess_t *mbs_sess = new_session();
    smf_mbs_subsc_t *subsc;
    char *path;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    subsc = subscribe_ok(mbs_sess);
    CHECK(subsc != NULL);
    if (!subsc) return;
    path = ogs_msprintf(SUBSCS_PATH "/%s", subsc->id);
    drive("PATCH", path, "application/json-patch+json",
            "[{\"op\":\"replace\",\"path\":\"/mbsSessionId\",\"value\":{}}]", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_FORBIDDEN);
    CHECK_STR(NOTIFY_URI, subsc->notify_uri);
    drive("PATCH", path, "application/json-patch+json",
            "[{\"op\":\"replace\",\"path\":\"/notifyUri\",\"value\":\"http://127.0.91.52:9200/new\"}]", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
    CHECK_STR("http://127.0.91.52:9200/new", subsc->notify_uri);
    ogs_free(path);
}

/* ---- Nmbsmf_MBSSession: the MBS sessions ---- */

#define SESSIONS_PATH "/nmbsmf-mbssession/v1/mbs-sessions"

/*
 * - TS 29.532 V19.3.0 Table 6.2.3.2.3.1-2: "CreateReqData | M | 1 | Representation of the MBS session to be created in the MB-SMF"
 */
static void test_6e52b4e2fcc4_a_create_without_the_create_req_data_is_refused(void)
{
    int sessions = ogs_list_count(&smf_self()->smf_mbs_sess_list);

    drive("POST", SESSIONS_PATH, NULL, NULL, NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    drive("POST", SESSIONS_PATH, NULL, "{}", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == sessions);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.3.2.3.1-1: "n/a | | | | |"
 * - TS 29.532 V19.3.0 Table 6.2.3.2.2-1: "apiRoot | string | See clause 6.2.1"
 * The collection has no query parameter, and it is served under the apiRoot of the SBI server.
 */
static void test_95c15c517c18_eaf35f00b8cd_the_mbs_sessions_collection_has_no_query_parameter_and_is_under_the_api_root(void)
{
    ogs_sbi_server_t *server = ogs_list_first(&ogs_sbi_self()->server_list);
    ogs_sbi_header_t header;
    char *uri;
    int sessions = ogs_list_count(&smf_self()->smf_mbs_sess_list);

    drive("POST", SESSIONS_PATH, NULL, "{}", "no-such-parameter", "1");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("INVALID_QUERY_PARAM", json_cause());
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == sessions);

    memset(&header, 0, sizeof(header));
    header.service.name = (char *)OGS_SBI_SERVICE_NAME_NMBSMF_MBS_SESSION;
    header.api.version = (char *)OGS_SBI_API_V1;
    header.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_MBS_SESSIONS;
    uri = ogs_sbi_server_uri(server, &header);
    CHECK_STR("http://127.0.0.4:7777" SESSIONS_PATH, uri);
    ogs_free(uri);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.3.2.3.1-3: “ProblemDetails | O | 0..1 | 404 Not Found | When used to represent an unsuccessful MBS session creation, the "cause" attribute of the "ProblemDetails" may be used to include one of the following application error codes: - UNKNOWN_TMGI, if the TMGI indicated in the mbsSessionId IE is not found in the MB-SMF. This application error shall not apply to a location dependent broadcast MBS session if, based on operator's policy, the MB-SMF shall accept a TMGI value allocated by another MB-SMF.”
 */
static void test_a4ebef4e97a6_9380fafcaafd_a_create_with_a_tmgi_that_is_not_held_is_a_404_with_unknown_tmgi(void)
{
    char *body = ogs_msprintf("{\"mbsSession\":{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"123456\","
            "\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}},\"tmgiAllocReq\":false,\"serviceType\":\"BROADCAST\","
            "\"snssai\":{\"sst\":1}}}");
    int sessions = ogs_list_count(&smf_self()->smf_mbs_sess_list);

    drive("POST", SESSIONS_PATH, NULL, body, NULL, NULL);
    ogs_free(body);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK_STR("UNKNOWN_TMGI", json_cause());
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == sessions);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.3.3.2-1: "mbsSessionRef | string | MBS session reference assigned by the MB-SMF during the Create service operation"
 * The individual resource is found by the mbsSessionRef that the MB-SMF assigned; another one is a 404 UNKNOWN_MBS_SESSION.
 */
static void test_26f9e4569f23_the_individual_session_is_found_by_the_reference_assigned_at_create(void)
{
    smf_mbs_sess_t *mbs_sess = new_session();
    char *path;

    CHECK(mbs_sess != NULL && mbs_sess->mbs_session_ref != NULL);
    if (!mbs_sess || !mbs_sess->mbs_session_ref) return;
    path = ogs_msprintf(SESSIONS_PATH "/%s", mbs_sess->mbs_session_ref);
    drive("PATCH", path, "application/json-patch+json", "[]", NULL, NULL);
    CHECK(answer.status != OGS_SBI_HTTP_STATUS_NOT_FOUND);
    ogs_free(path);
    drive("PATCH", SESSIONS_PATH "/no-such-reference", "application/json-patch+json", "[]", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK_STR("UNKNOWN_MBS_SESSION", json_cause());
}

static ogs_mbs_service_area_t *area_of_tacs(const char *tac1, const char *tac2)
{
    ogs_mbs_service_area_t *area = ogs_calloc(1, sizeof(*area));
    const char *tacs[2] = { tac1, tac2 };
    int i;

    area->tai_list = ogs_calloc(1, sizeof(*area->tai_list));
    for (i = 0; i < 2; i++) {
        ogs_tai_t *tai;
        if (!tacs[i]) continue;
        tai = ogs_calloc(1, sizeof(*tai));
        ogs_plmn_id_build(&tai->plmn_id, 1, 1, 2);
        tai->tac = ogs_strdup(tacs[i]);
        ogs_list_add(area->tai_list, tai);
    }
    return area;
}

static int session_tai_count(const smf_mbs_sess_t *mbs_sess)
{
    return mbs_sess->mbs_service_area && mbs_sess->mbs_service_area->tai_list ?
        ogs_list_count(mbs_sess->mbs_service_area->tai_list) : 0;
}

#define PATCH_ADD_AREA "[{\"op\":\"add\",\"path\":\"/mbsServiceArea\",\"value\":{\"taiList\":[" \
    "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"1\"}]}}]"
#define PATCH_ADD_TAI(tac) "[{\"op\":\"add\",\"path\":\"/mbsServiceArea/taiList/-\",\"value\":" \
    "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"" tac "\"}}]"

/*
 * - TS 29.532 V19.3.0 clause 5.3.2.3.1: “2a. On success, the MB-SMF shall return a "204 No Content" response.”
 * - TS 29.532 V19.3.0 Table 6.2.3.3.3.1-3: "n/a | | | 204 No Content | Successful response"
 * The PATCH of the individual MBS session is the Update: the service area of the session changes and the answer is a 204.
 */
static void test_16cfdf186577_3f9afca02d84_289df3592153_66a656a5ba24_38de1f4a9e95_a_patch_of_the_session_updates_it_and_answers_204(void)
{
    smf_mbs_sess_t *mbs_sess = new_session();
    char *path;

    CHECK(mbs_sess != NULL && mbs_sess->mbs_session_ref != NULL);
    if (!mbs_sess || !mbs_sess->mbs_session_ref) return;
    path = ogs_msprintf(SESSIONS_PATH "/%s", mbs_sess->mbs_session_ref);
    CHECK(session_tai_count(mbs_sess) == 0);
    drive("PATCH", path, "application/json-patch+json", PATCH_ADD_AREA, NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(answer.body == NULL);
    CHECK(session_tai_count(mbs_sess) == 1);
    drive("PATCH", path, "application/json-patch+json", PATCH_ADD_TAI("2"), NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(session_tai_count(mbs_sess) == 2);
    ogs_free(path);
}

/*
 * - TS 29.532 V19.3.0 clause 5.3.2.3.1: “2b. If the MBS service area received in the request cannot be entirely covered by the MB-SMF service area, the MB-SMF shall reduce the MBS service area to be within the MB-SMF service area and continue the Update service operation using the reduced MBS service area. In this case, the MB-SMF shall return a "200 OK" response and provide in the response the representation of the updated MBS session including the reduced MBS service area in the redMbsServArea attribute set to the part of the requested MBS service area that is within the MB-SMF service area in which the MBS session has been updated.”
 * - TS 29.532 V19.3.0 Table 6.2.3.3.3.1-3: "UpdateRspData | M | 1 | 200 OK | Successful update of the MBS session if additional information needs to be returned in the response."
 */
static void test_855f260f7699_ea6b2c080193_a_patch_beyond_the_mb_smf_service_area_answers_200_with_the_reduced_area(void)
{
    smf_mbs_sess_t *mbs_sess = new_session();
    ogs_mbs_service_area_t *saved = smf_self()->mbs_service_area;
    cJSON *json, *area, *tais, *tai;
    char *path;

    CHECK(mbs_sess != NULL && mbs_sess->mbs_session_ref != NULL);
    if (!mbs_sess || !mbs_sess->mbs_session_ref) return;
    path = ogs_msprintf(SESSIONS_PATH "/%s", mbs_sess->mbs_session_ref);
    drive("PATCH", path, "application/json-patch+json", PATCH_ADD_AREA, NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);

    smf_self()->mbs_service_area = area_of_tacs("1", NULL);          /* the MB-SMF serves TAC 1 only */
    drive("PATCH", path, "application/json-patch+json", PATCH_ADD_TAI("9"), NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
    json = answer_json();
    CHECK(json != NULL);
    if (json) {
        area = cJSON_GetObjectItem(json, "mbsSession");           /* the updated MBS session, with the reduced area */
        area = area ? cJSON_GetObjectItem(area, "redMbsServArea") : NULL;
        tais = area ? cJSON_GetObjectItem(area, "taiList") : NULL;
        tai = tais ? cJSON_GetArrayItem(tais, 0) : NULL;
        CHECK(tais && cJSON_GetArraySize(tais) == 1);
        CHECK(tai && cJSON_GetObjectItem(tai, "tac") && !strcmp(cJSON_GetObjectItem(tai, "tac")->valuestring, "1"));
        cJSON_Delete(json);
    }
    CHECK(session_tai_count(mbs_sess) == 1);                          /* the session was updated with the reduced area */
    smf_self()->mbs_service_area = saved;
    ogs_free(path);
}

/* ---- the NF profile of the MB-SMF (TS 29.510 NFProfile and MbSmfInfo) ---- */

/*
 * An NFProfile of an MB-SMF as TS29510_Nnrf_NFManagement.yaml (V19.8.0 cache) describes it: mbSmfInfoList is a map of
 * MbSmfInfo (minProperties 1) whose members are sNssaiInfoList (map of SnssaiMbSmfInfoItem: sNssai and dnnInfoList
 * required, dnnInfoList minItems 1), tmgiRangeList (map of TmgiRange: mbsServiceIdStart, mbsServiceIdEnd and plmnId
 * required, ids of six hexadecimal digits) and mbsSessionList (map of MbsSession).
 */
static const char *const mb_smf_profile_text =
    "{\"nfInstanceId\":\"4947a69a-f61b-4bc1-b9da-47c9c5d14b64\",\"nfType\":\"SMF\",\"nfStatus\":\"REGISTERED\","
    "\"mbSmfInfoList\":{\"mbsmf-info-with-a-key-of-32-chars-1\":{"
    "\"sNssaiInfoList\":{\"s1\":{\"sNssai\":{\"sst\":1,\"sd\":\"000001\"},\"dnnInfoList\":[{\"dnn\":\"internet\"},{\"dnn\":\"mbs\"}]}},"
    "\"tmgiRangeList\":{\"r1\":{\"mbsServiceIdStart\":\"000000\",\"mbsServiceIdEnd\":\"0000FF\","
    "\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}},"
    "\"mbsSessionList\":{\"m1\":{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000010\","
    "\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}}}}}}";

/* the profile of the text above, parsed by the SBI library and written again as the SMF would register it */
static cJSON *profile_roundtrip(void)
{
    cJSON *json = cJSON_Parse(mb_smf_profile_text), *back = NULL;
    OpenAPI_nf_profile_t *profile = json ? OpenAPI_nf_profile_parseFromJSON(json) : NULL;

    if (json) cJSON_Delete(json);
    if (!profile)
        return NULL;
    back = OpenAPI_nf_profile_convertToJSON(profile);
    OpenAPI_nf_profile_free(profile);
    return back;
}

static cJSON *first_mb_smf_info(cJSON *profile)
{
    cJSON *list = profile ? cJSON_GetObjectItem(profile, "mbSmfInfoList") : NULL;

    return list ? list->child : NULL;
}

/*
 * - TS 29.510 V19.8.0 Table 6.1.6.2.2-1: "mbSmfInfoList | map(MbSmfInfo) | O | 1..N | MB-SMF specific data. The key of the map shall be a (unique) valid JSON string per clause 7 of IETF RFC 8259 [22], with a maximum of 32 characters."
 */
static void test_18b88044d4ed_the_nf_profile_carries_the_mb_smf_info_list_as_a_map(void)
{
    cJSON *profile = profile_roundtrip(), *info = first_mb_smf_info(profile);

    CHECK(profile != NULL && info != NULL);
    if (info)
        CHECK_STR("mbsmf-info-with-a-key-of-32-chars-1", info->string);
    if (profile) cJSON_Delete(profile);
}

/*
 * - TS 29.510 V19.8.0 Table 6.1.6.2.85-1: "sNssaiInfoList | map(SnssaiMbSmfInfoItem) | O | 1..N | S-NSSAIs and DNNs supported by the MB-SMF (NOTE 1) The key of the map shall be a (unique) valid JSON string per clause 7 of IETF RFC 8259 [22], with a maximum of 32 characters."
 */
static void test_3ae33a30dcd1_the_mb_smf_info_carries_the_snssai_info_list_as_a_map(void)
{
    cJSON *profile = profile_roundtrip(), *info = first_mb_smf_info(profile);
    cJSON *list = info ? cJSON_GetObjectItem(info, "sNssaiInfoList") : NULL;
    cJSON *item = list ? cJSON_GetObjectItem(list, "s1") : NULL;
    cJSON *snssai = item ? cJSON_GetObjectItem(item, "sNssai") : NULL;

    CHECK(item != NULL);
    CHECK(snssai && cJSON_GetObjectItem(snssai, "sst") && cJSON_GetObjectItem(snssai, "sst")->valueint == 1);
    CHECK(snssai && cJSON_GetObjectItem(snssai, "sd") && !strcmp(cJSON_GetObjectItem(snssai, "sd")->valuestring, "000001"));
    if (profile) cJSON_Delete(profile);
}

/*
 * - TS 29.510 V19.8.0 Table 6.1.6.2.88-1: "dnnInfoList | array(DnnMbSmfInfoItem) | M | 1..N | List of parameters supported by the MB-SMF per DNN"
 */
static void test_3739d58ec92c_the_snssai_item_carries_its_dnn_info_list(void)
{
    cJSON *profile = profile_roundtrip(), *info = first_mb_smf_info(profile);
    cJSON *list = info ? cJSON_GetObjectItem(info, "sNssaiInfoList") : NULL;
    cJSON *item = list ? cJSON_GetObjectItem(list, "s1") : NULL;
    cJSON *dnns = item ? cJSON_GetObjectItem(item, "dnnInfoList") : NULL;

    CHECK(dnns && cJSON_IsArray(dnns) && cJSON_GetArraySize(dnns) == 2);
    CHECK(dnns && cJSON_GetArrayItem(dnns, 0) && !strcmp(cJSON_GetObjectItem(cJSON_GetArrayItem(dnns, 0), "dnn")->valuestring, "internet"));
    CHECK(dnns && cJSON_GetArrayItem(dnns, 1) && !strcmp(cJSON_GetObjectItem(cJSON_GetArrayItem(dnns, 1), "dnn")->valuestring, "mbs"));
    if (profile) cJSON_Delete(profile);
}

/*
 * - TS 29.510 V19.8.0 Table 6.1.6.2.85-1: "tmgiRangeList | map(TmgiRange) | O | 1..N | TMGI range(s) supported by the MB-SMF The key of the map shall be a (unique) valid JSON string per clause 7 of IETF RFC 8259 [22], with a maximum of 32 characters."
 */
static void test_030b22e0e9f3_the_mb_smf_info_carries_the_tmgi_range_list_as_a_map(void)
{
    cJSON *profile = profile_roundtrip(), *info = first_mb_smf_info(profile);
    cJSON *list = info ? cJSON_GetObjectItem(info, "tmgiRangeList") : NULL;
    cJSON *range = list ? cJSON_GetObjectItem(list, "r1") : NULL;
    cJSON *plmn = range ? cJSON_GetObjectItem(range, "plmnId") : NULL;

    CHECK(range != NULL);
    CHECK(range && !strcmp(cJSON_GetObjectItem(range, "mbsServiceIdStart")->valuestring, "000000"));
    CHECK(range && !strcmp(cJSON_GetObjectItem(range, "mbsServiceIdEnd")->valuestring, "0000FF"));
    CHECK(plmn && !strcmp(cJSON_GetObjectItem(plmn, "mcc")->valuestring, "001"));
    if (profile) cJSON_Delete(profile);
}

/*
 * - TS 29.510 V19.8.0 Table 6.1.6.2.85-1: "mbsSessionList | map(MbsSession) | O | 1..N | List of MBS sessions currently served by the MB-SMF The key of the map shall be a (unique) valid JSON string per clause 7 of IETF RFC 8259 [22], with a maximum of 32 characters."
 */
static void test_8ee660519cdc_the_mb_smf_info_carries_the_mbs_session_list_as_a_map(void)
{
    cJSON *profile = profile_roundtrip(), *info = first_mb_smf_info(profile);
    cJSON *list = info ? cJSON_GetObjectItem(info, "mbsSessionList") : NULL;
    cJSON *session = list ? cJSON_GetObjectItem(list, "m1") : NULL;
    cJSON *id = session ? cJSON_GetObjectItem(session, "mbsSessionId") : NULL;
    cJSON *tmgi = id ? cJSON_GetObjectItem(id, "tmgi") : NULL;

    CHECK(tmgi && !strcmp(cJSON_GetObjectItem(tmgi, "mbsServiceId")->valuestring, "000010"));
    if (profile) cJSON_Delete(profile);
}

/*
 * - TS 29.532 V19.3.0 clause 6.2.3.5.3.1: "This method shall support the URI query parameters specified in table 6.2.3.5.3.1-1."
 * The PATCH of a subscription has no query parameter: one that comes with it is refused and the subscription is not changed.
 */
static void test_5a253f8c93da_a_patch_of_the_subscription_has_no_query_parameter(void)
{
    smf_mbs_sess_t *mbs_sess = new_session();
    smf_mbs_subsc_t *subsc;
    char *path;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    subsc = subscribe_ok(mbs_sess);
    CHECK(subsc != NULL);
    if (!subsc) return;
    path = ogs_msprintf(SUBSCS_PATH "/%s", subsc->id);
    drive("PATCH", path, "application/json-patch+json",
            "[{\"op\":\"replace\",\"path\":\"/notifyUri\",\"value\":\"http://127.0.91.53:9300/x\"}]", "no-such-parameter", "1");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("INVALID_QUERY_PARAM", json_cause());
    CHECK_STR(NOTIFY_URI, subsc->notify_uri);
    ogs_free(path);
}

/*
 * - TS 29.532 V19.3.0 clause 6.2.3.3.3.2: "This method shall support the URI query parameters specified in table 6.2.3.2.3.2-1."
 * The DELETE of an MBS session has no query parameter: one that comes with it is refused and the session stays.
 */
static void test_1a50400e1f3b_a_delete_of_the_mbs_session_has_no_query_parameter(void)
{
    smf_mbs_sess_t *mbs_sess = new_session();
    ogs_pool_id_t id;
    char *path;

    CHECK(mbs_sess != NULL && mbs_sess->mbs_session_ref != NULL);
    if (!mbs_sess || !mbs_sess->mbs_session_ref) return;
    id = mbs_sess->id;
    path = ogs_msprintf(SESSIONS_PATH "/%s", mbs_sess->mbs_session_ref);
    drive("DELETE", path, NULL, NULL, "no-such-parameter", "1");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("INVALID_QUERY_PARAM", json_cause());
    CHECK(smf_mbs_sess_find_by_id(id) == mbs_sess);
    ogs_free(path);
}

/* ---- Nmbsmf_MBSSession: the Create answered once the MB-UPF has accepted, the Release and the ContextUpdate ---- */

#define PLMN_MEMBER "\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}"
#define CONSUMER_INSTANCE_ID "2f0d1d6c-9b5e-4a43-8c9e-6a3f4a0c1b11"
#define CONTEXT_UPDATE_PATH SESSIONS_PATH "/contexts/update"

static void pfcp_peers_associate(void)
{
    ogs_pfcp_node_t *node;

    ogs_list_for_each(&ogs_pfcp_self()->pfcp_peer_list, node)
        node->sm.state = (ogs_fsm_handler_t)smf_pfcp_state_associated;
}

/* The answer of the MB-UPF to the N4mb Session Establishment Request: accepted, with its SEID and its ingress tunnel address */
static void establishment_answer(smf_mbs_sess_t *s, ogs_pool_id_t stream_id, const char *ingress, uint64_t upf_seid)
{
    ogs_pfcp_session_establishment_response_t rsp;
    ogs_pfcp_f_seid_t f_seid;
    ogs_pfcp_local_ingress_tunnel_t lit;
    ogs_pfcp_xact_t xact;
    smf_mbs_leg_scope_t scope;
    uint64_t smf_seid = s->smf_n4mb_seid;

    memset(&rsp, 0, sizeof(rsp));
    memset(&xact, 0, sizeof(xact));
    memset(&f_seid, 0, sizeof(f_seid));
    memset(&lit, 0, sizeof(lit));
    xact.assoc_stream_id = stream_id;
    xact.local_seid = smf_seid;

    rsp.cause.presence = 1;
    rsp.cause.u8 = OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
    f_seid.ipv4 = 1;
    f_seid.seid = htobe64(upf_seid);
    f_seid.addr = inet_addr("127.0.9.9");
    rsp.up_f_seid.presence = 1;
    rsp.up_f_seid.data = &f_seid;
    rsp.up_f_seid.len = 1 + 8 + 4;
    lit.ipv4 = 1;
    lit.port = htons(5000);
    lit.addr = inet_addr(ingress);
    rsp.created_traffic_endpoint.presence = 1;
    rsp.created_traffic_endpoint.local_ingress_tunnel.presence = 1;
    rsp.created_traffic_endpoint.local_ingress_tunnel.data = &lit;
    rsp.created_traffic_endpoint.local_ingress_tunnel.len = 1 + 2 + 4;

    smf_mbs_leg_scope_begin(&scope, s, smf_seid);
    smf_n4mb_handle_session_establishment_response(s, &xact, &rsp);
    smf_mbs_leg_scope_end(&scope);
}

static void deletion_answer(smf_mbs_sess_t *s)
{
    ogs_pfcp_session_deletion_response_t rsp;
    ogs_pfcp_xact_t xact;
    smf_mbs_leg_scope_t scope;
    uint64_t smf_seid = s->smf_n4mb_seid;

    memset(&rsp, 0, sizeof(rsp));
    memset(&xact, 0, sizeof(xact));
    rsp.cause.presence = 1;
    rsp.cause.u8 = OGS_PFCP_CAUSE_REQUEST_ACCEPTED;

    smf_mbs_leg_scope_begin(&scope, s, smf_seid);
    smf_n4mb_handle_session_deletion_response(s, &xact, &rsp);
    smf_mbs_leg_scope_end(&scope);
}

/* A session that no MB-UPF holds any more is released as it is */
static void release_quietly(smf_mbs_sess_t *mbs_sess)
{
    mbs_sess->upf_n4mb_seid = 0;
    smf_mbs_sess_release(mbs_sess);
}

/* The Create request as the consumer sends it: \p members are the members of mbsSession besides the service type */
static void post_create(const char *service_type, const char *members)
{
    char *body = ogs_msprintf("{\"mbsSession\":{\"serviceType\":\"%s\",%s}}", service_type, members);

    pfcp_peers_associate();
    sent_clear();
    drive("POST", SESSIONS_PATH, NULL, body, NULL, NULL);
    ogs_free(body);
}

/* A multicast MBS session created through the API, as far as the MB-SMF goes before the MB-UPF answers: the N4mb Session
 * Establishment Request is out. NULL when the Create was refused. */
static smf_mbs_sess_t *create_waiting(const char *members)
{
    int before = ogs_list_count(&smf_self()->smf_mbs_sess_list);

    post_create("MULTICAST", members);
    if (ogs_list_count(&smf_self()->smf_mbs_sess_list) != before + 1)
        return NULL;
    return ogs_list_last(&smf_self()->smf_mbs_sess_list);
}

/* ... and the answer of the MB-UPF, which answers the Create */
static smf_mbs_sess_t *create_answered(const char *members)
{
    smf_mbs_sess_t *mbs_sess = create_waiting(members);

    if (!mbs_sess || num_sent != 1)
        return NULL;
    establishment_answer(mbs_sess, sent[0].stream_id, "10.20.30.1", 0x111);
    return mbs_sess;
}

/*
- TS 29.532 V19.3.0 Table 6.2.3.1-1: "MBS sessions collection | /mbs-sessions | POST | Create"
- TS 29.532 V19.3.0 clause 6.2.3.2.1: "This resource represents the collection of the individual MBS sessions created in the MB-SMF."
- TS 29.532 V19.3.0 Table 6.2.3.2.3.1-3: "CreateRspData | M | 1 | 201 Created | Successful creation of an MBS session"
- TS 29.532 V19.3.0 Table 6.2.3.2.3.1-5: "Location | string | M | 1 | Contains the URI of the newly created resource, according to the structure: {apiRoot}/nmbsmf-mbssession/<apiVersion>/mbs-sessions/{mbsSessionRef}"
 * The Create is routed to the MBS sessions collection; the consumer is answered when the MB-UPF has accepted the N4mb session:
 * 201 Created, with the Location of the new session (its mbsSessionRef) and the CreateRspData of the session.
 */
static void test_5596d8ebb298_a1ac0917e7e8_f2cf537d4c53_b208c1987cdc_f065f0f91672_the_create_is_answered_201_with_the_location_and_the_create_rsp_data(void)
{
    smf_mbs_sess_t *mbs_sess = create_waiting("\"tmgiAllocReq\":true");
    cJSON *json, *session, *id, *tmgi, *service_id, *type;
    char *expected;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    /* the consumer waits for the MB-UPF */
    CHECK(answer.count == 0);
    CHECK(num_sent == 1 && sent[0].type == OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE);
    if (num_sent != 1) { release_quietly(mbs_sess); return; }

    establishment_answer(mbs_sess, sent[0].stream_id, "10.20.30.1", 0x111);
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    expected = ogs_msprintf("http://127.0.0.4:7777" SESSIONS_PATH "/%s", mbs_sess->mbs_session_ref);
    CHECK_STR(expected, answer.location);
    ogs_free(expected);
    CHECK(smf_mbs_sess_find_by_mbs_session_ref(mbs_sess->mbs_session_ref) == mbs_sess);

    json = answer_json();
    session = json ? cJSON_GetObjectItem(json, "mbsSession") : NULL;
    id = session ? cJSON_GetObjectItem(session, "mbsSessionId") : NULL;
    tmgi = id ? cJSON_GetObjectItem(id, "tmgi") : NULL;
    service_id = tmgi ? cJSON_GetObjectItem(tmgi, "mbsServiceId") : NULL;
    type = session ? cJSON_GetObjectItem(session, "serviceType") : NULL;
    CHECK(service_id && cJSON_IsString(service_id) && strcasecmp(service_id->valuestring, mbs_sess->tmgi->mbs_service_id) == 0);
    CHECK(type && cJSON_IsString(type) && strcmp(type->valuestring, "MULTICAST") == 0);
    if (json) cJSON_Delete(json);
    release_quietly(mbs_sess);
}

/*
- TS 29.532 V19.3.0 Table 6.2.3.1-1: "Individual MBS session | /mbs-sessions/{mbsSessionRef} | DELETE | Delete"
- TS 29.532 V19.3.0 clause 5.3.2.4.1: “2a. On success, the MB-SMF shall release ingress resource for the MBS session and return a "204 No Content" response.”
- TS 29.532 V19.3.0 Table 6.2.3.3.3.2-3: "n/a | | | 204 No Content | Successful response"
 * The DELETE of the individual session releases the session: the N4mb session at the MB-UPF is deleted (the ingress resource is
 * released) and the consumer is answered 204 No Content, without a body.
 */
static void test_6b75e72e0e84_668e01d4f477_662c907d2513_a_delete_releases_the_n4mb_session_and_answers_204(void)
{
    smf_mbs_sess_t *mbs_sess = create_answered("\"tmgiAllocReq\":true");
    ogs_pfcp_node_t *node;
    ogs_pool_id_t id;
    char *path;

    CHECK(mbs_sess != NULL && answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    if (!mbs_sess) return;
    id = mbs_sess->id;
    node = mbs_sess->pfcp_node;
    CHECK(mbs_sess->upf_n4mb_seid == 0x111);

    sent_clear();
    path = ogs_msprintf(SESSIONS_PATH "/%s", mbs_sess->mbs_session_ref);
    drive("DELETE", path, NULL, NULL, NULL, NULL);
    ogs_free(path);
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT && answer.body == NULL);
    CHECK(num_sent == 1 && sent[0].type == OGS_PFCP_SESSION_DELETION_REQUEST_TYPE);
    CHECK(sent[0].seid == 0x111 && sent[0].node == node);

    /* the MB-UPF has deleted the session: the MB-SMF holds it no more */
    deletion_answer(mbs_sess);
    CHECK(smf_mbs_sess_find_by_id(id) == NULL);
}

/*
- TS 29.532 V19.3.0 Table 6.2.3.2.3.1-3: “ExtProblemDetails | O | 0..1 | 403 Forbidden | When used to represent an unsuccessful MBS session creation, the "cause" attribute of the "ProblemDetails" may be used to include one of the following application error codes: - MBS_SESSION_ALREADY_CREATED, if MBS session to be created has already been created in the MB-SMF. - OVERLAPPING_MBS_SERVICE_AREA, if the new MBS service area overlaps with the service area of any MBS session with the same MBS session identifier. - MBS_SERVICE_INFO_NOT_AUTHORIZED, if the provided MBS Service Information is not authorized to perform MBS policy authorization, e.g. if the PCF rejected the creation or update of an MBS Policy Association with the same error (see 3GPP TS 29.537 [23]) - MBS_POLICY_CONTEXT_DENIED, if the request is rejected due to operator policies and/or local configuration, e.g. if the PCF rejected the creation or update of an MBS Policy Association with the same error (see 3GPP TS 29.537 [23])”
 * Each of the causes of a 403 that this MB-SMF can find by itself: the TMGI is held by a session (MBS_SESSION_ALREADY_CREATED), a
 * part with an area that overlaps the area of another part (OVERLAPPING_MBS_SERVICE_AREA) and a broadcast session that is given
 * no area while the MB-SMF has none (MBS_POLICY_CONTEXT_DENIED, the case of operator policies and/or local configuration).
 */
static void test_6b49d9e7a973_1340f9f8e164_9380fafcaafd_the_create_refusals_are_403_with_their_application_errors(void)
{
    char tmgi[160], expiration[64], *members, *second;
    smf_mbs_sess_t *a;
    int before = ogs_list_count(&smf_self()->smf_mbs_sess_list);

    /* the TMGI of a session that exists */
    CHECK(allocate_one(tmgi, sizeof(tmgi), expiration, sizeof(expiration)));
    members = ogs_msprintf("\"mbsSessionId\":{\"tmgi\":%s}", tmgi);
    a = create_waiting(members);
    CHECK(a != NULL);
    post_create("MULTICAST", members);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_FORBIDDEN);
    CHECK_STR("MBS_SESSION_ALREADY_CREATED", json_cause());
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == before + 1);
    ogs_free(members);
    if (a) release_quietly(a);
    cleanup_tmgis();

    /* two parts of one TMGI whose areas share a TAI */
    CHECK(allocate_one(tmgi, sizeof(tmgi), expiration, sizeof(expiration)));
    members = ogs_msprintf("\"mbsSessionId\":{\"tmgi\":%s},\"locationDependent\":true,\"mbsServiceArea\":{\"taiList\":["
            "{" PLMN_MEMBER ",\"tac\":\"1\"},{" PLMN_MEMBER ",\"tac\":\"2\"}]}", tmgi);
    second = ogs_msprintf("\"mbsSessionId\":{\"tmgi\":%s},\"locationDependent\":true,\"mbsServiceArea\":{\"taiList\":["
            "{" PLMN_MEMBER ",\"tac\":\"2\"},{" PLMN_MEMBER ",\"tac\":\"9\"}]}", tmgi);
    a = create_waiting(members);
    CHECK(a != NULL);
    post_create("MULTICAST", second);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_FORBIDDEN);
    CHECK_STR("OVERLAPPING_MBS_SERVICE_AREA", json_cause());
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == before + 1);
    ogs_free(members);
    ogs_free(second);
    if (a) release_quietly(a);
    cleanup_tmgis();

    /* a broadcast session with no area, and no area of the MB-SMF to give it */
    {
        ogs_mbs_service_area_t *own = smf_mbs_own_service_area();

        CHECK(own == NULL);
        if (own) ogs_mbs_service_area_free(own);
    }
    post_create("BROADCAST", "\"tmgiAllocReq\":true");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_FORBIDDEN);
    CHECK_STR("MBS_POLICY_CONTEXT_DENIED", json_cause());
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == before);
    cleanup_tmgis();
}

/*
- TS 29.532 V19.3.0 Table 6.2.3.2.3.1-3: “ProblemDetails | O | 0..1 | 400 Bad Request | When used to represent an unsuccessful MBS session creation, the "cause" attribute of the "ProblemDetails" may be used to include one of the following application error codes: - INVALID_MBS_SERVICE_INFO, if the provided MBS Service Information is invalid (e.g. invalid QoS reference), incorrect or insufficient to perform MBS policy authorization, e.g. if the PCF rejected the creation or update of an MBS Policy Association with the same error (see 3GPP TS 29.537 [23]) - FILTER_RESTRICTIONS_NOT_RESPECTED, if the MBS IP flow(s) description provided within the MBS Service Information cannot be handled due to the restrictions defined in clause 5.3.8 of 3GPP TS 29.214 [24] not being respected, e.g. if the PCF rejected the creation or update of an MBS Policy Association with the same error (see 3GPP TS 29.537 [23]) - ERROR_INPUT_PARAMETERS, if the provided set of input parameters are incomplete, erroneous or missing necessary information to perform MBS policy control, e.g. if the PCF rejected the creation or update of an MBS Policy Association with the same error (see 3GPP TS 29.537 [23])”
 * Two of the causes of a 400: the set of input parameters is erroneous (ERROR_INPUT_PARAMETERS: neither a MBS session ID nor a
 * TMGI to allocate) and the MBS Service Information is invalid (INVALID_MBS_SERVICE_INFO: a QoS reference when the MB-SMF gets no
 * policy decision from a PCF to resolve it by). No session is left.
 */
static void test_7cf746a7f434_the_create_refusals_are_400_with_their_application_errors(void)
{
    int before = ogs_list_count(&smf_self()->smf_mbs_sess_list);

    post_create("MULTICAST", "\"snssai\":{\"sst\":1}");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("ERROR_INPUT_PARAMETERS", json_cause());
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == before);

    post_create("MULTICAST", "\"tmgiAllocReq\":true,\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"qosRef\":\"q1\"}}}");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("INVALID_MBS_SERVICE_INFO", json_cause());
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == before);
    cleanup_tmgis();
}

static char *context_update_body(const char *service_id, const char *extra)
{
    return ogs_msprintf("{\"nfcInstanceId\":\"" CONSUMER_INSTANCE_ID "\",\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\"," PLMN_MEMBER "}}%s}",
            service_id, extra ? extra : "");
}

/*
- TS 29.532 V19.3.0 Table 6.2.3.2.4.1-1: "update | /mbs-sessions/contexts/update | POST | ContextUpdate service operation"
- TS 29.532 V19.3.0 Table 6.2.3.1-1: "MBS sessions collection | /mbs-sessions/contexts/update | update (POST) | ContextUpdate"
- TS 29.532 V19.3.0 clause 5.3.2.5.1: “2b. Otherwise, the MB-SMF shall return a "204 No Content" response if no additional information needs to be returned in the response”
- TS 29.532 V19.3.0 Table 6.2.3.2.4.2.2-2: "n/a | | | 204 No Content |"
 * The custom operation update on /mbs-sessions/contexts/update is the ContextUpdate. A request that carries the Leave indication
 * for a multicast session is answered 204 No Content, with no body, and the session stays.
 */
static void test_8e8bffff2aac_a4fa3da2a0c4_aa6a4edb0678_f8c1c7fb23ff_the_context_update_of_a_leave_is_answered_204(void)
{
    smf_mbs_sess_t *mbs_sess = create_answered("\"tmgiAllocReq\":true");
    ogs_pool_id_t id;
    char *body;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    id = mbs_sess->id;
    body = context_update_body(mbs_sess->tmgi->mbs_service_id, ",\"leaveInd\":true");
    drive("POST", CONTEXT_UPDATE_PATH, NULL, body, NULL, NULL);
    ogs_free(body);
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT && answer.body == NULL);
    CHECK(smf_mbs_sess_find_by_id(id) == mbs_sess);
    release_quietly(mbs_sess);
}

/*
- TS 29.532 V19.3.0 Table 6.2.3.2.4.2.2-2: "ContextUpdateRspData | M | 1 | 200 OK | Data in the ContextUpdate Response"
 * A ContextUpdate that starts the data reception of a multicast session is answered 200 OK with the ContextUpdateRspData: the
 * multicast transport address of the MB-UPF and its C-TEID (implementation choice, the specification is silent on the values).
 */
static void test_7acd78ec831c_7f508e2ffbdf_22d8f7f2d949_the_context_update_that_starts_the_reception_is_answered_200_with_the_context_update_rsp_data(void)
{
    smf_mbs_sess_t *mbs_sess = create_answered("\"tmgiAllocReq\":true");
    char *body;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    mbs_sess->ll_ssm.dest_ip_addr.ipv4 = 1;
    mbs_sess->ll_ssm.dest_ip_addr.len = OGS_IPV4_LEN;
    mbs_sess->ll_ssm.dest_ip_addr.addr = inet_addr("232.1.1.1");
    mbs_sess->ll_ssm.src_ip_addr.ipv4 = 1;
    mbs_sess->ll_ssm.src_ip_addr.len = OGS_IPV4_LEN;
    mbs_sess->ll_ssm.src_ip_addr.addr = inet_addr("10.20.30.1");
    mbs_sess->c_teid = 0x1234;
    body = context_update_body(mbs_sess->tmgi->mbs_service_id, NULL);
    drive("POST", CONTEXT_UPDATE_PATH, NULL, body, NULL, NULL);
    ogs_free(body);
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_OK);
    CHECK(answer.body != NULL && strstr(answer.body, "\"cTeid\":4660") != NULL);
    CHECK(answer.body != NULL && strstr(answer.body, "232.1.1.1") != NULL);
    release_quietly(mbs_sess);
}

/*
- TS 29.532 V19.3.0 Table 6.2.3.2.4.2.2-1: "ContextUpdateReqData | M | 1 | Data within the ContextUpdate Request"
- TS 29.532 V19.3.0 Table 6.2.3.2.4.2.2-2: “ProblemDetails | O | 0..1 | 404 Not Found | When used to represent an unsuccessful MBS session context update, the "cause" attribute of the "ProblemDetails" may be used to include one of the following application error codes: - UNKNOWN_TMGI, if the TMGI provided in the request does not exist in the MB-SMF. - UNKNOWN_MBS_SESSION, if the indicated MBS session is not found in the MB-SMF. - UNKNOWN_MBS_SERVICE_AREA, if the MBS Area Session ID in the request cannot be found for a location dependent MBS session.”
 * The ContextUpdateReqData holds the NF instance ID and the MBS session ID; the 404 causes are UNKNOWN_TMGI (a TMGI that the
 * MB-SMF does not hold), UNKNOWN_MBS_SESSION (a session that is not a multicast one) and UNKNOWN_MBS_SERVICE_AREA (an Area
 * Session ID that is no part of a location dependent session).
 */
static void test_f92c5d534902_235fc6215c7d_c84cb518ee8b_the_context_update_names_its_session_and_its_failures_are_the_404_causes(void)
{
    smf_mbs_sess_t *broadcast = new_session(), *part;
    ogs_tmgi_t *tmgi;
    smf_mbs_sess_create_result_e result;
    char *expiration, *body;

    /* no NF instance ID, no MBS session ID: the mandatory members are asked for */
    drive("POST", CONTEXT_UPDATE_PATH, NULL, "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"123456\"," PLMN_MEMBER "}}}", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    drive("POST", CONTEXT_UPDATE_PATH, NULL, "{\"nfcInstanceId\":\"" CONSUMER_INSTANCE_ID "\"}", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);

    /* a TMGI that the MB-SMF does not hold */
    body = context_update_body("ABCDEF", NULL);
    drive("POST", CONTEXT_UPDATE_PATH, NULL, body, NULL, NULL);
    ogs_free(body);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK_STR("UNKNOWN_TMGI", json_cause());

    /* a broadcast session is no multicast MBS session */
    CHECK(broadcast != NULL);
    if (broadcast) {
        body = context_update_body(broadcast->tmgi->mbs_service_id, NULL);
        drive("POST", CONTEXT_UPDATE_PATH, NULL, body, NULL, NULL);
        ogs_free(body);
        CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
        CHECK_STR("UNKNOWN_MBS_SESSION", json_cause());
    }

    /* a location dependent session: its parts are found by their Area Session ID */
    expiration = smf_tmgi_gen_expiration_time(60);
    tmgi = smf_tmgi_allocate(expiration);
    ogs_free(expiration);
    CHECK(tmgi != NULL);
    part = tmgi ? smf_mbs_sess_create(tmgi, true, NULL, "MULTICAST", area_of_tacs("1", NULL), NULL, true, &result) : NULL;
    CHECK(part != NULL);
    if (part) {
        body = context_update_body(part->tmgi->mbs_service_id, ",\"areaSessionId\":77");
        drive("POST", CONTEXT_UPDATE_PATH, NULL, body, NULL, NULL);
        ogs_free(body);
        CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
        CHECK_STR("UNKNOWN_MBS_SERVICE_AREA", json_cause());
        smf_mbs_sess_release(part);
    }
}

/*
- TS 29.532 V19.3.0 clause 5.3.2.8.1: "The StatusNotify service operation shall be used by the MB-SMF to notify a subscribed NF Service Consumer (e.g. NEF, MBSF or AF) about the change in the status of the MBS session, or for a location dependent MBS session, of the part of an MBS session within an MBS service area."
- TS 29.532 V19.3.0 clause 5.3.2.8.1: "The MB-SMF shall notify the NF Service Consumer (e.g. NEF, MBSF or AF) by using the HTTP POST method to the callback URI received earlier in the subscription as shown in Figure 5.3.2.8.1-1."
- TS 29.532 V19.3.0 Table 6.2.5.1-1: "Status Notification | {notifUri} | POST | StatusNotify"
 * The MB-SMF waits for every AMF that holds a context of the broadcast session to complete the start (it "may wait"): the
 * subscriber is told STARTED when the last of them has, and TERMINATED when the MB-SMF releases the session itself, in an HTTP
 * POST to the notification URI of the subscription.
 */
static void test_48a6db73fa96_ad77f011a24f_881568fd6692_61e58b95976d_0b8089d1d446_the_subscriber_is_notified_by_post_when_the_start_is_complete(void)
{
    smf_mbs_sess_t *mbs_sess = new_session();
    smf_mbs_subsc_t *subsc;
    smf_mbs_amf_t *amf1, *amf2;
    ogs_sbi_message_t msg;
    cJSON *json, *list, *reports, *report, *type, *status;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    subsc = subscribe_ok(mbs_sess);
    CHECK(subsc != NULL);
    amf1 = smf_mbs_sess_amf_add(mbs_sess);
    amf2 = smf_mbs_sess_amf_add(mbs_sess);
    amf1->mbs_context_ref = ogs_strdup("1");
    amf2->mbs_context_ref = ogs_strdup("2");
    sent_clear();

    memset(&msg, 0, sizeof(msg));
    smf_mbs_sess_take_amf_answer(mbs_sess, amf1, OpenAPI_operation_status_MBS_SESSION_START_COMPLETE, NULL, &msg, NULL);
    CHECK(num_notified == 0 && !mbs_sess->started);
    smf_mbs_sess_take_amf_answer(mbs_sess, amf2, OpenAPI_operation_status_MBS_SESSION_START_COMPLETE, NULL, &msg, NULL);
    CHECK(mbs_sess->started && num_notified == 1);
    if (num_notified >= 1) {
        CHECK_STR("POST", notified[0].method);
        CHECK_STR(NOTIFY_URI, notified[0].uri);
        json = notified[0].content ? cJSON_Parse(notified[0].content) : NULL;
        list = json ? cJSON_GetObjectItemCaseSensitive(json, "eventList") : NULL;
        reports = list ? cJSON_GetObjectItemCaseSensitive(list, "eventReportList") : NULL;
        report = reports ? cJSON_GetArrayItem(reports, 0) : NULL;
        type = report ? cJSON_GetObjectItemCaseSensitive(report, "eventType") : NULL;
        status = report ? cJSON_GetObjectItemCaseSensitive(report, "broadcastDelStatus") : NULL;
        CHECK(type && cJSON_IsString(type) && strcmp(type->valuestring, "BROADCAST_DELIVERY_STATUS") == 0);
        CHECK(status && cJSON_IsString(status) && strcmp(status->valuestring, "STARTED") == 0);
        if (json) cJSON_Delete(json);
    }

    /* the MB-SMF detects the end itself: the release of the session */
    smf_mbs_sess_report_broadcast_delivery_status(mbs_sess, OpenAPI_broadcast_delivery_status_TERMINATED);
    CHECK(num_notified == 2);
    if (num_notified >= 2) {
        CHECK_STR("POST", notified[1].method);
        CHECK_STR(NOTIFY_URI, notified[1].uri);
        CHECK(notified[1].content != NULL && strstr(notified[1].content, "\"TERMINATED\"") != NULL);
    }
}

/* ---- the MBS FSA IDs of a broadcast session ---- */

static void add_fsa_ids(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_fsa_id_t *a = ogs_calloc(1, sizeof(*a)), *b = ogs_calloc(1, sizeof(*b));

    a->id = ogs_uint24_from_string_hexadecimal((char *)"00abcd");
    ogs_list_add(&mbs_sess->mbs_fsa_id_list, a);
    b->id = ogs_uint24_from_string_hexadecimal((char *)"7");
    ogs_list_add(&mbs_sess->mbs_fsa_id_list, b);
}

/*
- TS 23.247 V19.3.0 clause 7.1.1.2: "MB-SMF indicates the possibly allocated ingress address to the NEF/MBSF. MB-SMF may include TMGI if it is allocated in step 11. For broadcast communication, the MB-SMF includes any MBS FSA ID(s) selected in step 11."
 * The Create response of a broadcast session carries the MBS FSA IDs of the session (any MBS FSA ID(s) selected in step 11):
 * the representation that the 201 holds lists them, each as the six hexadecimal digits of the MbsFsaId.
 */
static void test_16cb4311803f_the_create_response_of_a_broadcast_session_carries_its_fsa_ids(void)
{
    smf_mbs_sess_t *mbs_sess = new_session();
    OpenAPI_ext_mbs_session_t *rep;
    cJSON *json, *list;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    add_fsa_ids(mbs_sess);
    rep = smf_mbs_sess_build_representation(mbs_sess, NULL, NULL);
    json = rep ? OpenAPI_ext_mbs_session_convertToJSON(rep) : NULL;
    list = json ? cJSON_GetObjectItemCaseSensitive(json, "mbsFsaIdList") : NULL;
    CHECK(list != NULL && cJSON_GetArraySize(list) == 2);
    if (list && cJSON_GetArraySize(list) == 2) {
        CHECK_STR("00abcd", cJSON_GetArrayItem(list, 0)->valuestring);
        CHECK_STR("000007", cJSON_GetArrayItem(list, 1)->valuestring);
    }
    if (json) cJSON_Delete(json);
    if (rep) OpenAPI_ext_mbs_session_free(rep);
    smf_mbs_sess_release(mbs_sess);
}

/* The number of MBS FSA IDs in the MBS Session FSA ID List of the N2 information \p pkbuf, -1 when it has none */
static int fsa_ids_of_n2_information(ogs_pkbuf_t *pkbuf)
{
    NGAP_MBSSessionSetupOrModRequestTransfer_t message;
    int i, count = -1;

    CHECK(pkbuf != NULL);
    if (!pkbuf) return -2;
    memset(&message, 0, sizeof(message));
    CHECK(ogs_asn_decode(&asn_DEF_NGAP_MBSSessionSetupOrModRequestTransfer, &message, sizeof(message), pkbuf) == OGS_OK);
    for (i = 0; i < OGS_ASN_LIST_COUNT(message.protocolIEs); i++) {
        NGAP_MBSSessionSetupOrModRequestTransferIEs_t *ie = OGS_ASN_LIST_GET(message.protocolIEs, i);

        if (ie->id == NGAP_ProtocolIE_ID_id_MBS_SessionFSAIDList)
            count = ie->value.choice.MBS_SessionFSAIDList->list.count;
    }
    ogs_asn_free(&asn_DEF_NGAP_MBSSessionSetupOrModRequestTransfer, &message);
    ogs_pkbuf_free(pkbuf);
    return count;
}

/*
- TS 23.247 V19.3.0 clause 6.5.4: "During MBS Session Start for Broadcast in clause 7.3.1 and MBS Session Update for Broadcast in clause 7.3.3, the MB-SMF may include the MBS FSA ID(s) for the MBS session and send them to the NG-RAN nodes via the AMF. The NG-RAN nodes may then use those MBS FSA ID(s) to determine cells/frequencies within the MBS service area to broadcast MBS session data. For details, see TS 38.300 [9] and TS 38.413 [15]."
 * The N2 information that the MB-SMF sends to the NG-RAN nodes via the AMF carries the MBS FSA IDs of the session, in the MBS
 * Session Start (the setup) and in the MBS Session Update (the modification); a session with none sends no list.
 */
static void test_335e311d4284_the_n2_information_of_the_start_and_of_the_update_carries_the_fsa_ids(void)
{
    smf_mbs_sess_t *mbs_sess = new_session();

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(fsa_ids_of_n2_information(ngap_build_mbs_session_setup_or_modification_request_transfer(mbs_sess)) == -1);
    add_fsa_ids(mbs_sess);
    CHECK(fsa_ids_of_n2_information(ngap_build_mbs_session_setup_or_modification_request_transfer(mbs_sess)) == 2);
    CHECK(fsa_ids_of_n2_information(ngap_build_mbs_session_modification_request_transfer(mbs_sess, false)) == 2);
    smf_mbs_sess_release(mbs_sess);
}

int main(void)
{
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }
    smf_metrics_init();

    memset(&fake_actions, 0, sizeof(fake_actions));
    fake_actions.send_response = fake_send_response;
    fake_server = ogs_list_first(&ogs_sbi_self()->server_list);
    ogs_assert(fake_server);
    fake_server->actions = &fake_actions;

    test_a74b44b1e33e_52f073ac21fa_5f1ab466958b_8027f4bea15f_post_on_the_tmgi_collection_is_the_allocate();
    test_0538241d2ddb_d421fb324e33_delete_on_the_tmgi_collection_is_the_deallocate();
    test_0735a4a372f6_7fc78bdf5320_a_successful_deallocation_answers_204_with_no_body();

    test_03b51354555b_the_allocated_tmgis_carry_the_nid_of_the_snpn_of_the_mb_smf();
    test_983656e4dc0a_tmgi_number_is_taken_from_1_to_255();
    test_aacc007eea8f_4e7bf6b036f8_an_invalid_tmgi_number_is_a_403_with_mandatory_ie_incorrect();
    test_9c1bc879e4cb_52f073ac21fa_the_request_body_has_the_number_of_tmgis_or_a_list_of_them();
    test_603851942539_b753138e875d_the_tmgi_list_refreshes_the_expiration_time_of_the_tmgis();
    test_ed40261e0ac6_a_tmgi_to_refresh_that_is_unknown_or_expired_is_a_404_with_unknown_tmgi();
    test_bdeb1ea579aa_a7ac339ee8cb_the_200_holds_the_tmgis_and_their_expiration_time_for_an_allocation_and_a_refresh();
    test_d9f832e75bc4_the_expiration_time_is_a_utc_date_time_of_the_validity_of_the_mb_smf();
    test_e93bbb0bc877_the_tmgi_allocated_always_has_a_tmgi_list_of_one_or_more();
    test_9821c1957576_one_expiration_time_goes_with_all_the_allocated_tmgis();
    test_da5d30104855_0c4292410227_post_takes_a_tmgi_allocate_and_answers_a_tmgi_allocated();
    test_e8fe5b144547_post_on_the_tmgi_collection_has_no_query_parameter();
    test_47dfc5fc5681_a_delete_without_the_tmgi_list_is_refused();
    test_8741a17b93df_e4d193127bbb_the_delete_takes_the_tmgi_list_as_a_query_parameter();
    test_962d3b7e1c6a_c1d3d6191f56_a_tmgi_to_delete_that_is_not_found_is_a_404_with_unknown_tmgi_and_none_is_removed();
    test_957699f526f8_the_delete_has_no_request_body_and_answers_204_or_404();
    test_a66ab21d8d0f_the_collection_holds_the_tmgis_that_the_mb_smf_assigned();
    test_996252eff7c8_the_tmgi_collection_offers_post_and_delete_only();
    test_54885f1aef60_the_resource_uri_structure_is_nmbsmf_tmgi_api_version_tmgi();
    test_109556b692bc_the_tmgi_collection_is_served_under_the_api_root_of_the_server();

    test_26265f0ef4b7_eecea3a80d54_93b2800ae691_bd0499e751ff_59f6cacbe11d_1bc5781afc09_post_on_the_subscriptions_creates_one_and_answers_201_with_its_location_and_data();
    test_08277d96c7cf_post_on_the_subscriptions_has_no_query_parameter();
    test_23749ebd09c9_post_creates_an_individual_status_subscription_for_the_mbs_session();
    test_7fc508d96c68_the_subscriptions_collection_is_routed_and_post_creates();
    test_2676d858537c_a_subscription_has_its_mbs_session_id_event_list_and_notification_uri();
    test_52a803154758_36b6f78a4b6a_a_subscription_to_an_unknown_mbs_session_is_a_404_with_unknown_mbs_session();
    test_5d3cfe91204d_6b58923269e4_6889e91e396f_66d63c5355b4_f537c48f15a9_3ecb616d1ab8_delete_on_the_subscription_is_the_status_unsubscribe_and_answers_204();
    test_6b1204b2035b_411f8dbfce6b_368401813cd4_1bc5781afc09_a_patch_of_the_subscription_answers_200_with_the_modified_subscription();
    test_4a2125a56dd0_6f2d940b5912_the_notification_uri_of_a_subscription_can_be_modified_but_its_session_id_cannot();

    test_6e52b4e2fcc4_a_create_without_the_create_req_data_is_refused();
    test_95c15c517c18_eaf35f00b8cd_the_mbs_sessions_collection_has_no_query_parameter_and_is_under_the_api_root();
    test_a4ebef4e97a6_9380fafcaafd_a_create_with_a_tmgi_that_is_not_held_is_a_404_with_unknown_tmgi();
    test_26f9e4569f23_the_individual_session_is_found_by_the_reference_assigned_at_create();

    test_16cfdf186577_3f9afca02d84_289df3592153_66a656a5ba24_38de1f4a9e95_a_patch_of_the_session_updates_it_and_answers_204();
    test_855f260f7699_ea6b2c080193_a_patch_beyond_the_mb_smf_service_area_answers_200_with_the_reduced_area();

    test_18b88044d4ed_the_nf_profile_carries_the_mb_smf_info_list_as_a_map();
    test_3ae33a30dcd1_the_mb_smf_info_carries_the_snssai_info_list_as_a_map();
    test_3739d58ec92c_the_snssai_item_carries_its_dnn_info_list();
    test_030b22e0e9f3_the_mb_smf_info_carries_the_tmgi_range_list_as_a_map();
    test_8ee660519cdc_the_mb_smf_info_carries_the_mbs_session_list_as_a_map();
    test_5a253f8c93da_a_patch_of_the_subscription_has_no_query_parameter();
    test_1a50400e1f3b_a_delete_of_the_mbs_session_has_no_query_parameter();

    test_5596d8ebb298_a1ac0917e7e8_f2cf537d4c53_b208c1987cdc_f065f0f91672_the_create_is_answered_201_with_the_location_and_the_create_rsp_data();
    test_6b75e72e0e84_668e01d4f477_662c907d2513_a_delete_releases_the_n4mb_session_and_answers_204();
    test_6b49d9e7a973_1340f9f8e164_9380fafcaafd_the_create_refusals_are_403_with_their_application_errors();
    test_7cf746a7f434_the_create_refusals_are_400_with_their_application_errors();
    test_8e8bffff2aac_a4fa3da2a0c4_aa6a4edb0678_f8c1c7fb23ff_the_context_update_of_a_leave_is_answered_204();
    test_7acd78ec831c_7f508e2ffbdf_22d8f7f2d949_the_context_update_that_starts_the_reception_is_answered_200_with_the_context_update_rsp_data();
    test_f92c5d534902_235fc6215c7d_c84cb518ee8b_the_context_update_names_its_session_and_its_failures_are_the_404_causes();
    test_48a6db73fa96_ad77f011a24f_881568fd6692_61e58b95976d_0b8089d1d446_the_subscriber_is_notified_by_post_when_the_start_is_complete();

    test_16cb4311803f_the_create_response_of_a_broadcast_session_carries_its_fsa_ids();
    test_335e311d4284_the_n2_information_of_the_start_and_of_the_update_carries_the_fsa_ids();

    answer_clear();
    printf("smf-mbs-nmbsmf-api: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
