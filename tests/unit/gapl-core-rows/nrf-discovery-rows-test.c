/*
 * Row test of the NRF (src/nrf and lib/sbi) for the NF profile and the NF discovery of TS 29.510: the slices of the query and of the
 * profile (snssais, plmn-specific-snssai-list, sNssais, perPlmnSnssaiList), the authorization of the requester (allowedPlmns,
 * allowedNfDomains, allowedNssais against requester-nf-instance-fqdn, requester-plmn-list, requester-snssais and
 * requester-plmn-specific-snssai-list), the NF instances that cannot be discovered (nfStatus) and the profile attributes that the NRF
 * keeps and returns.
 *
 * Every test name carries the 12-hex id of the requirement row of board 84 that it proves.
 *
 * The NRF handler of the discovery runs here as in the NRF: the request is the one a consumer builds, parsed as the NRF parses it,
 * and the response the handler sends is caught where it goes to the server (the stream is a placeholder).
 *
 * This file is self-contained (its own main): it runs on its own with `meson test nrf-discovery-rows`.
 */

#include <unistd.h>
#include <sys/resource.h>
#include <sys/wait.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "nnrf-handler.h"
#include "nrf-sm.h"
#include "nnrf-build.h"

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
    "nrf:\n"
    "  serving:\n"
    "    - plmn_id:\n"
    "        mcc: 001\n"
    "        mnc: 01\n"
    "  sbi:\n"
    "    server:\n"
    "      - address: 127.0.0.10\n"
    "        port: 7777\n";

static int setup(void)
{
    const char *tmp = getenv("TMPDIR");
    char dir[256];
    char path[300];
    FILE *fp;
    const char *argv[] = { "nrf-discovery-rows", "-c", path, NULL };

    snprintf(dir, sizeof(dir), "%s/nrf-discovery-rows-XXXXXX", tmp && *tmp ? tmp : "/tmp");
    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/nrf.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs(test_config, fp);
    fclose(fp);

    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    unlink(path);
    rmdir(dir);
    if (ogs_app_parse_local_conf("nrf") != OGS_OK) return OGS_ERROR;
    ogs_sbi_context_init(OpenAPI_nf_type_NRF);
    nrf_context_init();
    if (ogs_sbi_context_parse_config("nrf", NULL, NULL) != OGS_OK) return OGS_ERROR;
    if (nrf_context_parse_config() != OGS_OK) return OGS_ERROR;
    return OGS_OK;
}

/* what the NRF sends: caught where the handler hands the response to the server */
static int answer_status;
static char *answer_body;
static char answer_etag[64];

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);
bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause);

static void forget_answer(void)
{
    answer_status = 0;
    answer_etag[0] = '\0';
    if (answer_body)
        ogs_free(answer_body);
    answer_body = NULL;
}

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    (void)stream;
    forget_answer();
    answer_status = response->status;
    if (response->http.content)
        answer_body = ogs_strndup(response->http.content, response->http.content_length);
    if (ogs_sbi_header_get(response->http.headers, "ETag"))
        snprintf(answer_etag, sizeof(answer_etag), "%s", (char *)ogs_sbi_header_get(response->http.headers, "ETag"));
    ogs_sbi_response_free(response);
    return true;
}

bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause)
{
    (void)stream; (void)message; (void)title; (void)detail; (void)cause;
    forget_answer();
    answer_status = status;
    return true;
}

/* the notifications the NRF sends to the subscribers: caught where the NRF hands the request to the client */
#define MAX_SENT 16
static int num_sent;
static char *sent_uri[MAX_SENT];
static char *sent_body[MAX_SENT];

bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb, ogs_sbi_request_t *request, void *data);
ogs_sbi_server_t *__wrap_ogs_sbi_server_from_stream(ogs_sbi_stream_t *stream);

static void forget_sent(void)
{
    int i;

    for (i = 0; i < num_sent; i++) {
        ogs_free(sent_uri[i]);
        if (sent_body[i])
            ogs_free(sent_body[i]);
    }
    num_sent = 0;
}

bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb, ogs_sbi_request_t *request, void *data)
{
    (void)client; (void)client_cb; (void)data;
    if (num_sent < MAX_SENT) {
        sent_uri[num_sent] = ogs_strdup(request->h.uri);
        sent_body[num_sent] = request->http.content ? ogs_strdup(request->http.content) : NULL;
        num_sent++;
    }
    return true;
}

/* the stream of a test is not a stream of the server: the server of the NRF is the one */
ogs_sbi_server_t *__wrap_ogs_sbi_server_from_stream(ogs_sbi_stream_t *stream)
{
    (void)stream;
    return ogs_sbi_server_first();
}

/* the id of the NF instance "x" is the last character of its id */
static char *id_of(char x)
{
    static char id[4][40];
    static int n;
    char *p = id[n++ % 4];

    snprintf(p, 40, "00000000-0000-4000-8000-00000000000%c", x);
    return p;
}

static ogs_sbi_nf_instance_t *new_nf(char x, OpenAPI_nf_type_e type)
{
    ogs_sbi_nf_instance_t *nf_instance = ogs_sbi_nf_instance_add();

    ogs_assert(nf_instance);
    ogs_sbi_nf_instance_set_id(nf_instance, id_of(x));
    ogs_sbi_nf_instance_set_type(nf_instance, type);
    ogs_sbi_nf_instance_set_status(nf_instance, OpenAPI_nf_status_REGISTERED);
    return nf_instance;
}

static ogs_plmn_id_t plmn(int mcc, int mnc)
{
    ogs_plmn_id_t plmn_id;

    ogs_plmn_id_build(&plmn_id, mcc, mnc, 2);
    return plmn_id;
}

static ogs_s_nssai_t snssai(uint8_t sst, uint32_t sd)
{
    ogs_s_nssai_t s_nssai;

    memset(&s_nssai, 0, sizeof(s_nssai));
    s_nssai.sst = sst;
    s_nssai.sd.v = sd;
    return s_nssai;
}

static void nf_serves(ogs_sbi_nf_instance_t *nf_instance, const ogs_s_nssai_t *s_nssai)
{
    nf_instance->s_nssai[nf_instance->num_of_s_nssai++] = *s_nssai;
}

static void nf_serves_in(ogs_sbi_nf_instance_t *nf_instance, const ogs_plmn_id_t *plmn_id, const ogs_s_nssai_t *s_nssai)
{
    ogs_sbi_plmn_snssai_t *entry = NULL;
    int i;

    for (i = 0; i < nf_instance->num_of_per_plmn_snssai; i++)
        if (memcmp(&nf_instance->per_plmn_snssai[i].plmn_id, plmn_id, OGS_PLMN_ID_LEN) == 0)
            entry = &nf_instance->per_plmn_snssai[i];
    if (!entry) {
        entry = &nf_instance->per_plmn_snssai[nf_instance->num_of_per_plmn_snssai++];
        memset(entry, 0, sizeof(*entry));
        entry->plmn_id = *plmn_id;
    }
    entry->s_nssai[entry->num_of_s_nssai++] = *s_nssai;
}

/* the NRF parses the request of the consumer: the path is the one the client sets when it sends */
static int parse_at_the_nrf(ogs_sbi_request_t *request, ogs_sbi_message_t *parsed)
{
    if (!request->h.uri)
        request->h.uri = ogs_strdup("/nnrf-disc/v1/nf-instances");
    memset(parsed, 0, sizeof(*parsed));
    return ogs_sbi_parse_request(parsed, request);
}

/*
 * The consumer builds the discovery request, the NRF parses it and the NRF handler answers it. The result is the letters of the NF
 * instances in the answer, in alphabetical order; the answer itself stays in answer_body.
 */
static const char *discover_with(OpenAPI_nf_type_e target, ogs_sbi_discovery_option_t *option, const char *name, const char *value)
{
    static char letters[32];
    ogs_sbi_request_t *request = ogs_nnrf_disc_build_discover(target, OpenAPI_nf_type_AMF, option);
    ogs_sbi_message_t parsed;
    cJSON *json, *list, *item;
    int n = 0, i, j;

    letters[0] = '\0';
    forget_answer();
    CHECK(request != NULL);
    if (!request)
        return letters;
    /* a query parameter that the consumer builds from its own types cannot carry every form of the type: its text is replaced */
    if (name)
        ogs_sbi_header_set(request->http.params, name, value);
    CHECK(parse_at_the_nrf(request, &parsed) == OGS_OK);
    CHECK(nrf_nnrf_handle_nf_discover((ogs_sbi_stream_t *)request, &parsed) == true);
    ogs_sbi_message_free(&parsed);
    ogs_sbi_request_free(request);

    CHECK(answer_status == OGS_SBI_HTTP_STATUS_OK);
    json = answer_body ? cJSON_Parse(answer_body) : NULL;
    list = json ? cJSON_GetObjectItemCaseSensitive(json, "nfInstances") : NULL;
    if (cJSON_IsArray(list)) {
        cJSON_ArrayForEach(item, list) {
            cJSON *id = cJSON_GetObjectItemCaseSensitive(item, "nfInstanceId");

            if (cJSON_IsString(id) && n < (int)sizeof(letters) - 1) {
                size_t len = strlen(id->valuestring);

                letters[n++] = id->valuestring[len - 1];
            }
        }
    }
    letters[n] = '\0';
    for (i = 0; i < n; i++)
        for (j = i + 1; j < n; j++)
            if (letters[j] < letters[i]) {
                char c = letters[i];

                letters[i] = letters[j];
                letters[j] = c;
            }
    if (json)
        cJSON_Delete(json);
    return letters;
}

static const char *discover(OpenAPI_nf_type_e target, ogs_sbi_discovery_option_t *option)
{
    return discover_with(target, option, NULL, NULL);
}

/* the profile of the NF instance "x" in the last answer (the caller frees the document it belongs to) */
static cJSON *profile_in_answer(cJSON *json, char x)
{
    cJSON *list = json ? cJSON_GetObjectItemCaseSensitive(json, "nfInstances") : NULL, *item;

    cJSON_ArrayForEach(item, list) {
        cJSON *id = cJSON_GetObjectItemCaseSensitive(item, "nfInstanceId");

        if (cJSON_IsString(id) && id->valuestring[strlen(id->valuestring) - 1] == x)
            return item;
    }
    return NULL;
}

static ogs_sbi_discovery_option_t *option_with_snssai(uint8_t sst, uint32_t sd)
{
    ogs_sbi_discovery_option_t *option = ogs_sbi_discovery_option_new();
    ogs_s_nssai_t s_nssai = snssai(sst, sd);

    ogs_sbi_discovery_option_add_snssais(option, &s_nssai);
    return option;
}

/*
 * The query carries the information of the requester and the S-NSSAIs per PLMN as the JSON of the types they are, and the NRF reads
 * the same values from the request.
 *
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “If included, this IE shall contain the FQDN of the Requester NF that is invoking the Nnrf_NFDiscovery service.”
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “If included, this IE shall contain the list of S-NSSAI of the requester NF.”
 */
static void test_bcd1f5dbe768_the_query_carries_the_requester_and_the_per_plmn_snssais(void)
{
    ogs_sbi_discovery_option_t *option = ogs_sbi_discovery_option_new(), *got;
    ogs_plmn_id_t p1 = plmn(1, 1), p2 = plmn(2, 2);
    ogs_s_nssai_t s1 = snssai(1, 0x000001), s2 = snssai(2, OGS_S_NSSAI_NO_SD_VALUE), s3 = snssai(3, 0xabcdef);
    ogs_sbi_request_t *request;
    ogs_sbi_message_t parsed;
    ogs_s_nssai_t array[3];
    ogs_sbi_plmn_snssai_t list[2];
    char *text;

    ogs_sbi_discovery_option_set_requester_nf_instance_fqdn(option, "amf1.region1.example.net");
    ogs_sbi_discovery_option_add_requester_snssais(option, &s1);
    ogs_sbi_discovery_option_add_requester_snssais(option, &s2);
    ogs_sbi_discovery_option_add_plmn_specific_snssai_list(option, &p1, &s1);
    ogs_sbi_discovery_option_add_plmn_specific_snssai_list(option, &p2, &s2);
    ogs_sbi_discovery_option_add_plmn_specific_snssai_list(option, &p2, &s3);
    ogs_sbi_discovery_option_add_requester_plmn_specific_snssai_list(option, &p1, &s3);

    request = ogs_nnrf_disc_build_discover(OpenAPI_nf_type_NEF, OpenAPI_nf_type_AMF, option);
    CHECK(request != NULL);
    if (request) {
        CHECK_STR("amf1.region1.example.net", ogs_sbi_header_get(request->http.params, OGS_SBI_PARAM_REQUESTER_NF_INSTANCE_FQDN));
        CHECK(ogs_sbi_header_get(request->http.params, OGS_SBI_PARAM_REQUESTER_SNSSAIS) != NULL);
        CHECK(ogs_sbi_header_get(request->http.params, OGS_SBI_PARAM_PLMN_SPECIFIC_SNSSAI_LIST) != NULL);
        CHECK(ogs_sbi_header_get(request->http.params, OGS_SBI_PARAM_REQUESTER_PLMN_SPECIFIC_SNSSAI_LIST) != NULL);

        CHECK(parse_at_the_nrf(request, &parsed) == OGS_OK);
        got = parsed.param.discovery_option;
        CHECK(got != NULL);
        if (got) {
            CHECK_STR("amf1.region1.example.net", got->requester_nf_instance_fqdn);
            CHECK(got->num_of_requester_snssais == 2);
            if (got->num_of_requester_snssais == 2) {
                CHECK(got->requester_snssais[0].sst == 1 && got->requester_snssais[0].sd.v == 0x000001);
                CHECK(got->requester_snssais[1].sst == 2 && got->requester_snssais[1].sd.v == OGS_S_NSSAI_NO_SD_VALUE);
            }
            CHECK(got->num_of_plmn_specific_snssai_list == 2);
            if (got->num_of_plmn_specific_snssai_list == 2) {
                CHECK(memcmp(&got->plmn_specific_snssai_list[0].plmn_id, &p1, OGS_PLMN_ID_LEN) == 0);
                CHECK(got->plmn_specific_snssai_list[0].num_of_s_nssai == 1);
                CHECK(memcmp(&got->plmn_specific_snssai_list[1].plmn_id, &p2, OGS_PLMN_ID_LEN) == 0);
                CHECK(got->plmn_specific_snssai_list[1].num_of_s_nssai == 2);
                CHECK(got->plmn_specific_snssai_list[1].s_nssai[1].sst == 3 &&
                        got->plmn_specific_snssai_list[1].s_nssai[1].sd.v == 0xabcdef);
            }
            CHECK(got->num_of_requester_plmn_specific_snssai_list == 1);
            if (got->num_of_requester_plmn_specific_snssai_list == 1) {
                CHECK(memcmp(&got->requester_plmn_specific_snssai_list[0].plmn_id, &p1, OGS_PLMN_ID_LEN) == 0);
                CHECK(got->requester_plmn_specific_snssai_list[0].num_of_s_nssai == 1);
                CHECK(got->requester_plmn_specific_snssai_list[0].s_nssai[0].sst == 3);
            }
        }
        ogs_sbi_message_free(&parsed);
        ogs_sbi_request_free(request);
    }
    ogs_sbi_discovery_option_free(option);

    /* what is not a list of the type is refused; the SCP gets the value percent-encoded */
    CHECK(ogs_sbi_discovery_option_parse_snssai_array(array, 3, "not a list") == -1);
    CHECK(ogs_sbi_discovery_option_parse_snssai_array(array, 3, "[{\"sd\":\"000001\"}]") == -1);
    CHECK(ogs_sbi_discovery_option_parse_snssai_array(array, 3, "%5B%7B%22sst%22%3A4%2C%22sd%22%3A%22000009%22%7D%5D") == 1);
    CHECK(ogs_sbi_discovery_option_parse_snssai_array(array, 3, "%5B%7B%22sst%22%3A4%2C%22sd%22%3A%22000009%22%7D%5D") == 1 &&
            array[0].sst == 4 && array[0].sd.v == 0x000009);
    CHECK(ogs_sbi_discovery_option_parse_plmn_snssai_list(list, 2, "[{\"sNssaiList\":[{\"sst\":1}]}]") == -1);
    text = ogs_sbi_discovery_option_build_snssai_array(&s1, 1);
    CHECK(text != NULL && strstr(text, "\"sst\":1") != NULL && strstr(text, "\"sd\":\"000001\"") != NULL);
    if (text)
        cJSON_free(text);
}

/*
 * An S-NSSAI of the query is served when the SST and the SD of one in the profile are both the same: the S-NSSAI without an SD is not
 * the one with an SD. The perPlmnSnssaiList of the profile overrides its sNssais, and an NF that gave neither serves any S-NSSAI.
 *
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “If not provided, and if the perPlmnSnssaiList attribute is not present, the NF can serve any S-NSSAI.”
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “When present, this IE shall override sNssais IE.”
 */
static void test_bcd1f5dbe768_an_snssai_is_served_when_sst_and_sd_are_the_same(void)
{
    ogs_sbi_nf_instance_t *any, *plain, *per_plmn;
    ogs_s_nssai_t s11 = snssai(1, 1), s12 = snssai(1, 2), s1 = snssai(1, OGS_S_NSSAI_NO_SD_VALUE), s2 = snssai(2, OGS_S_NSSAI_NO_SD_VALUE),
        s33 = snssai(3, 3);
    ogs_plmn_id_t p1 = plmn(1, 1), p2 = plmn(2, 2);

    any = new_nf('a', OpenAPI_nf_type_NEF);
    CHECK(ogs_sbi_nf_instance_serves_s_nssai(any, &s11, NULL) == true);
    CHECK(ogs_sbi_nf_instance_serves_s_nssai(any, &s2, &p1) == true);
    /* an NF that gave no plmnList is one of the PLMN of the NRF (001/01) */
    CHECK(ogs_sbi_nf_instance_serves_s_nssai(any, &s2, &p2) == false);

    plain = new_nf('b', OpenAPI_nf_type_NEF);
    nf_serves(plain, &s11);
    nf_serves(plain, &s2);
    CHECK(ogs_sbi_nf_instance_serves_s_nssai(plain, &s11, NULL) == true);
    CHECK(ogs_sbi_nf_instance_serves_s_nssai(plain, &s2, NULL) == true);
    CHECK(ogs_sbi_nf_instance_serves_s_nssai(plain, &s12, NULL) == false);
    CHECK(ogs_sbi_nf_instance_serves_s_nssai(plain, &s1, NULL) == false);
    CHECK(ogs_sbi_nf_instance_serves_s_nssai(plain, &s33, NULL) == false);

    per_plmn = new_nf('c', OpenAPI_nf_type_NEF);
    nf_serves(per_plmn, &s11);
    nf_serves_in(per_plmn, &p1, &s2);
    nf_serves_in(per_plmn, &p2, &s33);
    CHECK(ogs_sbi_nf_instance_serves_s_nssai(per_plmn, &s11, NULL) == false);
    CHECK(ogs_sbi_nf_instance_serves_s_nssai(per_plmn, &s2, &p1) == true);
    CHECK(ogs_sbi_nf_instance_serves_s_nssai(per_plmn, &s2, &p2) == false);
    CHECK(ogs_sbi_nf_instance_serves_s_nssai(per_plmn, &s33, &p2) == true);
    CHECK(ogs_sbi_nf_instance_serves_s_nssai(per_plmn, &s33, &p1) == false);
    CHECK(ogs_sbi_nf_instance_serves_s_nssai(per_plmn, &s33, NULL) == true);

    ogs_sbi_nf_instance_remove_all();
}

/*
 * The NRF returns the NF instances that have at least one of the S-NSSAIs of the query (in one of the target-plmn-list when the NF
 * has a perPlmnSnssaiList), and the S-NSSAIs of the profile it returns are those of the query that the NF supports.
 *
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “The NRF shall return those NF profiles/NF services of NF (Service) Instances that have at least one of the S-NSSAIs in this list.”
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “the NRF shall assume that the discovery request is for any of the PLMNs it supports.”
 */
static void test_bcd1f5dbe768_the_nrf_returns_the_nfs_that_serve_the_snssais_of_the_query(void)
{
    ogs_sbi_nf_instance_t *a, *b, *c, *d, *e, *f;
    ogs_s_nssai_t s11 = snssai(1, 1), s12 = snssai(1, 2), s22 = snssai(2, 2);
    ogs_plmn_id_t p1 = plmn(1, 1), p2 = plmn(2, 2);
    ogs_sbi_discovery_option_t *option;
    cJSON *json, *profile, *list;

    /*
     * a: the slices 1/1 and 2/2; b: 1/2; c: any; d: 1/1 in the PLMN of the NRF; e: 1/1 in the PLMN 002/02 that it serves alone;
     * f: 2/2 in 001/01 and 1/1 in 002/02. An NF without a plmnList is one of the PLMN of the NRF.
     */
    a = new_nf('a', OpenAPI_nf_type_NEF);
    nf_serves(a, &s11);
    nf_serves(a, &s22);
    b = new_nf('b', OpenAPI_nf_type_NEF);
    nf_serves(b, &s12);
    c = new_nf('c', OpenAPI_nf_type_NEF);
    (void)c;
    d = new_nf('d', OpenAPI_nf_type_NEF);
    nf_serves_in(d, &p1, &s11);
    e = new_nf('e', OpenAPI_nf_type_NEF);
    e->plmn_id[e->num_of_plmn_id++] = p2;
    nf_serves_in(e, &p2, &s11);
    f = new_nf('f', OpenAPI_nf_type_NEF);
    f->plmn_id[f->num_of_plmn_id++] = p1;
    f->plmn_id[f->num_of_plmn_id++] = p2;
    nf_serves_in(f, &p1, &s22);
    nf_serves_in(f, &p2, &s11);

    /* no target-plmn-list: any of the PLMNs the NF supports (f serves 1/1 in one of its two, e in the only one it has) */
    option = option_with_snssai(1, 1);
    CHECK_STR("acdef", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);

    option = option_with_snssai(1, 2);
    CHECK_STR("bc", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);

    /* the SD that is absent is not an SD that is present */
    option = option_with_snssai(1, OGS_S_NSSAI_NO_SD_VALUE);
    CHECK_STR("c", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);

    /* the PLMNs of the target-plmn-list: the NF with the per PLMN list serves the slice in the PLMN it gave for it */
    option = option_with_snssai(1, 1);
    ogs_sbi_discovery_option_add_target_plmn_list(option, &p1);
    CHECK_STR("acd", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);

    option = option_with_snssai(1, 1);
    ogs_sbi_discovery_option_add_target_plmn_list(option, &p2);
    CHECK_STR("ef", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);

    /* the profile that is returned has the S-NSSAIs that are both requested and supported (a supports 1/1 and 2/2) */
    option = option_with_snssai(1, 1);
    CHECK_STR("acdef", discover(OpenAPI_nf_type_NEF, option));
    json = answer_body ? cJSON_Parse(answer_body) : NULL;
    profile = profile_in_answer(json, 'a');
    list = profile ? cJSON_GetObjectItemCaseSensitive(profile, "sNssais") : NULL;
    CHECK(cJSON_IsArray(list) && cJSON_GetArraySize(list) == 1);
    CHECK(cJSON_IsArray(list) && cJSON_GetArraySize(list) == 1 &&
            cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(list, 0), "sst")->valueint == 1);
    profile = profile_in_answer(json, 'd');
    list = profile ? cJSON_GetObjectItemCaseSensitive(profile, "perPlmnSnssaiList") : NULL;
    CHECK(cJSON_IsArray(list) && cJSON_GetArraySize(list) == 1);
    /* f supports 2/2 in 001/01 (not requested: that entry is left out) and 1/1 in 002/02 */
    profile = profile_in_answer(json, 'f');
    list = profile ? cJSON_GetObjectItemCaseSensitive(profile, "perPlmnSnssaiList") : NULL;
    CHECK(cJSON_IsArray(list) && cJSON_GetArraySize(list) == 1);
    if (json)
        cJSON_Delete(json);
    ogs_sbi_discovery_option_free(option);

    ogs_sbi_nf_instance_remove_all();
}

/*
 * The plmn-specific-snssai-list of the query: the NRF returns the NF instances that support at least one of its S-NSSAIs in the PLMN
 * it is given for, and the per PLMN list of the profile returned is the intersection of the two lists.
 *
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “The NRF shall return the NF profiles that have at least one S-NSSAI supported in any of the PLMNs provided in this list.”
 */
static void test_bcd1f5dbe768_the_nrf_applies_the_per_plmn_list_of_the_query(void)
{
    ogs_sbi_nf_instance_t *a, *d, *e;
    ogs_s_nssai_t s11 = snssai(1, 1), s22 = snssai(2, 2), s33 = snssai(3, 3);
    ogs_plmn_id_t p1 = plmn(1, 1), p2 = plmn(2, 2);
    ogs_sbi_discovery_option_t *option;
    cJSON *json, *profile, *list, *entry;

    a = new_nf('a', OpenAPI_nf_type_NEF);
    nf_serves(a, &s11);
    d = new_nf('d', OpenAPI_nf_type_NEF);
    d->plmn_id[d->num_of_plmn_id++] = p1;
    d->plmn_id[d->num_of_plmn_id++] = p2;
    nf_serves_in(d, &p1, &s11);
    nf_serves_in(d, &p2, &s22);
    e = new_nf('e', OpenAPI_nf_type_NEF);
    e->plmn_id[e->num_of_plmn_id++] = p2;
    nf_serves_in(e, &p2, &s11);

    /* 1/1 in the PLMN 002/02: only e supports it there (a is an NF of the PLMN of the NRF, d has 2/2 there) */
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_add_plmn_specific_snssai_list(option, &p2, &s11);
    CHECK_STR("e", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);

    /* 1/1 in 001/01 and 2/2 in 002/02: a and d */
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_add_plmn_specific_snssai_list(option, &p1, &s11);
    ogs_sbi_discovery_option_add_plmn_specific_snssai_list(option, &p2, &s22);
    ogs_sbi_discovery_option_add_plmn_specific_snssai_list(option, &p2, &s33);
    CHECK_STR("ad", discover(OpenAPI_nf_type_NEF, option));
    json = answer_body ? cJSON_Parse(answer_body) : NULL;
    profile = profile_in_answer(json, 'd');
    list = profile ? cJSON_GetObjectItemCaseSensitive(profile, "perPlmnSnssaiList") : NULL;
    CHECK(cJSON_IsArray(list) && cJSON_GetArraySize(list) == 2);
    cJSON_ArrayForEach(entry, list) {
        cJSON *s_nssai_list = cJSON_GetObjectItemCaseSensitive(entry, "sNssaiList");

        CHECK(cJSON_IsArray(s_nssai_list) && cJSON_GetArraySize(s_nssai_list) == 1);
    }
    if (json)
        cJSON_Delete(json);
    ogs_sbi_discovery_option_free(option);

    ogs_sbi_nf_instance_remove_all();
}

/*
 * An NF instance whose status is SUSPENDED or UNDISCOVERABLE cannot be discovered by other NFs.
 *
 * TS 29.510 V19.8.0 clause 6.1.6.3.7: “An NF instance cannot be discovered by other NFs if the NF status is set to "SUSPENDED" or "UNDISCOVERABLE".”
 */
static void test_88abee9def38_a_suspended_or_undiscoverable_nf_is_not_discovered(void)
{
    ogs_sbi_nf_instance_t *a, *b, *c, *d;
    ogs_sbi_discovery_option_t *option;

    a = new_nf('a', OpenAPI_nf_type_NEF);
    b = new_nf('b', OpenAPI_nf_type_NEF);
    c = new_nf('c', OpenAPI_nf_type_NEF);
    d = new_nf('d', OpenAPI_nf_type_NEF);
    ogs_sbi_nf_instance_set_status(b, OpenAPI_nf_status_SUSPENDED);
    ogs_sbi_nf_instance_set_status(c, OpenAPI_nf_status_UNDISCOVERABLE);
    ogs_sbi_nf_instance_set_status(d, OpenAPI_nf_status_REGISTERED);

    CHECK(ogs_sbi_nf_instance_is_discoverable(a) == true);
    CHECK(ogs_sbi_nf_instance_is_discoverable(b) == false);
    CHECK(ogs_sbi_nf_instance_is_discoverable(c) == false);
    CHECK(ogs_sbi_nf_instance_is_discoverable(d) == true);

    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_set_target_nf_instance_id(option, id_of('a'));
    CHECK_STR("a", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);

    option = ogs_sbi_discovery_option_new();
    CHECK_STR("ad", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);

    ogs_sbi_nf_instance_remove_all();
}

static void set_domains(ogs_sbi_nf_instance_t *nf_instance, const char *first, const char *second)
{
    nf_instance->allowed_nf_domain[nf_instance->num_of_allowed_nf_domain++] = ogs_strdup(first);
    if (second)
        nf_instance->allowed_nf_domain[nf_instance->num_of_allowed_nf_domain++] = ogs_strdup(second);
}

/*
 * The NRF returns the NF profiles that include an entry in allowedNfDomains that matches the domain of the requester, the PLMN of the
 * requester among allowedPlmns, and a slice of the requester among allowedNssais; a requester that gave none of it gets the NF
 * profiles that do not have the attribute, and the FQDN of a requester of another PLMN is ignored.
 *
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “The NRF shall use this to return only those NF profiles that include at least one NF service containing an entry in the "allowedNfDomains" list (see clause 6.1.6.2.3) that matches the domain of the requester NF.”
 */
static void test_bcd1f5dbe768_the_nrf_returns_the_nfs_that_allow_the_requester(void)
{
    ogs_sbi_nf_instance_t *open_nf, *domains, *plmns, *slices, *amf;
    ogs_s_nssai_t s11 = snssai(1, 1), s12 = snssai(1, 2);
    ogs_plmn_id_t p1 = plmn(1, 1), p2 = plmn(2, 2);
    ogs_sbi_discovery_option_t *option;

    open_nf = new_nf('a', OpenAPI_nf_type_NEF);
    domains = new_nf('b', OpenAPI_nf_type_NEF);
    set_domains(domains, "^[a-z0-9]+\\.region1\\.example\\.net$", "^nef\\.example\\.org$");
    plmns = new_nf('c', OpenAPI_nf_type_NEF);
    plmns->allowed_plmn[plmns->num_of_allowed_plmn++] = p1;
    slices = new_nf('d', OpenAPI_nf_type_NEF);
    slices->allowed_nssai[slices->num_of_allowed_nssai++] = s11;
    (void)open_nf;

    /* the FQDN of the query against the domains: one of the entries matches */
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_set_requester_nf_instance_fqdn(option, "amf1.region1.example.net");
    CHECK_STR("abcd", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);

    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_set_requester_nf_instance_fqdn(option, "nef.example.org");
    CHECK_STR("abcd", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);

    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_set_requester_nf_instance_fqdn(option, "amf1.region2.example.net");
    CHECK_STR("acd", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);

    /* no FQDN in the query: the one the requester registered is taken */
    amf = new_nf('f', OpenAPI_nf_type_AMF);
    amf->fqdn = ogs_strdup("amf2.region1.example.net");
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_set_requester_nf_instance_id(option, id_of('f'));
    CHECK_STR("abcd", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);

    /* no domain at all: only the NFs that do not restrict the domains */
    option = ogs_sbi_discovery_option_new();
    CHECK_STR("acd", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);

    /* a requester of another PLMN: its FQDN is ignored, the PLMN it gives is not among those allowed by c */
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_set_requester_nf_instance_fqdn(option, "amf1.region1.example.net");
    ogs_sbi_discovery_option_add_requester_plmn_list(option, &p2);
    CHECK_STR("ad", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);

    /* the PLMN of the requester is one that c allows */
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_add_requester_plmn_list(option, &p1);
    CHECK_STR("acd", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);

    /* the slices of the requester against allowedNssais */
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_add_requester_snssais(option, &s11);
    CHECK_STR("acd", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);

    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_add_requester_snssais(option, &s12);
    CHECK_STR("ac", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);

    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_add_requester_snssais(option, &s12);
    ogs_sbi_discovery_option_add_requester_snssais(option, &s11);
    CHECK_STR("acd", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);

    /* the slices of the requester per PLMN: allowedNssais and allowedPlmns are both applied */
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_add_requester_plmn_specific_snssai_list(option, &p1, &s11);
    CHECK_STR("acd", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);

    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_add_requester_plmn_specific_snssai_list(option, &p1, &s12);
    CHECK_STR("ac", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);

    ogs_sbi_nf_instance_remove_all();
}


/*
 * The NF instance "x" registered with the profile that the JSON text carries, as the NRF takes a registration: the text is parsed as an
 * NFProfile and stored in the NF instance. extra is the members of the profile after nfStatus (a comma first), or empty.
 */
static ogs_sbi_nf_instance_t *register_json(char x, OpenAPI_nf_type_e type, const char *extra)
{
    ogs_sbi_nf_instance_t *nf_instance = new_nf(x, type);
    char text[2048];
    cJSON *json;
    OpenAPI_nf_profile_t *profile;

    snprintf(text, sizeof(text), "{\"nfInstanceId\":\"%s\",\"nfType\":\"%s\",\"nfStatus\":\"REGISTERED\"%s}",
            id_of(x), OpenAPI_nf_type_ToString(type), extra);
    json = cJSON_Parse(text);
    CHECK(json != NULL);
    profile = json ? OpenAPI_nf_profile_parseFromJSON(json) : NULL;
    CHECK(profile != NULL);
    if (profile) {
        CHECK(ogs_nnrf_nfm_handle_nf_profile(nf_instance, profile) == true);
        OpenAPI_nf_profile_free(profile);
    }
    if (json)
        cJSON_Delete(json);
    return nf_instance;
}

/* the members of the ExtSnssai of the NF profile "x" in the last answer: its list "key" as the text of a JSON array, or NULL */
static char *members_in_answer(char x, const char *key)
{
    cJSON *json = answer_body ? cJSON_Parse(answer_body) : NULL, *profile = profile_in_answer(json, x), *list;
    char *text = NULL;

    list = profile ? cJSON_GetObjectItemCaseSensitive(profile, key) : NULL;
    if (list)
        text = cJSON_PrintUnformatted(list);
    if (json)
        cJSON_Delete(json);
    return text;
}

/*
 * The NRF keeps the perPlmnSnssaiList, the allowedPlmns, the allowedNfDomains and the shutdownTime that an NF registers, and returns
 * them with the profile.
 *
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “PLMNs allowed to access the NF instance.”
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “When present, it shall indicate the timestamp when the NF Instance is planned to be shut down.”
 */
static void test_88abee9def38_the_profile_keeps_the_per_plmn_list_the_allowed_attributes_and_the_shutdown_time(void)
{
    ogs_sbi_nf_instance_t *source, *stored;
    OpenAPI_nf_profile_t *profile, *parsed = NULL, *again;
    ogs_s_nssai_t s11 = snssai(1, 1), s2 = snssai(2, OGS_S_NSSAI_NO_SD_VALUE);
    ogs_plmn_id_t p1 = plmn(1, 1), p2 = plmn(2, 2);
    cJSON *json;
    char *text;

    source = new_nf('a', OpenAPI_nf_type_NEF);
    nf_serves_in(source, &p1, &s11);
    nf_serves_in(source, &p1, &s2);
    nf_serves_in(source, &p2, &s2);
    source->allowed_plmn[source->num_of_allowed_plmn++] = p1;
    source->allowed_plmn[source->num_of_allowed_plmn++] = p2;
    set_domains(source, "^a\\.example\\.net$", "^b\\.example\\.net$");
    ogs_sbi_nf_instance_set_status(source, OpenAPI_nf_status_UNDISCOVERABLE);
    source->shutdown_time = ogs_strdup("2026-12-31T23:00:00.000000+01:00");

    profile = ogs_nnrf_nfm_build_nf_profile(source, OpenAPI_service_name_NULL, NULL, false);
    CHECK(profile != NULL);
    if (!profile) {
        ogs_sbi_nf_instance_remove_all();
        return;
    }
    CHECK(profile->per_plmn_snssai_list != NULL && profile->per_plmn_snssai_list->count == 2);
    CHECK(profile->allowed_plmns != NULL && profile->allowed_plmns->count == 2);
    CHECK(profile->allowed_nf_domains != NULL && profile->allowed_nf_domains->count == 2);
    CHECK_STR("2026-12-31T23:00:00.000000+01:00", profile->shutdown_time);

    /* what the NRF receives: the JSON text of the profile, parsed, then stored in an NF instance of its own */
    json = OpenAPI_nf_profile_convertToJSON(profile);
    text = json ? cJSON_PrintUnformatted(json) : NULL;
    if (json)
        cJSON_Delete(json);
    CHECK(text != NULL && strstr(text, "\"perPlmnSnssaiList\"") != NULL && strstr(text, "\"allowedPlmns\"") != NULL &&
            strstr(text, "\"allowedNfDomains\"") != NULL && strstr(text, "\"shutdownTime\"") != NULL);
    if (text) {
        json = cJSON_Parse(text);
        parsed = json ? OpenAPI_nf_profile_parseFromJSON(json) : NULL;
        if (json)
            cJSON_Delete(json);
        cJSON_free(text);
    }
    CHECK(parsed != NULL);
    stored = new_nf('b', OpenAPI_nf_type_NEF);
    if (parsed) {
        CHECK(ogs_nnrf_nfm_handle_nf_profile(stored, parsed) == true);
        CHECK(stored->num_of_per_plmn_snssai == 2);
        if (stored->num_of_per_plmn_snssai == 2) {
            CHECK(memcmp(&stored->per_plmn_snssai[0].plmn_id, &p1, OGS_PLMN_ID_LEN) == 0);
            CHECK(stored->per_plmn_snssai[0].num_of_s_nssai == 2);
            CHECK(stored->per_plmn_snssai[1].num_of_s_nssai == 1 && stored->per_plmn_snssai[1].s_nssai[0].sst == 2);
        }
        CHECK(stored->num_of_allowed_plmn == 2);
        CHECK(stored->num_of_allowed_nf_domain == 2);
        if (stored->num_of_allowed_nf_domain == 2)
            CHECK_STR("^b\\.example\\.net$", stored->allowed_nf_domain[1]);
        CHECK_STR("2026-12-31T23:00:00.000000+01:00", stored->shutdown_time);

        /* the stored values are the ones the profile returned by the NRF has */
        again = ogs_nnrf_nfm_build_nf_profile(stored, OpenAPI_service_name_NULL, NULL, false);
        CHECK(again != NULL);
        if (again) {
            CHECK(again->per_plmn_snssai_list != NULL && again->per_plmn_snssai_list->count == 2);
            CHECK(again->allowed_plmns != NULL && again->allowed_plmns->count == 2);
            CHECK(again->allowed_nf_domains != NULL && again->allowed_nf_domains->count == 2);
            CHECK_STR("2026-12-31T23:00:00.000000+01:00", again->shutdown_time);
            ogs_nnrf_nfm_free_nf_profile(again);
        }
        OpenAPI_nf_profile_free(parsed);
    }
    ogs_nnrf_nfm_free_nf_profile(profile);
    ogs_sbi_nf_instance_remove_all();
}


/*
 * An ExtSnssai of the NF profile with sdRanges stands for every S-NSSAI of its SST whose SD is in one of the ranges, and one with
 * wildcardSd for every S-NSSAI of its SST (the one without an SD too). A query S-NSSAI is served when it is one of them; the profile that
 * the NRF returns carries the S-NSSAI of the query, not the range.
 *
 * TS 29.571 V19.8.0 clause 5.4.4.66: “When present, it shall contain the range(s) of Slice Differentiator values supported for the Slice/Service Type value indicated in the sst attribute of the Snssai data type (see clause 5.4.4.2).”
 * TS 29.571 V19.8.0 clause 5.4.4.66: “When present, it shall be set to true, to indicate that all SD values are supported for the Slice/Service Type value indicated in the sst attribute of the Snssai data type (see clause 5.4.4.2).”
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “The S-NSSAIs included in the sNssais and perPlmnSnssaiList IEs in the NF profiles/NF services of NF (Service) Instances returned by the NRF shall be an interclause of the S-NSSAIs requested and the S-NSSAIs supported by those NF (Service) Instances.”
 */
static void test_88abee9def38_the_sd_ranges_and_the_wildcard_sd_of_the_profile_serve_the_snssais_of_the_query(void)
{
    ogs_sbi_discovery_option_t *option;
    ogs_sbi_nf_instance_t *a;
    OpenAPI_nf_profile_t *again;
    cJSON *json;
    char *text;

    a = register_json('a', OpenAPI_nf_type_NEF,
            ",\"sNssais\":[{\"sst\":1,\"sd\":\"000010\",\"sdRanges\":[{\"start\":\"000010\",\"end\":\"0000ff\"},{\"start\":\"000400\",\"end\":\"0004ff\"}]}]");
    register_json('b', OpenAPI_nf_type_NEF, ",\"sNssais\":[{\"sst\":2,\"sd\":\"000001\",\"wildcardSd\":true}]");
    register_json('c', OpenAPI_nf_type_NEF, ",\"sNssais\":[{\"sst\":1,\"sd\":\"000200\"}]");
    new_nf('e', OpenAPI_nf_type_NEF);   /* serves any S-NSSAI: it is in every answer, which is then never empty */

    option = option_with_snssai(1, 0x000020);
    CHECK_STR("ae", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);
    option = option_with_snssai(1, 0x0000ff);
    CHECK_STR("ae", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);
    option = option_with_snssai(1, 0x000410);
    CHECK_STR("ae", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);
    option = option_with_snssai(1, 0x000100);
    CHECK_STR("e", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);
    option = option_with_snssai(1, 0x000200);
    CHECK_STR("ce", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);
    option = option_with_snssai(2, 0xabcdef);
    CHECK_STR("be", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);
    /* the SST without an SD is one of the S-NSSAIs of the wildcard */
    option = option_with_snssai(2, OGS_S_NSSAI_NO_SD_VALUE);
    CHECK_STR("be", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);
    option = option_with_snssai(3, 1);
    CHECK_STR("e", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);

    /* the profile of a that the NRF returns for 1/000020 has that S-NSSAI, and no range */
    option = option_with_snssai(1, 0x000020);
    CHECK_STR("ae", discover(OpenAPI_nf_type_NEF, option));
    text = members_in_answer('a', "sNssais");
    CHECK(text != NULL && strstr(text, "\"sd\":\"000020\"") != NULL && strstr(text, "sdRanges") == NULL);
    if (text)
        cJSON_free(text);
    ogs_sbi_discovery_option_free(option);

    /* the profile that the NRF keeps has the ranges and the wildcard it was given */
    again = ogs_nnrf_nfm_build_nf_profile(a, OpenAPI_service_name_NULL, NULL, false);
    CHECK(again != NULL);
    if (again) {
        json = OpenAPI_nf_profile_convertToJSON(again);
        text = json ? cJSON_PrintUnformatted(json) : NULL;
        CHECK(text != NULL && strstr(text, "\"start\":\"000400\",\"end\":\"0004ff\"") != NULL);
        if (text)
            cJSON_free(text);
        if (json)
            cJSON_Delete(json);
        ogs_nnrf_nfm_free_nf_profile(again);
    }
    again = ogs_nnrf_nfm_build_nf_profile(ogs_sbi_nf_instance_find(id_of('b')), OpenAPI_service_name_NULL, NULL, false);
    CHECK(again != NULL);
    if (again) {
        json = OpenAPI_nf_profile_convertToJSON(again);
        text = json ? cJSON_PrintUnformatted(json) : NULL;
        CHECK(text != NULL && strstr(text, "\"wildcardSd\":true") != NULL);
        if (text)
            cJSON_free(text);
        if (json)
            cJSON_Delete(json);
        ogs_nnrf_nfm_free_nf_profile(again);
    }

    ogs_sbi_nf_instance_remove_all();
}

/*
 * The S-NSSAIs of the per PLMN list of the NF profile and of the query are ExtSnssai as well: a range or the wildcard in either list
 * serves the S-NSSAIs of the other that are in it, and the per PLMN list that the NRF returns is the intersection of the two.
 *
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “The per PLMN list of S-NSSAIs included in the NF profile returned by the NRF shall be an interclause of the list requested and the list registered in the NF profile.”
 */
static void test_bcd1f5dbe768_the_sd_ranges_and_the_wildcard_sd_serve_the_per_plmn_list_of_the_query(void)
{
    ogs_sbi_discovery_option_t *option;
    ogs_plmn_id_t p1 = plmn(1, 1);
    ogs_s_nssai_t s = snssai(1, 0x000020);
    char *text;

    register_json('f', OpenAPI_nf_type_NEF,
            ",\"plmnList\":[{\"mcc\":\"001\",\"mnc\":\"01\"}],\"perPlmnSnssaiList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},"
            "\"sNssaiList\":[{\"sst\":1,\"sd\":\"000010\",\"sdRanges\":[{\"start\":\"000010\",\"end\":\"0000ff\"}]}]}]");
    register_json('g', OpenAPI_nf_type_NEF,
            ",\"plmnList\":[{\"mcc\":\"001\",\"mnc\":\"01\"}],\"perPlmnSnssaiList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},"
            "\"sNssaiList\":[{\"sst\":1,\"sd\":\"000300\"}]}]");
    new_nf('e', OpenAPI_nf_type_NEF);

    /* a plain S-NSSAI of the query in the range of f: f has it, and the list returned has that S-NSSAI and no range */
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_add_plmn_specific_snssai_list(option, &p1, &s);
    CHECK_STR("ef", discover(OpenAPI_nf_type_NEF, option));
    text = members_in_answer('f', "perPlmnSnssaiList");
    CHECK(text != NULL && strstr(text, "\"sd\":\"000020\"") != NULL && strstr(text, "sdRanges") == NULL);
    if (text)
        cJSON_free(text);
    ogs_sbi_discovery_option_free(option);

    /* a range of the query that has the S-NSSAI of g */
    option = ogs_sbi_discovery_option_new();
    CHECK_STR("eg", discover_with(OpenAPI_nf_type_NEF, option, "plmn-specific-snssai-list",
            "[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"sNssaiList\":[{\"sst\":1,\"sd\":\"000250\","
            "\"sdRanges\":[{\"start\":\"000200\",\"end\":\"000400\"}]}]}]"));
    text = members_in_answer('g', "perPlmnSnssaiList");
    CHECK(text != NULL && strstr(text, "\"sd\":\"000300\"") != NULL && strstr(text, "sdRanges") == NULL);
    if (text)
        cJSON_free(text);
    ogs_sbi_discovery_option_free(option);

    /* the wildcard of the query has every S-NSSAI of that SST in the profile */
    option = ogs_sbi_discovery_option_new();
    CHECK_STR("efg", discover_with(OpenAPI_nf_type_NEF, option, "plmn-specific-snssai-list",
            "[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"sNssaiList\":[{\"sst\":1,\"sd\":\"000001\",\"wildcardSd\":true}]}]"));
    ogs_sbi_discovery_option_free(option);

    /* a range of the query and a range of the profile: the list returned has the SDs that are in both */
    option = ogs_sbi_discovery_option_new();
    CHECK_STR("efg", discover_with(OpenAPI_nf_type_NEF, option, "plmn-specific-snssai-list",
            "[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"sNssaiList\":[{\"sst\":1,\"sd\":\"000050\","
            "\"sdRanges\":[{\"start\":\"000050\",\"end\":\"000fff\"}]}]}]"));
    text = members_in_answer('f', "perPlmnSnssaiList");
    CHECK(text != NULL && strstr(text, "\"start\":\"000050\",\"end\":\"0000ff\"") != NULL);
    if (text)
        cJSON_free(text);
    ogs_sbi_discovery_option_free(option);

    /* the S-NSSAI of the query that is in no range */
    option = ogs_sbi_discovery_option_new();
    CHECK_STR("e", discover_with(OpenAPI_nf_type_NEF, option, "plmn-specific-snssai-list",
            "[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"sNssaiList\":[{\"sst\":1,\"sd\":\"000100\"}]}]"));
    ogs_sbi_discovery_option_free(option);

    ogs_sbi_nf_instance_remove_all();
}

/*
 * The S-NSSAIs of the requester are ExtSnssai, and so are the allowedNssais of the NF profile: an NF is returned when one of the slices
 * that the requester gives is one of those that the profile allows, with the ranges and the wildcard of either side.
 *
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “The NRF shall use this to return only those NF profiles of NF Instances allowing to be discovered from at least one network slice identified by this IE, according to the "allowedNssais" list in the NF Profile and NF Service (see clause 6.1.6.2.2 and 6.1.6.2.3).”
 */
static void test_bcd1f5dbe768_the_sd_ranges_and_the_wildcard_sd_serve_the_slices_of_the_requester(void)
{
    ogs_sbi_discovery_option_t *option;

    register_json('a', OpenAPI_nf_type_NEF, ",\"allowedNssais\":[{\"sst\":1,\"sd\":\"000055\"}]");
    register_json('b', OpenAPI_nf_type_NEF, ",\"allowedNssais\":[{\"sst\":1,\"sd\":\"000001\",\"wildcardSd\":true}]");
    register_json('c', OpenAPI_nf_type_NEF,
            ",\"allowedNssais\":[{\"sst\":1,\"sd\":\"000100\",\"sdRanges\":[{\"start\":\"000100\",\"end\":\"0001ff\"}]}]");
    register_json('d', OpenAPI_nf_type_NEF, ",\"allowedNssais\":[{\"sst\":2,\"sd\":\"000001\"}]");
    new_nf('e', OpenAPI_nf_type_NEF);

    /* the NRF keeps the range of allowedNssais as it was registered: the profile of c has it */
    {
        OpenAPI_nf_profile_t *kept = ogs_nnrf_nfm_build_nf_profile(
                ogs_sbi_nf_instance_find(id_of('c')), OpenAPI_service_name_NULL, NULL, false);
        cJSON *json = kept ? OpenAPI_nf_profile_convertToJSON(kept) : NULL;
        char *text = json ? cJSON_PrintUnformatted(json) : NULL;

        CHECK(text != NULL && strstr(text, "\"start\":\"000100\",\"end\":\"0001ff\"") != NULL);
        if (text)
            cJSON_free(text);
        if (json)
            cJSON_Delete(json);
        if (kept)
            ogs_nnrf_nfm_free_nf_profile(kept);
    }

    /* a range of the requester that has the slice of a, and the wildcard of b */
    option = ogs_sbi_discovery_option_new();
    CHECK_STR("abe", discover_with(OpenAPI_nf_type_NEF, option, "requester-snssais",
            "[{\"sst\":1,\"sd\":\"000050\",\"sdRanges\":[{\"start\":\"000040\",\"end\":\"000060\"}]}]"));
    ogs_sbi_discovery_option_free(option);

    /* a slice in the range of c, and in the wildcard of b */
    option = ogs_sbi_discovery_option_new();
    CHECK_STR("bce", discover_with(OpenAPI_nf_type_NEF, option, "requester-snssais", "[{\"sst\":1,\"sd\":\"000150\"}]"));
    ogs_sbi_discovery_option_free(option);

    /* the wildcard of the requester has the slices of a, b and c */
    option = ogs_sbi_discovery_option_new();
    CHECK_STR("abce", discover_with(OpenAPI_nf_type_NEF, option, "requester-snssais",
            "[{\"sst\":1,\"sd\":\"000150\",\"wildcardSd\":true}]"));
    ogs_sbi_discovery_option_free(option);

    /* a range of the requester that overlaps the range of c only in part */
    option = ogs_sbi_discovery_option_new();
    CHECK_STR("bce", discover_with(OpenAPI_nf_type_NEF, option, "requester-snssais",
            "[{\"sst\":1,\"sd\":\"0001a0\",\"sdRanges\":[{\"start\":\"0001a0\",\"end\":\"000300\"}]}]"));
    ogs_sbi_discovery_option_free(option);

    /* a range that is past the range of c */
    option = ogs_sbi_discovery_option_new();
    CHECK_STR("be", discover_with(OpenAPI_nf_type_NEF, option, "requester-snssais",
            "[{\"sst\":1,\"sd\":\"000200\",\"sdRanges\":[{\"start\":\"000200\",\"end\":\"000300\"}]}]"));
    ogs_sbi_discovery_option_free(option);

    /* the slices of the requester per PLMN */
    option = ogs_sbi_discovery_option_new();
    CHECK_STR("abe", discover_with(OpenAPI_nf_type_NEF, option, "requester-plmn-specific-snssai-list",
            "[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"sNssaiList\":[{\"sst\":1,\"sd\":\"000050\","
            "\"sdRanges\":[{\"start\":\"000040\",\"end\":\"000060\"}]}]}]"));
    ogs_sbi_discovery_option_free(option);

    ogs_sbi_nf_instance_remove_all();
}


/* the text of an NFService (an element of nfServices) with the extra members after nfServiceStatus (a comma first, or empty) */
#define SERVICE(__id, __name, __extra) \
    "{\"serviceInstanceId\":\"" __id "\",\"serviceName\":\"" __name "\",\"versions\":[{\"apiVersionInUri\":\"v1\"," \
    "\"apiFullVersion\":\"1.0.0\"}],\"scheme\":\"http\",\"nfServiceStatus\":\"REGISTERED\"" __extra "}"

/*
 * An NF service has its own allowedNfTypes, allowedPlmns, allowedNfDomains and allowedNssais. The attribute of the NF service prevails
 * over the one of the profile, the profile applies to a service that has none, and the PLMNs of the profile are allowed to a service
 * that has allowedPlmns. The NRF returns the NF when one of its NF services that the query asks for allows the requester, and the
 * profile it returns has the NF services that allow the requester.
 *
 * TS 29.510 V19.8.0 clause 6.1.6.2.3: “If this attribute is present in the NFService and in the NF profile, the attribute from the NFService shall prevail.”
 * TS 29.510 V19.8.0 clause 6.1.6.2.3: “If this attribute is absent in the NF Service, but it is present in the NF Profile, the attribute from the NF Profile shall be applied.”
 * TS 29.510 V19.8.0 clause 6.1.6.2.3: “When included, the allowedPlmns attribute needs not include the PLMN ID(s) registered in the plmnList attribute of the NF Profile, i.e. the PLMN ID(s) registered in the NF Profile shall be considered to be allowed to access the service instance.”
 */
static void test_88abee9def38_an_nf_service_has_its_own_allowed_attributes_that_prevail_over_the_profile(void)
{
    ogs_sbi_discovery_option_t *option;
    ogs_plmn_id_t p1 = plmn(1, 1), p3 = plmn(3, 3), p4 = plmn(4, 4);
    ogs_s_nssai_t s11 = snssai(1, 1), s12 = snssai(1, 2);
    char *text;

    /* the domain: the profile allows another one than the service does, the service of c that does not allow it is left out */
    register_json('a', OpenAPI_nf_type_NEF, ",\"allowedNfDomains\":[\"^other\\\\.net$\"],\"nfServices\":["
            SERVICE("s1", "nnef-eventexposure", ",\"allowedNfDomains\":[\"^amf1\\\\.region1\\\\.example\\\\.net$\"]") "]");
    register_json('b', OpenAPI_nf_type_NEF, ",\"nfServices\":["
            SERVICE("s1", "nnef-eventexposure", ",\"allowedNfDomains\":[\"^x$\"]") "]");
    register_json('c', OpenAPI_nf_type_NEF, ",\"nfServices\":["
            SERVICE("s1", "nnef-eventexposure", ",\"allowedNfDomains\":[\"^x$\"]") ","
            SERVICE("s2", "nnef-pfdmanagement", "") "]");
    /* the profile applies to the service that has no domain of its own */
    register_json('d', OpenAPI_nf_type_NEF, ",\"allowedNfDomains\":[\"^x$\"],\"nfServices\":["
            SERVICE("s1", "nnef-eventexposure", "") "]");
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_set_requester_nf_instance_fqdn(option, "amf1.region1.example.net");
    CHECK_STR("ac", discover(OpenAPI_nf_type_NEF, option));
    text = members_in_answer('c', "nfServices");
    CHECK(text != NULL && strstr(text, "\"s2\"") != NULL && strstr(text, "\"s1\"") == NULL);
    if (text)
        cJSON_free(text);
    /* the service is in the answer, without its authorization attributes (TS 29.510 V19.8.0 table 6.2.6.2.2-1) */
    text = members_in_answer('a', "nfServices");
    CHECK(text != NULL && strstr(text, "\"s1\"") != NULL && strstr(text, "\"allowedNfDomains\"") == NULL);
    if (text)
        cJSON_free(text);
    ogs_sbi_discovery_option_free(option);
    ogs_sbi_nf_instance_remove_all();

    /* the service that the query asks for is the one that has to allow the requester */
    register_json('c', OpenAPI_nf_type_NEF, ",\"nfServices\":["
            SERVICE("s1", "nnef-eventexposure", ",\"allowedNfDomains\":[\"^x$\"]") ","
            SERVICE("s2", "nnef-pfdmanagement", "") "]");
    register_json('e', OpenAPI_nf_type_NEF, ",\"nfServices\":[" SERVICE("s1", "nnef-eventexposure", "") "]");
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_add_service_names(option, OpenAPI_service_name_nnef_eventexposure);
    ogs_sbi_discovery_option_set_requester_nf_instance_fqdn(option, "amf1.region1.example.net");
    CHECK_STR("e", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);
    ogs_sbi_nf_instance_remove_all();

    /* the PLMNs: the service allows 003/03 and the PLMNs of the profile (001/01), not 004/04 */
    register_json('a', OpenAPI_nf_type_NEF, ",\"plmnList\":[{\"mcc\":\"001\",\"mnc\":\"01\"}],\"allowedPlmns\":[{\"mcc\":\"002\",\"mnc\":\"02\"}],"
            "\"nfServices\":[" SERVICE("s1", "nnef-eventexposure", ",\"allowedPlmns\":[{\"mcc\":\"003\",\"mnc\":\"03\"}]") "]");
    new_nf('e', OpenAPI_nf_type_NEF);
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_add_requester_plmn_list(option, &p3);
    CHECK_STR("ae", discover(OpenAPI_nf_type_NEF, option));
    text = members_in_answer('a', "nfServices");
    CHECK(text != NULL && strstr(text, "\"s1\"") != NULL && strstr(text, "\"allowedPlmns\"") == NULL);
    if (text)
        cJSON_free(text);
    ogs_sbi_discovery_option_free(option);
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_add_requester_plmn_list(option, &p1);
    CHECK_STR("ae", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_add_requester_plmn_list(option, &p4);
    CHECK_STR("e", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);
    ogs_sbi_nf_instance_remove_all();

    /* the slices: the service allows 1/000001 whatever the profile allows */
    register_json('a', OpenAPI_nf_type_NEF, ",\"allowedNssais\":[{\"sst\":1,\"sd\":\"000002\"}],\"nfServices\":["
            SERVICE("s1", "nnef-eventexposure", ",\"allowedNssais\":[{\"sst\":1,\"sd\":\"000001\"}]") "]");
    new_nf('e', OpenAPI_nf_type_NEF);
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_add_requester_snssais(option, &s11);
    CHECK_STR("ae", discover(OpenAPI_nf_type_NEF, option));
    text = members_in_answer('a', "nfServices");
    CHECK(text != NULL && strstr(text, "\"s1\"") != NULL && strstr(text, "\"allowedNssais\"") == NULL);
    if (text)
        cJSON_free(text);
    ogs_sbi_discovery_option_free(option);
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_add_requester_snssais(option, &s12);
    CHECK_STR("e", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);
    ogs_sbi_nf_instance_remove_all();

    /* the NF type (the requester of the test is an AMF): the service allows the AMF, the profile does not */
    register_json('a', OpenAPI_nf_type_NEF, ",\"allowedNfTypes\":[\"SMF\"],\"nfServices\":["
            SERVICE("s1", "nnef-eventexposure", ",\"allowedNfTypes\":[\"AMF\"]") "]");
    register_json('b', OpenAPI_nf_type_NEF, ",\"allowedNfTypes\":[\"AMF\"],\"nfServices\":["
            SERVICE("s1", "nnef-eventexposure", ",\"allowedNfTypes\":[\"SMF\"]") "]");
    new_nf('e', OpenAPI_nf_type_NEF);
    option = ogs_sbi_discovery_option_new();
    CHECK_STR("ae", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);
    ogs_sbi_nf_instance_remove_all();
}

/*
 * The S-NSSAIs of an NF service prevail over those of the NF instance (its perPlmnSnssaiList overrides its sNssais): the NRF returns
 * the NF for an S-NSSAI that one of its NF services supports, and the NF service of the profile it returns has the S-NSSAIs that the
 * query asked for and the service supports.
 *
 * TS 29.510 V19.8.0 clause 6.1.6.2.3: “When present, this IE shall represent the list of S-NSSAIs supported by the NF Service in all the PLMNs listed in the plmnList IE and all the SNPNs listed in the snpnList and it shall prevail over the list of S-NSSAIs supported by the NF instance.”
 * TS 29.510 V19.8.0 clause 6.1.6.2.3: “When present, this IE shall include the S-NSSAIs supported by the NF Service for each PLMN and it shall prevail over the list of S-NSSAIs supported per PLMN by the NF instance.”
 */
static void test_bcd1f5dbe768_the_snssais_of_an_nf_service_prevail_over_those_of_the_nf(void)
{
    ogs_sbi_discovery_option_t *option;
    char *text;

    /* a: the NF supports 1/000001, its service 2/000002; b: the service has the per PLMN list, over its sNssais */
    register_json('a', OpenAPI_nf_type_NEF, ",\"sNssais\":[{\"sst\":1,\"sd\":\"000001\"}],\"nfServices\":["
            SERVICE("s1", "nnef-eventexposure", ",\"sNssais\":[{\"sst\":2,\"sd\":\"000002\"},{\"sst\":5,\"sd\":\"000005\"}]") "]");
    register_json('b', OpenAPI_nf_type_NEF, ",\"plmnList\":[{\"mcc\":\"001\",\"mnc\":\"01\"}],\"nfServices\":["
            SERVICE("s1", "nnef-eventexposure", ",\"sNssais\":[{\"sst\":4,\"sd\":\"000004\"}],\"perPlmnSnssaiList\":"
                "[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"sNssaiList\":[{\"sst\":3,\"sd\":\"000003\"}]}]") "]");
    new_nf('e', OpenAPI_nf_type_NEF);

    option = option_with_snssai(2, 0x000002);
    CHECK_STR("ae", discover(OpenAPI_nf_type_NEF, option));
    /* the service of a that the answer has: the S-NSSAI that was asked for, not the 5/000005 that the service has too */
    text = members_in_answer('a', "nfServices");
    CHECK(text != NULL && strstr(text, "\"sd\":\"000002\"") != NULL && strstr(text, "\"sd\":\"000005\"") == NULL);
    if (text)
        cJSON_free(text);
    ogs_sbi_discovery_option_free(option);

    /* the S-NSSAI of the profile of a is not one that its service supports */
    option = option_with_snssai(1, 0x000001);
    CHECK_STR("e", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);

    option = option_with_snssai(3, 0x000003);
    CHECK_STR("be", discover(OpenAPI_nf_type_NEF, option));
    text = members_in_answer('b', "nfServices");
    CHECK(text != NULL && strstr(text, "\"perPlmnSnssaiList\"") != NULL);
    if (text)
        cJSON_free(text);
    ogs_sbi_discovery_option_free(option);

    /* the perPlmnSnssaiList overrides the sNssais of the service */
    option = option_with_snssai(4, 0x000004);
    CHECK_STR("e", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);

    ogs_sbi_nf_instance_remove_all();
}

/* one operation of a PATCH request: the value is the JSON text of the value, or NULL */
struct patch_op {
    OpenAPI_patch_operation_e op;
    const char *path;
    const char *value;
};

/* the If-Match of the PATCH that send_patch() sends (NULL for none) */
static const char *patch_if_match;

/* the NF instance sends a PATCH with the operations to the NRF; the result is the status of the answer */
static int send_patch(ogs_sbi_nf_instance_t *nf_instance, const struct patch_op *ops, int n)
{
    ogs_sbi_message_t message;
    OpenAPI_list_t *items = OpenAPI_list_create();
    OpenAPI_lnode_t *node;
    int i;

    for (i = 0; i < n; i++) {
        cJSON *value = ops[i].value ? cJSON_Parse(ops[i].value) : NULL;
        OpenAPI_any_type_t *any = value ? OpenAPI_any_type_create(value) : NULL;

        if (value)
            cJSON_Delete(value);
        OpenAPI_list_add(items, OpenAPI_patch_item_create(ops[i].op, ogs_strdup(ops[i].path), NULL, false, any));
    }
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_PATCH;
    message.PatchItemList = items;
    message.http.if_match = (char *)patch_if_match;
    forget_answer();
    (void)nrf_nnrf_handle_nf_update(nf_instance, (ogs_sbi_stream_t *)&message, &message);
    OpenAPI_list_for_each(items, node)
        OpenAPI_patch_item_free(node->data);
    OpenAPI_list_free(items);
    return answer_status;
}

/*
 * An NF that leaves the status UNDISCOVERABLE removes its shutdownTime, with a complete replacement (PUT) or with a partial update
 * (PATCH): the NRF applies add, replace and delete (remove) of /shutdownTime on the NF profile and of the shutdownTime of an NF service
 * (/nfServiceList/<id>/shutdownTime); the operations of one request are executed all or none, and an operation on an IE that does
 * not exist is a conflict (409). A PUT stores the profile it carries, so a shutdownTime that it does not carry is gone.
 *
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “the NF shall remove the shutdownTime IE if this IE had been registered in the NF profile when being in the "UNDISCOVERABLE" state, by using one of the methods specified in clause 5.2.2.3.1A and clause 5.2.2.3.1B.”
 * TS 29.510 V19.8.0 clause 6.1.6.2.3: “the NF shall remove the shutdownTime IE if this IE had been registered in the NF service profile when being in the "UNDISCOVERABLE" state, by using one of the methods specified in clause 5.2.2.3.1A and clause 5.2.2.3.1B.”
 * TS 29.510 V19.8.0 clause 5.2.2.3.1B: “This partial update shall be used to add/delete/replace individual parameters of the NF Instance, and also to add/delete/replace any of the services (and their parameters) offered by the NF Instance.”
 * TS 29.510 V19.8.0 clause 5.2.2.3.1B: “In order to leave the NF Profile in a consistent state, all the operations specified by the PATCH request body shall be executed atomically.”
 * TS 29.510 V19.8.0 clause 5.2.2.3.1B: “If no precondition was defined in the request and another confliction has been detected (e.g. to change value of a non-existing IE), the NRF shall return "409 Conflicting" status code with the ProblemDetails IE providing details of the error.”
 * TS 29.510 V19.8.0 clause 5.2.2.3.1A: “The content of the PUT request shall contain a representation of the NF Instance to be completely replaced in the NRF.”
 */
static void test_88abee9def38_an_nf_that_leaves_undiscoverable_removes_its_shutdown_time_with_a_put_or_a_patch(void)
{
    static const char *when = "\"2026-12-31T23:00:00.000000+01:00\"";
    static const char *later = "\"2027-01-31T23:00:00.000000+01:00\"";
    static const char *profile_text = ",\"shutdownTime\":\"2026-12-31T23:00:00.000000+01:00\",\"nfServices\":["
            SERVICE("s1", "nnef-eventexposure", ",\"shutdownTime\":\"2026-12-31T23:00:00.000000+01:00\"") "]";
    ogs_sbi_nf_instance_t *a;
    ogs_sbi_nf_service_t *service;
    OpenAPI_nf_profile_t *profile;
    struct patch_op ops[3];

    a = register_json('a', OpenAPI_nf_type_NEF, profile_text);
    ogs_sbi_nf_instance_set_status(a, OpenAPI_nf_status_UNDISCOVERABLE);
    service = ogs_sbi_nf_service_find_by_id(a, (char *)"s1");
    CHECK(service != NULL);
    CHECK_STR("2026-12-31T23:00:00.000000+01:00", a->shutdown_time);

    /* the NF becomes REGISTERED again and removes the shutdownTime of its profile, in one request */
    ops[0] = (struct patch_op){ OpenAPI_patch_operation_replace, "/nfStatus", "\"REGISTERED\"" };
    ops[1] = (struct patch_op){ OpenAPI_patch_operation__remove, "/shutdownTime", NULL };
    CHECK(send_patch(a, ops, 2) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(a->nf_status == OpenAPI_nf_status_REGISTERED);
    CHECK(a->shutdown_time == NULL);
    profile = ogs_nnrf_nfm_build_nf_profile(a, OpenAPI_service_name_NULL, NULL, false);
    CHECK(profile != NULL && profile->shutdown_time == NULL);
    if (profile)
        ogs_nnrf_nfm_free_nf_profile(profile);
    /* the shutdownTime of the NF service is its own */
    CHECK(service != NULL && service->shutdown_time != NULL);

    /* and the one of its NF service, named by the id of the service in the map of the NF services */
    ops[0] = (struct patch_op){ OpenAPI_patch_operation__remove, "/nfServiceList/s1/shutdownTime", NULL };
    CHECK(send_patch(a, ops, 1) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(service != NULL && service->shutdown_time == NULL);

    /* add sets a value that is not there, replace changes the one that is there */
    ops[0] = (struct patch_op){ OpenAPI_patch_operation_add, "/shutdownTime", when };
    ops[1] = (struct patch_op){ OpenAPI_patch_operation_add, "/nfServiceList/s1/shutdownTime", when };
    CHECK(send_patch(a, ops, 2) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK_STR("2026-12-31T23:00:00.000000+01:00", a->shutdown_time);
    CHECK_STR("2026-12-31T23:00:00.000000+01:00", service ? service->shutdown_time : NULL);
    ops[0] = (struct patch_op){ OpenAPI_patch_operation_replace, "/shutdownTime", later };
    ops[1] = (struct patch_op){ OpenAPI_patch_operation_replace, "/nfServiceList/s1/shutdownTime", later };
    CHECK(send_patch(a, ops, 2) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK_STR("2027-01-31T23:00:00.000000+01:00", a->shutdown_time);
    CHECK_STR("2027-01-31T23:00:00.000000+01:00", service ? service->shutdown_time : NULL);

    /* the operations are all or none: the second one fails (the value is gone after the first), so the first is not kept */
    ops[0] = (struct patch_op){ OpenAPI_patch_operation__remove, "/shutdownTime", NULL };
    ops[1] = (struct patch_op){ OpenAPI_patch_operation__remove, "/shutdownTime", NULL };
    CHECK(send_patch(a, ops, 2) == OGS_SBI_HTTP_STATUS_CONFLICT);
    CHECK_STR("2027-01-31T23:00:00.000000+01:00", a->shutdown_time);
    ops[0] = (struct patch_op){ OpenAPI_patch_operation_replace, "/nfStatus", "\"SUSPENDED\"" };
    ops[1] = (struct patch_op){ OpenAPI_patch_operation__remove, "/nfServiceList/not-there/shutdownTime", NULL };
    CHECK(send_patch(a, ops, 2) == OGS_SBI_HTTP_STATUS_CONFLICT);
    CHECK(a->nf_status == OpenAPI_nf_status_REGISTERED);

    /* a value of the wrong type is a bad request and changes nothing */
    ops[0] = (struct patch_op){ OpenAPI_patch_operation_replace, "/shutdownTime", "5" };
    CHECK(send_patch(a, ops, 1) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("2027-01-31T23:00:00.000000+01:00", a->shutdown_time);

    /* delete or replace of an IE that does not exist is a conflict */
    ops[0] = (struct patch_op){ OpenAPI_patch_operation__remove, "/shutdownTime", NULL };
    CHECK(send_patch(a, ops, 1) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(a->shutdown_time == NULL);
    CHECK(send_patch(a, ops, 1) == OGS_SBI_HTTP_STATUS_CONFLICT);
    ops[0] = (struct patch_op){ OpenAPI_patch_operation_replace, "/shutdownTime", when };
    CHECK(send_patch(a, ops, 1) == OGS_SBI_HTTP_STATUS_CONFLICT);
    CHECK(a->shutdown_time == NULL);

    /* a PUT stores the profile it carries: the NF that registers again without the shutdownTime has none */
    ogs_sbi_nf_instance_remove_all();
    a = register_json('a', OpenAPI_nf_type_NEF, profile_text);
    CHECK_STR("2026-12-31T23:00:00.000000+01:00", a->shutdown_time);
    {
        cJSON *json = cJSON_Parse("{\"nfInstanceId\":\"00000000-0000-4000-8000-00000000000a\",\"nfType\":\"NEF\",\"nfStatus\":\"REGISTERED\"}");
        OpenAPI_nf_profile_t *replacing = json ? OpenAPI_nf_profile_parseFromJSON(json) : NULL;

        CHECK(replacing != NULL);
        if (replacing) {
            CHECK(ogs_nnrf_nfm_handle_nf_profile(a, replacing) == true);
            OpenAPI_nf_profile_free(replacing);
        }
        if (json)
            cJSON_Delete(json);
    }
    CHECK(a->shutdown_time == NULL);

    ogs_sbi_nf_instance_remove_all();
}

/*
 * The test (a function that returns true when it passes) ends in a child process that has 20 seconds of CPU and 2 GB, and takes less than
 * 256 MB: a pattern of an NF that takes all the memory when it is compiled makes it end by the limits, and the test fails.
 */
static int base_failures;

static bool is_bounded(bool (*test)(void))
{
    static const struct rlimit memory = { 2UL << 30, 2UL << 30 }, cpu = { 20, 20 }, core = { 0, 0 };
    struct rusage usage;
    int status = 0;
    pid_t child;

    fflush(NULL);
    base_failures = failures;
    child = fork();
    if (!child) {
        long before;

        getrusage(RUSAGE_SELF, &usage);
        before = usage.ru_maxrss;
        setrlimit(RLIMIT_AS, &memory);
        setrlimit(RLIMIT_CPU, &cpu);
        setrlimit(RLIMIT_CORE, &core);
        test();
        getrusage(RUSAGE_SELF, &usage);
        _exit(failures == base_failures && usage.ru_maxrss - before < 256 * 1024 ? 0 : 1);
    }
    return child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status);
}

static bool large_patterns_match_nothing(void)
{
    static const char *const patterns[] = {
        "(((.{0,100}){100}){100}){100}", "((((((((((((((((((((((((.+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+",
        "(.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?){4000}", ".{0,900}(.{0,900}(.{0,900}))", "(.)\\1?"
    };
    int i;

    for (i = 0; i < (int)OGS_ARRAY_SIZE(patterns); i++)
        CHECK(!ogs_sbi_pattern_matches(patterns[i], "amf1.example.net", false));
    return failures == base_failures;
}

/* a pattern of the allowedNfDomains of a profile that takes all the memory is not compiled, in the discovery */
static bool discovery_with_a_large_pattern(void)
{
    ogs_sbi_discovery_option_t *option = ogs_sbi_discovery_option_new();

    CHECK_STR("e", discover_with(OpenAPI_nf_type_NEF, option, "requester-nf-instance-fqdn", "amf1.example.net"));
    ogs_sbi_discovery_option_free(option);
    return failures == base_failures;
}

/*
 * The patterns of an NF (the regular expressions of allowedNfDomains) are of another NF: the NRF does not compile one that takes all
 * its memory, and the NF that has it is not returned to the requester that its other patterns do not allow either.
 *
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “Pattern (regular expression according to the ECMA-262 dialect [8]) representing the NF domain names within the PLMN of the NRF allowed to access the NF instance.”
 */
static void test_a3c01de5eb_the_nrf_does_not_compile_a_large_pattern_of_an_nf(void)
{
    ogs_sbi_discovery_option_t *option;

    CHECK(ogs_sbi_pattern_matches("54E[0-9]", "54E0", true) && ogs_sbi_pattern_matches("54E[0-9]", "54E0FF", false));
    CHECK(!ogs_sbi_pattern_matches("54E[0-9]", "54E0FF", true) && !ogs_sbi_pattern_matches("E0FF", "54E0FF", true));
    CHECK(ogs_sbi_pattern_matches("^([0-9]{2}){1,2}([[:alpha:]]|[]({]){2,}$", "5400FF", true));
    CHECK(ogs_sbi_pattern_matches("^[a-z0-9]([a-z0-9-]{0,61}[a-z0-9])?(\\.[a-z0-9]([a-z0-9-]{0,61}[a-z0-9])?)+$",
                "smf.5gc.mnc070.mcc999.3gppnetwork.org", true));
    CHECK(!ogs_sbi_pattern_matches("(", "(", false) && !ogs_sbi_pattern_matches(")", ")", false) && !ogs_sbi_pattern_matches("[", "[", false));
    CHECK(!ogs_sbi_pattern_matches("a{", "a{", false) && !ogs_sbi_pattern_matches("a{x}", "a{x}", false));
    CHECK(is_bounded(large_patterns_match_nothing));

    register_json('a', OpenAPI_nf_type_NEF, ",\"allowedNfDomains\":[\"((((((((((((((((((((((((.+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+\"]");
    new_nf('e', OpenAPI_nf_type_NEF);
    CHECK(is_bounded(discovery_with_a_large_pattern));
    ogs_sbi_nf_instance_remove_all();

    /* the patterns that are small are still compiled, and the case of the domain name does not matter */
    register_json('a', OpenAPI_nf_type_NEF, ",\"allowedNfDomains\":[\"^AMF1\\\\.example\\\\.net$\"]");
    new_nf('e', OpenAPI_nf_type_NEF);
    option = ogs_sbi_discovery_option_new();
    CHECK_STR("ae", discover_with(OpenAPI_nf_type_NEF, option, "requester-nf-instance-fqdn", "amf1.example.net"));
    ogs_sbi_discovery_option_free(option);
    ogs_sbi_nf_instance_remove_all();
}

/*
 * The notification of a registration or of a change of the profile does not carry the authorization attributes (the allowedXXX attributes
 * of the NF profile and of its NF services) of the profile it monitors; the NRF has them, and the profile that it returns to a discovery
 * has none either.
 *
 * TS 29.510 V19.8.0 table 6.2.6.2.2-1: “NF instance profiles included in this IE shall not contain authorization attributes (such as the "allowedXXX" attributes of the NFProfile or NFService data types).”
 * TS 29.510 V19.8.0 clause 6.1.6.2.17: “This IE, if present, shall not contain authorization attributes (such as the "allowedXXX" attributes of the NFProfile or NFService data types).”
 * TS 29.510 V19.8.0 clause 5.2.2.6.2: “The notifications of new registrations, or updates of existing registrations, shall not include the content (or the changes) of the authorization attributes ("allowedXXX" atributes) of the target NF profile being monitored, unless the subscribing entity explicitly requested so, in the "completeProfileSubscription" attribute in the subscription request message, and the NRF authorized such a request.”
 */
static void test_88abee9def38_the_profile_of_a_notification_has_no_authorization_attributes(void)
{
    static const char *allowed = ",\"allowedNfTypes\":[\"AMF\"],\"allowedPlmns\":[{\"mcc\":\"001\",\"mnc\":\"01\"}],"
            "\"allowedNfDomains\":[\"^a\\\\.example\\\\.net$\"],\"allowedNssais\":[{\"sst\":1}]";
    ogs_sbi_nf_instance_t *a;
    ogs_sbi_subscription_data_t *subscription_data;
    ogs_sbi_discovery_option_t *option;
    ogs_sbi_request_t *request;
    OpenAPI_notification_event_type_e events[] = {
        OpenAPI_notification_event_type_NF_REGISTERED, OpenAPI_notification_event_type_NF_PROFILE_CHANGED };
    char *text, profile_text[1024];
    int i;

    snprintf(profile_text, sizeof(profile_text), "%s,\"nfServices\":[%s]", allowed,
            SERVICE("s1", "nnef-eventexposure", ",\"allowedNfTypes\":[\"AMF\",\"SMF\"],\"allowedPlmns\":[{\"mcc\":\"001\",\"mnc\":\"01\"}],"
                    "\"allowedNfDomains\":[\"^b\\\\.example\\\\.net$\"],\"allowedNssais\":[{\"sst\":2}]"));
    a = register_json('a', OpenAPI_nf_type_NEF, profile_text);

    /* the NRF has them (it selects with them), the answer to the discovery does not carry them */
    CHECK(a != NULL && a->num_of_allowed_nf_type == 1 && a->num_of_allowed_plmn == 1 &&
            a->num_of_allowed_nf_domain == 1 && a->num_of_allowed_nssai == 1);
    option = ogs_sbi_discovery_option_new();
    CHECK_STR("a", discover_with(OpenAPI_nf_type_NEF, option, "requester-nf-instance-fqdn", "b.example.net"));
    ogs_sbi_discovery_option_free(option);
    text = members_in_answer('a', "nfServices");
    CHECK(text != NULL && strstr(text, "\"nnef-eventexposure\"") != NULL);
    if (text)
        cJSON_free(text);
    CHECK(answer_body != NULL && strstr(answer_body, "\"allowed") == NULL);

    /* the notification does not carry them: the profile of the notification has the NF service, without them */
    subscription_data = ogs_sbi_subscription_data_add();
    subscription_data->notification_uri = ogs_strdup("http://127.0.0.20:7777/nnrf-nfm/v1/nf-status-notify");
    for (i = 0; i < 4; i++) {
        /* the NF services are an array, or a map when the subscriber supports the Service-Map feature */
        subscription_data->requester_features = i / 2 ? 1 : 0;
        request = nrf_nnrf_nfm_build_nf_status_notify(subscription_data, events[i % 2], a);
        CHECK(request != NULL && request->http.content != NULL);
        if (request && request->http.content) {
            CHECK(strstr(request->http.content, "\"nfProfile\"") != NULL);
            CHECK(strstr(request->http.content, "\"nnef-eventexposure\"") != NULL);
            CHECK((strstr(request->http.content, "\"nfServiceList\"") != NULL) == (i / 2 != 0));
            CHECK(strstr(request->http.content, "\"allowed") == NULL);
        }
        if (request)
            ogs_sbi_request_free(request);
    }
    ogs_sbi_subscription_data_remove(subscription_data);

    ogs_sbi_nf_instance_remove_all();
}

/* a subscriber subscribes to the NF instances of a type (or to one NF instance) with what the JSON text says; the NRF takes the request as it does */
static void subscribe_json(const char *text)
{
    ogs_sbi_message_t message;
    cJSON *json = cJSON_Parse(text);

    CHECK(json != NULL);
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.SubscriptionData = json ? OpenAPI_subscription_data_parseFromJSON(json) : NULL;
    CHECK(message.SubscriptionData != NULL);
    if (message.SubscriptionData) {
        forget_answer();
        CHECK(nrf_nnrf_handle_nf_status_subscribe((ogs_sbi_stream_t *)&message, &message) == true);
        CHECK(answer_status == OGS_SBI_HTTP_STATUS_CREATED);
        OpenAPI_subscription_data_free(message.SubscriptionData);
    }
    if (json)
        cJSON_Delete(json);
}

/* the notifications sent so far: the number of those to the callback URI, and the body of the last of them */
static int sent_to(const char *uri, const char **body)
{
    int i, n = 0;

    for (i = 0; i < num_sent; i++) {
        if (strcmp(sent_uri[i], uri) == 0) {
            n++;
            if (body)
                *body = sent_body[i];
        }
    }
    return n;
}

/*
 * A subscriber says who it is when it subscribes (reqNfType, reqNfFqdn, reqSnssais, reqPlmnList) and the NRF takes the same authorization
 * parameters of the NF profile and of its NF services as for a discovery. A change of the NF profile that makes the NF instance start (or
 * stop) being authorized to be accessed by the subscriber is notified to it as NF_PROFILE_CHANGED with the conditionEvent NF_ADDED (NF_REMOVED);
 * the profile of the notification has no authorization attributes.
 *
 * TS 29.510 V19.8.0 clause 5.2.2.6.2: “Change of authorization attributes (allowedNfTypes, allowedNfDomains, allowedNssais, allowedPlmns etc) shall trigger a "NF_PROFILE_CHANGED" notification from NRF, if the change of the NF Profile results in that the NF Instance starts or stops being authorized to be accessed by an NF having subscribed to be notified about NF profile changes.”
 * TS 29.510 V19.8.0 clause 5.2.2.6.2: “Otherwise change of authorization attributes shall not trigger notification.”
 * TS 29.510 V19.8.0 clause 6.1.6.2.16: “When the subscription is for a set of NF Instances, the subscription may be accepted by NRF, but it shall only generate notifications from NF Instances whose authorization parameters allow the NF Service Consumer to access their services (NOTE 2).”
 * TS 29.510 V19.8.0 clause 6.1.6.2.17: “When a change in an NF Profile results in an NF to start being part of a given set or an NF Instance starts being authorized to be accessed by the NF consumer, the NRF shall indicate such condition by including the "conditionEvent" attribute with value "NF_ADDED", and it shall include in the notification the "nfProfile" attribute with the full NF Profile of the NF Instance; the "profileChanges" attribute shall not be included.”
 * TS 29.510 V19.8.0 clause 6.1.6.2.17: “When a change in an NFProfile results in an NF to stop being part of a given set or an NF Instance stops being authorized to be accessed by the NF consumer, the NRF shall indicate such condition by including the "conditionEvent" attribute with value "NF_REMOVED", and it shall include in the notification either the "nfProfile" or the "profileChanges" attribute.”
 */
static void test_88abee9def38_a_change_that_makes_an_nf_start_or_stop_being_authorized_for_a_subscriber_is_notified(void)
{
    static const char *uri_amf = "http://127.0.0.21:7777/amf";
    static const char *uri_smf = "http://127.0.0.22:7777/smf";
    static const char *uri_other = "http://127.0.0.23:7777/other";
    ogs_sbi_nf_instance_t *b;
    struct patch_op ops[2];
    const char *body = NULL;
    char text[512];

    ogs_local_conf()->time.subscription.validity_duration = 0;
    forget_sent();

    /* the NF has the PLMN 001/01, and a service that only the PLMN 003/03 is allowed to access (the PLMN of the NF is allowed too) */
    b = register_json('b', OpenAPI_nf_type_NEF, ",\"plmnList\":[{\"mcc\":\"001\",\"mnc\":\"01\"}],\"nfServices\":["
            SERVICE("s1", "nnef-eventexposure", ",\"allowedPlmns\":[{\"mcc\":\"003\",\"mnc\":\"03\"}]") "]");

    /* a subscriber in the PLMN 002/02 (not allowed), one in the PLMN 003/03 (allowed), one that does not say its PLMN (the PLMN of the NRF, which is a PLMN of the NF) */
    snprintf(text, sizeof(text), "{\"nfStatusNotificationUri\":\"%s\",\"reqNfType\":\"AMF\",\"reqPlmnList\":[{\"mcc\":\"002\",\"mnc\":\"02\"}],"
            "\"subscrCond\":{\"nfInstanceId\":\"%s\"}}", uri_amf, id_of('b'));
    subscribe_json(text);
    snprintf(text, sizeof(text), "{\"nfStatusNotificationUri\":\"%s\",\"reqNfType\":\"SMF\",\"reqPlmnList\":[{\"mcc\":\"003\",\"mnc\":\"03\"}],"
            "\"subscrCond\":{\"nfInstanceId\":\"%s\"}}", uri_smf, id_of('b'));
    subscribe_json(text);
    snprintf(text, sizeof(text), "{\"nfStatusNotificationUri\":\"%s\",\"reqNfType\":\"UPF\","
            "\"subscrCond\":{\"nfInstanceId\":\"%s\"}}", uri_other, id_of('b'));
    subscribe_json(text);

    /* the NF adds the PLMN 002/02 of the subscriber: the PLMNs of the profile are allowed to its service, so the AMF starts being authorized */
    ops[0] = (struct patch_op){ OpenAPI_patch_operation_replace, "/plmnList",
            "[{\"mcc\":\"002\",\"mnc\":\"02\"},{\"mcc\":\"001\",\"mnc\":\"01\"}]" };
    CHECK(send_patch(b, ops, 1) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(sent_to(uri_amf, &body) == 1);
    CHECK(body != NULL && strstr(body, "\"event\":\"NF_PROFILE_CHANGED\"") != NULL && strstr(body, "\"conditionEvent\":\"NF_ADDED\"") != NULL);
    CHECK(body != NULL && strstr(body, "\"nfProfile\"") != NULL && strstr(body, "\"profileChanges\"") == NULL && strstr(body, "\"allowed") == NULL);
    /* the others were authorized (or not) before and are after: nothing for them */
    CHECK(sent_to(uri_smf, NULL) == 0);
    CHECK(sent_to(uri_other, NULL) == 0);

    /* the PLMN of the subscriber is no longer one of the NF: the AMF stops being authorized */
    forget_sent();
    ops[0] = (struct patch_op){ OpenAPI_patch_operation_replace, "/plmnList", "[{\"mcc\":\"001\",\"mnc\":\"01\"}]" };
    CHECK(send_patch(b, ops, 1) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(sent_to(uri_amf, &body) == 1);
    CHECK(body != NULL && strstr(body, "\"event\":\"NF_PROFILE_CHANGED\"") != NULL && strstr(body, "\"conditionEvent\":\"NF_REMOVED\"") != NULL);
    CHECK(body != NULL && (strstr(body, "\"nfProfile\"") != NULL) != (strstr(body, "\"profileChanges\"") != NULL));
    CHECK(sent_to(uri_smf, NULL) == 0);
    CHECK(sent_to(uri_other, NULL) == 0);

    /* a change of the status is told to the subscribers that are authorized, without the conditionEvent */
    forget_sent();
    ops[0] = (struct patch_op){ OpenAPI_patch_operation_replace, "/nfStatus", "\"SUSPENDED\"" };
    CHECK(send_patch(b, ops, 1) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(sent_to(uri_amf, NULL) == 0);
    CHECK(sent_to(uri_smf, &body) == 1);
    CHECK(body != NULL && strstr(body, "\"event\":\"NF_PROFILE_CHANGED\"") != NULL && strstr(body, "\"conditionEvent\"") == NULL);
    CHECK(sent_to(uri_other, &body) == 1);
    CHECK(body != NULL && strstr(body, "\"event\":\"NF_PROFILE_CHANGED\"") != NULL && strstr(body, "\"conditionEvent\"") == NULL);

    forget_sent();
    ogs_sbi_subscription_data_remove_all();
    ogs_sbi_nf_instance_remove_all();
}

/*
 * The NF "a" sends the NRF a complete replacement of its profile (PUT): the NF type NEF, the status and the members after the status
 * (a comma first, or empty). The NRF takes it as it does when the NF is registered.
 */
static int send_put(ogs_sbi_nf_instance_t *nf_instance, const char *status, const char *extra)
{
    ogs_sbi_message_t message;
    char text[2048];
    cJSON *json;

    snprintf(text, sizeof(text), "{\"nfInstanceId\":\"%s\",\"nfType\":\"NEF\",\"nfStatus\":\"%s\",\"ipv4Addresses\":[\"127.0.0.5\"]%s}",
            nf_instance->id, status, extra);
    json = cJSON_Parse(text);
    CHECK(json != NULL);
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_PUT;
    message.NFProfile = json ? OpenAPI_nf_profile_parseFromJSON(json) : NULL;
    CHECK(message.NFProfile != NULL);
    forget_answer();
    if (message.NFProfile) {
        nf_instance->sm.state = (ogs_fsm_handler_t)nrf_nf_state_registered;
        CHECK(nrf_nnrf_handle_nf_update(nf_instance, (ogs_sbi_stream_t *)&message, &message) == true);
        OpenAPI_nf_profile_free(message.NFProfile);
    }
    if (json)
        cJSON_Delete(json);
    return answer_status;
}

/*
 * The NRF authorizes a subscription with the NF type, the FQDN, the S-NSSAIs and the PLMNs that the subscriber gave, as for a discovery. A
 * complete replacement of the profile (PUT) that changes the authorization attributes (allowedNfTypes, allowedNfDomains, allowedNssais)
 * notifies, with the conditionEvent, the subscribers that start or stop being authorized, once, and no one else; one that changes the
 * status too notifies those that were and are authorized, once.
 *
 * TS 29.510 V19.8.0 clause 5.2.2.6.2: “Change of authorization attributes (allowedNfTypes, allowedNfDomains, allowedNssais, allowedPlmns etc) shall trigger a "NF_PROFILE_CHANGED" notification from NRF, if the change of the NF Profile results in that the NF Instance starts or stops being authorized to be accessed by an NF having subscribed to be notified about NF profile changes.”
 * TS 29.510 V19.8.0 clause 5.2.2.6.2: “In this case, the NRF indicates in the notification data whether the notification is due to the NF Instance to newly start or stop matching the subscription condition (i.e. based on the presence of the "conditionEvent" attribute of the NotificationData).”
 * TS 29.510 V19.8.0 clause 5.2.2.6.2: “Otherwise change of authorization attributes shall not trigger notification.”
 * TS 29.510 V19.8.0 clause 6.1.6.2.16: “The NRF shall use it for authorizing the request, in the same way as the "requester-nf-instance-fqdn" is used in the NF Discovery service (see Table 6.2.3.2.3.1-1).”
 * TS 29.510 V19.8.0 clause 6.1.6.2.16: “The NRF shall use it for authorizing the request, in the same way as the "requester-snssais" is used in the NF Discovery service (see Table 6.2.3.2.3.1-1).”
 */
static void test_88abee9def38_a_replacement_of_the_profile_notifies_the_subscribers_that_start_or_stop_being_authorized(void)
{
    static const char *uri_a = "http://127.0.0.31:7777/a";
    static const char *uri_b = "http://127.0.0.32:7777/b";
    static const char *uri_c = "http://127.0.0.33:7777/c";
    static const char *uri_d = "http://127.0.0.34:7777/d";
    ogs_sbi_nf_instance_t *a;
    const char *body = NULL;
    char text[512];

    ogs_local_conf()->time.subscription.validity_duration = 0;
    forget_sent();

    /* only an SMF of the domain smf1 may access the NF */
    a = register_json('a', OpenAPI_nf_type_NEF, ",\"ipv4Addresses\":[\"127.0.0.5\"],\"allowedNfTypes\":[\"SMF\"],"
            "\"allowedNfDomains\":[\"^smf1\\\\.example\\\\.net$\"]");

    /* an SMF of that domain, an AMF of another one, an SMF that gives its slice and no FQDN */
    snprintf(text, sizeof(text), "{\"nfStatusNotificationUri\":\"%s\",\"reqNfType\":\"SMF\",\"reqNfFqdn\":\"smf1.example.net\","
            "\"subscrCond\":{\"nfType\":\"NEF\"}}", uri_a);
    subscribe_json(text);
    snprintf(text, sizeof(text), "{\"nfStatusNotificationUri\":\"%s\",\"reqNfType\":\"AMF\",\"reqNfFqdn\":\"amf1.example.net\","
            "\"subscrCond\":{\"nfType\":\"NEF\"}}", uri_b);
    subscribe_json(text);
    snprintf(text, sizeof(text), "{\"nfStatusNotificationUri\":\"%s\",\"reqNfType\":\"SMF\",\"reqSnssais\":[{\"sst\":1,\"sd\":\"000050\"}],"
            "\"subscrCond\":{\"nfType\":\"NEF\"}}", uri_c);
    subscribe_json(text);

    /* an SMF whose slice is not one that the NF allows */
    snprintf(text, sizeof(text), "{\"nfStatusNotificationUri\":\"%s\",\"reqNfType\":\"SMF\",\"reqSnssais\":[{\"sst\":1,\"sd\":\"000999\"}],"
            "\"subscrCond\":{\"nfType\":\"NEF\"}}", uri_d);
    subscribe_json(text);

    /* the AMF and its domain are allowed: the AMF starts being authorized */
    CHECK(send_put(a, "REGISTERED", ",\"allowedNfTypes\":[\"SMF\",\"AMF\"],"
            "\"allowedNfDomains\":[\"^smf1\\\\.example\\\\.net$\",\"^amf1\\\\.example\\\\.net$\"]") == OGS_SBI_HTTP_STATUS_OK);
    CHECK(sent_to(uri_b, &body) == 1);
    CHECK(body != NULL && strstr(body, "\"event\":\"NF_PROFILE_CHANGED\"") != NULL && strstr(body, "\"conditionEvent\":\"NF_ADDED\"") != NULL);
    CHECK(body != NULL && strstr(body, "\"nfProfile\"") != NULL && strstr(body, "\"profileChanges\"") == NULL && strstr(body, "\"allowed") == NULL);
    CHECK(sent_to(uri_a, NULL) == 0);
    CHECK(sent_to(uri_c, NULL) == 0);

    /* no domain is required and the slices 1/000040-000060 are allowed: the SMF that gave its slice starts being authorized; the others stay */
    forget_sent();
    CHECK(send_put(a, "REGISTERED", ",\"allowedNfTypes\":[\"SMF\",\"AMF\"],"
            "\"allowedNssais\":[{\"sst\":1,\"sd\":\"000040\",\"sdRanges\":[{\"start\":\"000040\",\"end\":\"000060\"}]}]") ==
            OGS_SBI_HTTP_STATUS_OK);
    CHECK(sent_to(uri_c, &body) == 1);
    CHECK(body != NULL && strstr(body, "\"conditionEvent\":\"NF_ADDED\"") != NULL);
    CHECK(sent_to(uri_a, NULL) == 0);
    CHECK(sent_to(uri_b, NULL) == 0);
    CHECK(sent_to(uri_d, NULL) == 0);

    /* the AMF is no longer allowed: it stops being authorized; the SMFs stay */
    forget_sent();
    CHECK(send_put(a, "REGISTERED", ",\"allowedNfTypes\":[\"SMF\"],"
            "\"allowedNssais\":[{\"sst\":1,\"sd\":\"000040\",\"sdRanges\":[{\"start\":\"000040\",\"end\":\"000060\"}]}]") ==
            OGS_SBI_HTTP_STATUS_OK);
    CHECK(sent_to(uri_b, &body) == 1);
    CHECK(body != NULL && strstr(body, "\"event\":\"NF_PROFILE_CHANGED\"") != NULL && strstr(body, "\"conditionEvent\":\"NF_REMOVED\"") != NULL);
    CHECK(sent_to(uri_a, NULL) == 0);
    CHECK(sent_to(uri_c, NULL) == 0);

    /* the same profile again: nothing changed, nothing is notified */
    forget_sent();
    CHECK(send_put(a, "REGISTERED", ",\"allowedNfTypes\":[\"SMF\"],"
            "\"allowedNssais\":[{\"sst\":1,\"sd\":\"000040\",\"sdRanges\":[{\"start\":\"000040\",\"end\":\"000060\"}]}]") ==
            OGS_SBI_HTTP_STATUS_OK);
    CHECK(num_sent == 0);

    /* a change of the status that comes with the AMF being allowed again: once to each, with the conditionEvent for the AMF only */
    forget_sent();
    CHECK(send_put(a, "SUSPENDED", ",\"allowedNfTypes\":[\"SMF\",\"AMF\"],"
            "\"allowedNssais\":[{\"sst\":1,\"sd\":\"000040\",\"sdRanges\":[{\"start\":\"000040\",\"end\":\"000060\"}]}]") ==
            OGS_SBI_HTTP_STATUS_OK);
    CHECK(num_sent == 3);
    CHECK(sent_to(uri_b, &body) == 1);
    CHECK(body != NULL && strstr(body, "\"conditionEvent\":\"NF_ADDED\"") != NULL);
    CHECK(sent_to(uri_a, &body) == 1);
    CHECK(body != NULL && strstr(body, "\"conditionEvent\"") == NULL && strstr(body, "\"nfStatus\":\"SUSPENDED\"") != NULL);
    CHECK(sent_to(uri_c, &body) == 1);
    CHECK(body != NULL && strstr(body, "\"conditionEvent\"") == NULL);

    forget_sent();
    ogs_sbi_subscription_data_remove_all();
    ogs_sbi_nf_instance_remove_all();
}

/*
 * An NEF that supports the NIDD service registers its NEF ID in its NefInfo, and a requester that looks for the NEF with a NEF ID (nef-id)
 * is given the NEFs with that NEF ID: the SMF discovers the anchor NEF for NIDD with the SCEF ID that it received from EPS.
 *
 * TS 29.510 V19.8.0 clause 6.1.6.2.48: “This IE shall be present and contain the NEF ID of the NEF if NIDD service is supported.”
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “When present, this IE shall contain the NEF ID of the NEF to be discovered.”
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “During EPS to 5GS idle mobility procedure, the Requester NF (i.e. SMF) discovers the anchor NEF for NIDD using the SCEF ID received from EPS as the value of the NEF ID, as specified in clause 4.11.1.3.3 of TS 23.502 [3].”
 */
static void test_bcd1f5dbe768_the_nrf_returns_the_nef_with_the_nef_id_of_the_query(void)
{
    ogs_sbi_discovery_option_t *option;

    register_json('a', OpenAPI_nf_type_NEF, ",\"nefInfo\":{\"nefId\":\"scef-1.example.net\"}");
    register_json('b', OpenAPI_nf_type_NEF, ",\"nefInfo\":{\"nefId\":\"scef-2.example.net\",\"taiList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"000001\"}]}");
    register_json('c', OpenAPI_nf_type_NEF, "");
    register_json('d', OpenAPI_nf_type_NEF, ",\"nefInfo\":{\"taiList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"000001\"}]}");

    /* no nef-id: every NEF */
    option = ogs_sbi_discovery_option_new();
    CHECK_STR("abcd", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);

    /* the consumer sets it, builds the query, the NRF parses the query: the NEF with that NEF ID, and no other */
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_set_nef_id(option, "scef-1.example.net");
    CHECK_STR("a", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_set_nef_id(option, "scef-2.example.net");
    CHECK_STR("b", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_set_nef_id(option, "scef-3.example.net");
    CHECK_STR("", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);

    /* the NEF ID is held together with the other parameters of the query */
    {
        ogs_5gs_tai_t served, not_served;

        memset(&served, 0, sizeof(served));
        memset(&not_served, 0, sizeof(not_served));
        served.plmn_id = plmn(1, 1);
        served.tac.v = 1;
        not_served.plmn_id = plmn(1, 1);
        not_served.tac.v = 2;

        option = ogs_sbi_discovery_option_new();
        ogs_sbi_discovery_option_set_nef_id(option, "scef-2.example.net");
        ogs_sbi_discovery_option_add_tai_list(option, &served);
        CHECK_STR("b", discover(OpenAPI_nf_type_NEF, option));
        ogs_sbi_discovery_option_free(option);
        option = ogs_sbi_discovery_option_new();
        ogs_sbi_discovery_option_set_nef_id(option, "scef-2.example.net");
        ogs_sbi_discovery_option_add_tai_list(option, &not_served);
        CHECK_STR("", discover(OpenAPI_nf_type_NEF, option));
        ogs_sbi_discovery_option_free(option);
    }

    ogs_sbi_nf_instance_remove_all();
}

/*
 * The NF profile that the NRF returns to a retrieval has the NF services as a map (nfServiceList) when the consumer says that it
 * supports the Service-Map feature of Nnrf_NFManagement in requester-features, and as an array (nfServices) otherwise, as a consumer
 * that does not support the feature cannot read the map. The consumer of the library says that it supports the feature.
 *
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “If the NF Service Consumer that issues an NF profile retrieval request indicates support for the "Service-Map" feature, the NRF shall return in the NF profile retrieval response the list of NF Service Instances in the "nfServiceList" map attribute.”
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “Otherwise, the NRF shall return the list of NF Service Instances in the "nfServices" array attribute.”
 * TS 29.510 V19.8.0 clause 6.1.3.3.3.1: “Nnrf_NFManagement features supported by the NF Service Consumer that is invoking the Nnrf_NFManagement service.”
 */
static const char *retrieve_services(char x, const char *requester_features, bool consumer_builds_it)
{
    static char kind[64];
    ogs_sbi_request_t *request = ogs_nnrf_nfm_build_profile_retrieve(id_of(x));
    ogs_sbi_message_t parsed;
    cJSON *json;

    kind[0] = '\0';
    forget_answer();
    CHECK(request != NULL);
    if (!request)
        return kind;
    if (!consumer_builds_it) {
        /* a consumer of another make: with the feature value it says, or without a requester-features */
        if (requester_features)
            ogs_sbi_header_set(request->http.params, "requester-features", requester_features);
        else
            ogs_hash_set(request->http.params, "requester-features", OGS_HASH_KEY_STRING, NULL);
    }
    request->h.uri = ogs_msprintf("/nnrf-nfm/v1/nf-instances/%s", id_of(x));
    CHECK(ogs_sbi_parse_request(&parsed, request) == OGS_OK);
    CHECK(nrf_nnrf_handle_nf_profile_retrieval((ogs_sbi_stream_t *)request, &parsed) == true);
    ogs_sbi_message_free(&parsed);
    ogs_sbi_request_free(request);

    CHECK(answer_status == OGS_SBI_HTTP_STATUS_OK);
    json = answer_body ? cJSON_Parse(answer_body) : NULL;
    if (json) {
        if (cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(json, "nfServiceList")))
            snprintf(kind, sizeof(kind), "map");
        else if (cJSON_IsArray(cJSON_GetObjectItemCaseSensitive(json, "nfServices")))
            snprintf(kind, sizeof(kind), "array");
        cJSON_Delete(json);
    }
    return kind;
}

static void test_88abee9def38_the_nrf_returns_the_nf_services_as_a_map_to_a_consumer_that_supports_the_service_map(void)
{
    ogs_sbi_request_t *request;
    const char *value;

    register_json('a', OpenAPI_nf_type_NEF, ",\"nfServices\":[" SERVICE("s1", "nnef-eventexposure", "") "]");

    /* what the consumer of the library sends: it supports the Service-Map feature (feature 1), so it gets the map */
    request = ogs_nnrf_nfm_build_profile_retrieve(id_of('a'));
    CHECK(request != NULL);
    value = request ? ogs_sbi_header_get(request->http.params, "requester-features") : NULL;
    CHECK_STR("1", value);
    if (request)
        ogs_sbi_request_free(request);
    CHECK_STR("map", retrieve_services('a', NULL, true));

    /* a consumer that says it supports the feature, one that does not say anything, and one that supports other features only */
    CHECK_STR("map", retrieve_services('a', "1", false));
    CHECK_STR("map", retrieve_services('a', "3", false));
    CHECK_STR("array", retrieve_services('a', NULL, false));
    CHECK_STR("array", retrieve_services('a', "0", false));
    CHECK_STR("array", retrieve_services('a', "2", false));

    /* the notification of a subscriber has the same rule: only the feature 1 of the subscriber makes the map (feature 2 is another one) */
    {
        ogs_sbi_nf_instance_t *a = ogs_sbi_nf_instance_find(id_of('a'));
        ogs_sbi_subscription_data_t *subscription_data = ogs_sbi_subscription_data_add();
        static const uint64_t features[] = { 0, 1, 2, 3 };
        int i;

        subscription_data->notification_uri = ogs_strdup("http://127.0.0.20:7777/nnrf-nfm/v1/nf-status-notify");
        for (i = 0; i < 4; i++) {
            subscription_data->requester_features = features[i];
            request = nrf_nnrf_nfm_build_nf_status_notify(subscription_data, OpenAPI_notification_event_type_NF_PROFILE_CHANGED, a);
            CHECK(request != NULL && request->http.content != NULL);
            if (request && request->http.content) {
                CHECK((strstr(request->http.content, "\"nfServiceList\"") != NULL) == ((features[i] & 1) != 0));
                CHECK((strstr(request->http.content, "\"nfServices\"") != NULL) == ((features[i] & 1) == 0));
            }
            if (request)
                ogs_sbi_request_free(request);
        }
        ogs_sbi_subscription_data_remove(subscription_data);
    }

    ogs_sbi_nf_instance_remove_all();
}

/*
 * The NRF keeps every default notification subscription that an NF registers, those of the profile and those of its NF services, and
 * returns them as they were registered: several subscriptions of one notification type stay (they are alternative endpoints), and
 * the other attributes of a subscription (here the N2 information class) are not lost. An NF that sends a notification to the NF takes
 * the endpoints of the NF services when the NF service has some for the notification type, those of the profile otherwise, and one
 * of the alternatives.
 *
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “For notification types that may be associated with a specifc service of the NF Instance receiving the notification (see clause 6.1.6.3.4), if notification endpoints are present both in the profile of the NF instance (NFProfile) and in some of its NF Services (NFService) for a same notification type, the notification endpoint(s) of the NF Services shall be used for this notification type.”
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “The defaultNotificationSubscriptions attribute may contain multiple default subscriptions for a same notification type; in that case, those default subscriptions are used as alternative notification endpoints so, for each notification event that needs to be sent, the NF Service Consumer shall select one of such subscriptions and use it to send the notification.”
 */
static void test_88abee9def38_the_nrf_keeps_the_default_notification_subscriptions_and_a_consumer_takes_one_of_the_endpoints(void)
{
    static const char *profile_subscriptions =
            ",\"defaultNotificationSubscriptions\":["
            "{\"notificationType\":\"N1_MESSAGES\",\"callbackUri\":\"http://127.0.0.31:7777/p1\",\"n1MessageClass\":\"5GMM\"},"
            "{\"notificationType\":\"N1_MESSAGES\",\"callbackUri\":\"http://127.0.0.32:7777/p2\",\"n1MessageClass\":\"5GMM\"},"
            "{\"notificationType\":\"N2_INFORMATION\",\"callbackUri\":\"http://127.0.0.33:7777/n2a\",\"n2InformationClass\":\"PWS\"},"
            "{\"notificationType\":\"N2_INFORMATION\",\"callbackUri\":\"http://127.0.0.34:7777/n2b\",\"n2InformationClass\":\"RAN\"}]";
    ogs_sbi_nf_instance_t *a, *b;
    OpenAPI_nf_profile_t *profile;
    cJSON *json, *list, *item;
    char *text, extra[2048];
    const char *uri;
    int i, p1 = 0, p2 = 0, other = 0, count = 0;

    /* a: the profile has two subscriptions of N1_MESSAGES (alternatives) and two of N2_INFORMATION; its NF service has one of N1_MESSAGES */
    snprintf(extra, sizeof(extra), "%s,\"nfServices\":[%s]", profile_subscriptions,
            SERVICE("s1", "namf-comm", ",\"defaultNotificationSubscriptions\":[{\"notificationType\":\"N1_MESSAGES\","
                    "\"callbackUri\":\"http://127.0.0.35:7777/s1\",\"n1MessageClass\":\"5GMM\"}]"));
    a = register_json('a', OpenAPI_nf_type_AMF, extra);
    b = register_json('b', OpenAPI_nf_type_AMF, profile_subscriptions);

    /* the profile that the NRF returns has them all, as registered */
    profile = ogs_nnrf_nfm_build_nf_profile(a, OpenAPI_service_name_NULL, NULL, false);
    CHECK(profile != NULL);
    if (profile) {
        json = OpenAPI_nf_profile_convertToJSON(profile);
        text = json ? cJSON_PrintUnformatted(json) : NULL;
        if (json)
            cJSON_Delete(json);
        CHECK(text != NULL);
        if (text) {
            json = cJSON_Parse(text);
            list = json ? cJSON_GetObjectItemCaseSensitive(json, "defaultNotificationSubscriptions") : NULL;
            CHECK(cJSON_IsArray(list) && cJSON_GetArraySize(list) == 4);
            cJSON_ArrayForEach(item, list) {
                cJSON *uri_item = cJSON_GetObjectItemCaseSensitive(item, "callbackUri");

                if (cJSON_IsString(uri_item) && strstr(uri_item->valuestring, "/n2a")) {
                    cJSON *class_item = cJSON_GetObjectItemCaseSensitive(item, "n2InformationClass");

                    CHECK(cJSON_IsString(class_item) && strcmp(class_item->valuestring, "PWS") == 0);
                }
                count++;
            }
            CHECK(count == 4);
            CHECK(strstr(text, "/p1") != NULL && strstr(text, "/p2") != NULL && strstr(text, "/n2a") != NULL && strstr(text, "/n2b") != NULL);
            /* the NF service has its own subscription */
            CHECK(strstr(text, "/s1") != NULL);
            if (json)
                cJSON_Delete(json);
            cJSON_free(text);
        }
        ogs_nnrf_nfm_free_nf_profile(profile);
    }
    /* the NF with subscriptions at the profile level only: the consumer uses the endpoints of the profile, each of them in turn */
    for (i = 0; i < 200; i++) {
        uri = ogs_sbi_nf_instance_default_notification_uri(b, OpenAPI_notification_type_N1_MESSAGES, OpenAPI_n1_message_class_5GMM);
        if (uri && strstr(uri, "/p1"))
            p1++;
        else if (uri && strstr(uri, "/p2"))
            p2++;
        else
            other++;
    }
    CHECK(p1 > 0 && p2 > 0 && other == 0);

    /* the NF with a subscription of the NF service for the type: the endpoint of the service, not those of the profile */
    p1 = p2 = other = 0;
    for (i = 0; i < 50; i++) {
        uri = ogs_sbi_nf_instance_default_notification_uri(a, OpenAPI_notification_type_N1_MESSAGES, OpenAPI_n1_message_class_5GMM);
        if (uri && strstr(uri, "/s1"))
            p1++;
        else
            other++;
    }
    CHECK(p1 == 50 && other == 0);

    /* a type that the NF service does not have: the profile's */
    CHECK(ogs_sbi_nf_instance_default_notification_uri(a, OpenAPI_notification_type_N2_INFORMATION, OpenAPI_n1_message_class_NULL) != NULL);
    CHECK(ogs_sbi_nf_instance_default_notification_uri(a, OpenAPI_notification_type_LOCATION_NOTIFICATION, OpenAPI_n1_message_class_NULL) == NULL);

    ogs_sbi_nf_instance_remove_all();
}

/* the JSON of the NFProfile that the NRF builds from the registered NF, or NULL */
static cJSON *built_profile_json(ogs_sbi_nf_instance_t *nf_instance)
{
    OpenAPI_nf_profile_t *profile = ogs_nnrf_nfm_build_nf_profile(nf_instance, OpenAPI_service_name_NULL, NULL, false);
    cJSON *json = NULL, *copy = NULL;
    char *text = NULL;

    CHECK(profile != NULL);
    if (!profile)
        return NULL;
    json = OpenAPI_nf_profile_convertToJSON(profile);
    text = json ? cJSON_PrintUnformatted(json) : NULL;
    if (json)
        cJSON_Delete(json);
    if (text) {
        copy = cJSON_Parse(text);
        cJSON_free(text);
    }
    ogs_nnrf_nfm_free_nf_profile(profile);
    return copy;
}

/* true if the member of the object is an array of the given size whose first item has the name and the version */
static bool feature_array_is(const cJSON *object, const char *key, int size, const char *name, const char *version)
{
    cJSON *array = object ? cJSON_GetObjectItemCaseSensitive((cJSON *)object, key) : NULL;
    cJSON *first = cJSON_IsArray(array) ? cJSON_GetArrayItem(array, 0) : NULL;
    cJSON *n = first ? cJSON_GetObjectItemCaseSensitive(first, "featureName") : NULL;
    cJSON *v = first ? cJSON_GetObjectItemCaseSensitive(first, "featureVersion") : NULL;

    return cJSON_IsArray(array) && cJSON_GetArraySize(array) == size && cJSON_IsString(n) && strcmp(n->valuestring, name) == 0 &&
            cJSON_IsString(v) && strcmp(v->valuestring, version) == 0;
}

/*
 * An NF registers the vendor-specific features it supports in its NF profile and in its NF services, and the operations that an NF
 * service allows per NF type and per NF instance. The NRF keeps them as they are, so that a consumer that discovers the NF has them.
 * The attributes are a map of arrays: the value of a key is an array.
 *
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “When present, this attribute allows an NF requesting NF Discovery (e.g. an NF Service Consumer) to determine which vendor-specific extensions are supported in a given NF (e.g. an NF Service Producer), so as to select an appropriate NF with specific capability, or to include or not the vendor-specific attributes (see TS 29.500 [4] clause 6.6.3) required for a given feature in subsequent messages towards a certain NF.”
 * TS 29.510 V19.8.0 clause 6.1.6.2.3: “When present, this attribute allows the NF requesting NF discovery (e.g. an NF Service Consumer) to determine which vendor-specific extensions are supported in a given NF (e.g. an Service Producer) in order to select an appropriate NF, or to include or not include the vendor-specific attributes (see TS 29.500 [4] clause 6.6.3) required for a given feature in subsequent service requests towards a certain service instance of the NF Service Producer.”
 */
static void test_88abee9def38_the_nrf_keeps_the_vendor_specific_features_and_the_allowed_operations_of_a_registration(void)
{
    ogs_sbi_nf_instance_t *a, *b;
    cJSON *json, *services, *service, *map, *member, *flag;

    a = register_json('a', OpenAPI_nf_type_AMF,
            ",\"supportedVendorSpecificFeatures\":{\"000123\":[{\"featureName\":\"f1\",\"featureVersion\":\"1\"},"
            "{\"featureName\":\"f2\",\"featureVersion\":\"2\"}]},\"nfServices\":["
            SERVICE("s1", "namf-comm", ",\"supportedVendorSpecificFeatures\":{\"000456\":[{\"featureName\":\"g1\",\"featureVersion\":\"3\"}],"
                    "\"000789\":[{\"featureName\":\"h1\",\"featureVersion\":\"4\"}]}") ","
            SERVICE("s2", "namf-evts", ",\"allowedOperationsPerNfType\":{\"NEF\":[\"namf-evts\",\"namf-evts:subscribe\"],\"SMF\":[\"namf-evts\"]},"
                    "\"allowedOperationsPerNfInstance\":{\"4e0b2760-0356-42c4-b739-8d6aaa491b01\":[\"namf-evts\"]},"
                    "\"allowedOperationsPerNfInstanceOverrides\":true") "]");
    CHECK(a != NULL);
    b = register_json('b', OpenAPI_nf_type_AMF, "");
    CHECK(b != NULL);

    json = built_profile_json(a);
    CHECK(json != NULL);
    if (json) {
        /* the profile: the vendor ID is the key, its value an array with the two features */
        map = cJSON_GetObjectItemCaseSensitive(json, "supportedVendorSpecificFeatures");
        CHECK(cJSON_IsObject(map) && cJSON_GetArraySize(map) == 1);
        CHECK(feature_array_is(map, "000123", 2, "f1", "1"));
        services = cJSON_GetObjectItemCaseSensitive(json, "nfServices");
        CHECK(cJSON_IsArray(services) && cJSON_GetArraySize(services) == 2);

        /* the first NF service: two vendors */
        service = cJSON_GetArrayItem(services, 0);
        map = cJSON_GetObjectItemCaseSensitive(service, "supportedVendorSpecificFeatures");
        CHECK(cJSON_IsObject(map) && cJSON_GetArraySize(map) == 2);
        CHECK(feature_array_is(map, "000456", 1, "g1", "3"));
        CHECK(feature_array_is(map, "000789", 1, "h1", "4"));
        CHECK(cJSON_GetObjectItemCaseSensitive(service, "allowedOperationsPerNfType") == NULL);

        /* the second NF service: the allowed operations as the maps of arrays of scopes, and the override */
        service = cJSON_GetArrayItem(services, 1);
        map = cJSON_GetObjectItemCaseSensitive(service, "allowedOperationsPerNfType");
        CHECK(cJSON_IsObject(map) && cJSON_GetArraySize(map) == 2);
        member = cJSON_GetObjectItemCaseSensitive(map, "NEF");
        CHECK(cJSON_IsArray(member) && cJSON_GetArraySize(member) == 2 && cJSON_IsString(cJSON_GetArrayItem(member, 1)) &&
                strcmp(cJSON_GetArrayItem(member, 1)->valuestring, "namf-evts:subscribe") == 0);
        member = cJSON_GetObjectItemCaseSensitive(map, "SMF");
        CHECK(cJSON_IsArray(member) && cJSON_GetArraySize(member) == 1);
        map = cJSON_GetObjectItemCaseSensitive(service, "allowedOperationsPerNfInstance");
        member = cJSON_IsObject(map) ? cJSON_GetObjectItemCaseSensitive(map, "4e0b2760-0356-42c4-b739-8d6aaa491b01") : NULL;
        CHECK(cJSON_IsArray(member) && cJSON_GetArraySize(member) == 1);
        flag = cJSON_GetObjectItemCaseSensitive(service, "allowedOperationsPerNfInstanceOverrides");
        CHECK(cJSON_IsTrue(flag));
        cJSON_Delete(json);
    }

    /* an NF without them has none of them in its profile */
    json = built_profile_json(b);
    CHECK(json != NULL);
    if (json) {
        CHECK(cJSON_GetObjectItemCaseSensitive(json, "supportedVendorSpecificFeatures") == NULL);
        cJSON_Delete(json);
    }

    /* a profile of the same NF that has none of them replaces them */
    {
        char text[256];
        cJSON *again;
        OpenAPI_nf_profile_t *profile;

        snprintf(text, sizeof(text), "{\"nfInstanceId\":\"%s\",\"nfType\":\"AMF\",\"nfStatus\":\"REGISTERED\"}", id_of('a'));
        again = cJSON_Parse(text);
        profile = again ? OpenAPI_nf_profile_parseFromJSON(again) : NULL;
        CHECK(profile != NULL);
        if (profile) {
            CHECK(ogs_nnrf_nfm_handle_nf_profile(a, profile) == true);
            OpenAPI_nf_profile_free(profile);
        }
        if (again)
            cJSON_Delete(again);
    }
    json = built_profile_json(a);
    CHECK(json != NULL);
    if (json) {
        CHECK(cJSON_GetObjectItemCaseSensitive(json, "supportedVendorSpecificFeatures") == NULL);
        cJSON_Delete(json);
    }
    ogs_sbi_nf_instance_remove_all();
}

/* the SMFs that a query for an SMF finds, by the S-NSSAI, the DNN and the TAI (any of them may be absent: sst 0, NULL, tac 0) */
static const char *smf_query(uint8_t sst, uint32_t sd, const char *dnn, uint32_t tac)
{
    ogs_sbi_discovery_option_t *option = ogs_sbi_discovery_option_new();
    const char *found;

    if (sst) {
        ogs_s_nssai_t s_nssai = snssai(sst, sd);

        ogs_sbi_discovery_option_add_snssais(option, &s_nssai);
    }
    if (dnn)
        ogs_sbi_discovery_option_set_dnn(option, (char *)dnn);
    if (tac) {
        ogs_5gs_tai_t tai;

        memset(&tai, 0, sizeof(tai));
        tai.plmn_id = plmn(1, 1);
        tai.tac.v = tac;
        ogs_sbi_discovery_option_set_tai(option, &tai);
    }
    found = discover(OpenAPI_nf_type_SMF, option);
    ogs_sbi_discovery_option_free(option);
    return found;
}

/*
 * An SMF registers three smfInfo objects, each an independent combination of S-NSSAI, DNN and TAIs: the NRF finds it for the S-NSSAI,
 * the DNN and the TAI of one of them (the TAI is any when the object has none), whichever of the three the query has. An SMF with no
 * smfInfo and no smfInfoList can be selected for any S-NSSAI of its sNssais, for any DNN, TAI and access type.
 *
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “IEs which are defined as a list of xxxInfo objects (e.g. udrInfoList, smfInfoList, upfInfoList) to provide NF type specific information shall be interpreted as a union (not an intersection) of xxxInfo objects, where each xxxInfo object defines an independent combination of parameters that are supported by the NF.”
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “The absence of an IE within an xxxInfo object shall be interpreted with respect to the specific combination of parameters of the corresponding xxxInfo object.”
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “The SMF may be selected for any TAI for DNN Z, but only for TAI List 1 for DNN X and only for TAI List 2 for DNN Y.”
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “The absence of both the smfInfo and smfInfoList attributes in an SMF profile indicates that the SMF can be selected for any S-NSSAI listed in the sNssais and perPlmnSnssaiList IEs, or for any S-NSSAI if neither the sNssais IE nor the perPlmnSnssaiList IE are present, and for any DNN, TAI and access type.”
 */
static void test_88abee9def38_the_smf_infos_are_independent_combinations_of_snssai_dnn_and_tai(void)
{
#define INFO(__sd, __dnn, __tai) \
    "{\"sNssaiSmfInfoList\":[{\"sNssai\":{\"sst\":1,\"sd\":\"" __sd "\"},\"dnnSmfInfoList\":[{\"dnn\":\"" __dnn "\"}]}]" __tai "}"
    register_json('a', OpenAPI_nf_type_SMF, ",\"smfInfoList\":{"
            "\"1\":" INFO("000001", "x", ",\"taiList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"000001\"}]") ","
            "\"2\":" INFO("000002", "y", ",\"taiList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"000002\"}]") ","
            "\"3\":" INFO("000003", "z", "") "}");
    /* an SMF with no smfInfo and no smfInfoList serves the S-NSSAI of its profile */
    register_json('b', OpenAPI_nf_type_SMF, ",\"sNssais\":[{\"sst\":1,\"sd\":\"000009\"}]");
    register_json('c', OpenAPI_nf_type_SMF, "");

    /* the three combinations, with the TAI of each (the third has none: any TAI); b serves the S-NSSAI 000009 only, c any */
    CHECK_STR("ac", smf_query(1, 0x000003, "z", 1));
    CHECK_STR("ac", smf_query(1, 0x000003, "z", 2));
    CHECK_STR("ac", smf_query(1, 0x000001, "x", 1));
    CHECK_STR("c", smf_query(1, 0x000001, "x", 2));
    CHECK_STR("c", smf_query(1, 0x000002, "y", 1));
    CHECK_STR("ac", smf_query(1, 0x000002, "y", 2));
    /* the same with the DNN or the S-NSSAI only: the combination has the TAI of its own */
    CHECK_STR("bc", smf_query(0, 0, "y", 1));
    CHECK_STR("abc", smf_query(0, 0, "y", 2));
    CHECK_STR("c", smf_query(1, 0x000002, NULL, 1));
    CHECK_STR("ac", smf_query(1, 0x000002, NULL, 2));
    CHECK_STR("abc", smf_query(0, 0, "z", 5));
    /* an S-NSSAI of one combination with the DNN of another is not one of the combinations */
    CHECK_STR("c", smf_query(1, 0x000001, "y", 1));
    CHECK_STR("c", smf_query(1, 0x000001, "y", 2));
    /* without a TAI the combinations do not differ */
    CHECK_STR("ac", smf_query(1, 0x000001, "x", 0));
    CHECK_STR("ac", smf_query(1, 0x000002, "y", 0));

    /* the SMF without smfInfo: any DNN and TAI for the S-NSSAI of its sNssais; any S-NSSAI when it has none */
    CHECK_STR("bc", smf_query(1, 0x000009, "w", 7));
    CHECK_STR("c", smf_query(1, 0x00000a, "w", 7));
    CHECK_STR("bc", smf_query(0, 0, "anything", 9));
    ogs_sbi_nf_instance_remove_all();
#undef INFO
}

/*
 * The dnn of a query matches the DNN of a profile with the same Network Identifier and the same Operator Identifier, or when neither
 * has an Operator Identifier; when only the DNN of the profile has one; and when only the query has one, if it is the Operator
 * Identifier of a PLMN of the plmnList of the NF profile.
 *
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “The dnn query parameter shall be considered as matching a DNN attribute in the NF Profile of a given NF Instance if: - both contain the same Network Identifier and Operator Identifier; - both contain the same Network Identifier and none contains an Operator Identifier; - the dnn query parameter contains the Network Identifier only, the DNN value in the NF Profile contains both the Network Identifier and Operator Identifier, and both contain the same Network Identifier; or - the dnn query parameter contains both the Network Identifier and Operator Identifier, the DNN value in the NF Profile contains the Network Identifier only, both contain the same Network Identifier and the Operator Identifier matches one PLMN of the NF (i.e. plmnList of the NF Profile).”
 */
static void test_bcd1f5dbe768_the_dnn_of_the_query_matches_with_or_without_an_operator_identifier(void)
{
    register_json('a', OpenAPI_nf_type_SMF, ",\"plmnList\":[{\"mcc\":\"001\",\"mnc\":\"01\"}],\"smfInfo\":{\"sNssaiSmfInfoList\":["
            "{\"sNssai\":{\"sst\":1,\"sd\":\"000001\"},\"dnnSmfInfoList\":[{\"dnn\":\"internet\"},{\"dnn\":\"ims.mnc001.mcc001.gprs\"},"
            "{\"dnn\":\"voice.mnc002.mcc002.gprs\"}]}]}");
    register_json('b', OpenAPI_nf_type_SMF, ",\"smfInfo\":{\"sNssaiSmfInfoList\":["
            "{\"sNssai\":{\"sst\":1,\"sd\":\"000001\"},\"dnnSmfInfoList\":[{\"dnn\":\"internet\"}]}]}");

    /* the Network Identifier only on both sides; and the Network Identifier that the profile has no DNN for */
    CHECK_STR("ab", smf_query(1, 0x000001, "internet", 0));
    CHECK_STR("", smf_query(1, 0x000001, "other", 0));
    /* the query has an Operator Identifier and the DNN of the profile has none: that of a PLMN of the NF (a has 001/01, b has none) */
    CHECK_STR("a", smf_query(1, 0x000001, "internet.mnc001.mcc001.gprs", 0));
    CHECK_STR("", smf_query(1, 0x000001, "internet.mnc009.mcc009.gprs", 0));
    /* the profile has an Operator Identifier and the query has none */
    CHECK_STR("a", smf_query(1, 0x000001, "ims", 0));
    CHECK_STR("a", smf_query(1, 0x000001, "voice", 0));
    /* both have one: the same */
    CHECK_STR("a", smf_query(1, 0x000001, "ims.mnc001.mcc001.gprs", 0));
    CHECK_STR("", smf_query(1, 0x000001, "ims.mnc002.mcc002.gprs", 0));
    CHECK_STR("a", smf_query(1, 0x000001, "voice.mnc002.mcc002.gprs", 0));
    ogs_sbi_nf_instance_remove_all();
}

/*
 * The S-NSSAI of an smfInfo is an ExtSnssai that may have sdRanges or wildcardSd: the SMF is found for any S-NSSAI of them, and the
 * profile that the NRF returns has them as registered.
 *
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “An S-NSSAI value used in discovery request query parameters shall be considered as matching the S-NSSAI value in the NF Profile or NF Service of a given NF Instance if both the SST and SD components are identical (i.e. an S-NSSAI value where SD is absent, shall not be considered as matching an S-NSSAI where SD is present, regardless if SST is equal in both).”
 */
static void test_bcd1f5dbe768_the_smf_info_snssais_have_sd_ranges_and_wildcard_sd(void)
{
    char *text;

    register_json('a', OpenAPI_nf_type_SMF, ",\"smfInfo\":{\"sNssaiSmfInfoList\":["
            "{\"sNssai\":{\"sst\":1,\"sdRanges\":[{\"start\":\"000010\",\"end\":\"000020\"}]},\"dnnSmfInfoList\":[{\"dnn\":\"x\"}]},"
            "{\"sNssai\":{\"sst\":2,\"wildcardSd\":true},\"dnnSmfInfoList\":[{\"dnn\":\"x\"}]},"
            "{\"sNssai\":{\"sst\":3,\"sd\":\"000030\"},\"dnnSmfInfoList\":[{\"dnn\":\"x\"}]}]}");

    CHECK_STR("a", smf_query(1, 0x000010, "x", 0));
    CHECK_STR("a", smf_query(1, 0x000015, "x", 0));
    CHECK_STR("a", smf_query(1, 0x000020, "x", 0));
    CHECK_STR("", smf_query(1, 0x00000f, "x", 0));
    CHECK_STR("", smf_query(1, 0x000021, "x", 0));
    CHECK_STR("a", smf_query(2, 0x000001, "x", 0));
    CHECK_STR("a", smf_query(2, 0xabcdef, "x", 0));
    CHECK_STR("a", smf_query(3, 0x000030, "x", 0));
    CHECK_STR("", smf_query(3, 0x000031, "x", 0));
    CHECK_STR("", smf_query(4, 0x000010, "x", 0));
    CHECK_STR("a", smf_query(1, 0x000015, NULL, 0));
    CHECK_STR("", smf_query(1, 0x000015, "y", 0));

    /* the profile that the NRF returns has the ranges and the wildcard of the S-NSSAIs as they were registered */
    CHECK_STR("a", smf_query(1, 0x000015, "x", 0));
    text = members_in_answer('a', "smfInfo");
    CHECK(text != NULL && strstr(text, "\"sdRanges\":[{\"start\":\"000010\",\"end\":\"000020\"}]") != NULL &&
            strstr(text, "\"wildcardSd\":true") != NULL && strstr(text, "\"sd\":\"000030\"") != NULL);
    if (text)
        cJSON_free(text);
    ogs_sbi_nf_instance_remove_all();
}

/*
 * The NRF that supports additional-snssais finds the NFs by snssais as before, and the S-NSSAIs of the profiles it returns have, besides
 * those of snssais that the NF supports, those of additional-snssais that it supports (an ExtSnssai may have sdRanges). The list adds
 * nothing to the NFs that are found.
 *
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “This IE may be included if the "snssais" IE is present. If this IE is present and supported by the NRF, when the NRF has successfully discovered NF (service) instances based on the "snssais" IE, the S-NSSAIs included in the NF profiles/NF services of NF (Service) Instances returned by the NRF shall additionally include the interclause of the S-NSSAIs listed in this IE and the S-NSSAIs supported by those NF (Service) Instances.”
 */
static void test_bcd1f5dbe768_the_nrf_returns_the_additional_snssais_that_the_nf_supports(void)
{
    ogs_s_nssai_t s12 = snssai(1, 2), s22 = snssai(2, 2), s33 = snssai(3, 3), s44 = snssai(4, 4);
    ogs_sbi_discovery_option_t *option;
    char *text;

    register_json('a', OpenAPI_nf_type_NEF, ",\"sNssais\":[{\"sst\":1,\"sd\":\"000001\"},{\"sst\":2,\"sd\":\"000002\"},{\"sst\":3,\"sd\":\"000003\"}]");
    register_json('b', OpenAPI_nf_type_NEF, ",\"sNssais\":[{\"sst\":1,\"sd\":\"000002\"}]");

    /* snssais 1/1 and additional 2/2 and 4/4: a is found by 1/1 and has 1/1 and 2/2 (it does not have 4/4); b is not found */
    option = option_with_snssai(1, 1);
    ogs_sbi_discovery_option_add_additional_snssais(option, &s22);
    ogs_sbi_discovery_option_add_additional_snssais(option, &s44);
    CHECK_STR("a", discover(OpenAPI_nf_type_NEF, option));
    text = members_in_answer('a', "sNssais");
    CHECK(text != NULL && strstr(text, "\"sd\":\"000001\"") != NULL && strstr(text, "\"sd\":\"000002\"") != NULL &&
            strstr(text, "\"sd\":\"000003\"") == NULL && strstr(text, "\"sst\":4") == NULL);
    if (text)
        cJSON_free(text);
    ogs_sbi_discovery_option_free(option);

    /* the S-NSSAI that is only in additional-snssais does not find the NF (b has 1/2, which is not in snssais) */
    option = option_with_snssai(1, 1);
    ogs_sbi_discovery_option_add_additional_snssais(option, &s12);
    CHECK_STR("a", discover(OpenAPI_nf_type_NEF, option));
    ogs_sbi_discovery_option_free(option);

    /* without snssais the list is not used: the NFs are all and the profile has all its S-NSSAIs */
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_add_additional_snssais(option, &s33);
    CHECK_STR("ab", discover(OpenAPI_nf_type_NEF, option));
    text = members_in_answer('a', "sNssais");
    CHECK(text != NULL && strstr(text, "\"sd\":\"000001\"") != NULL && strstr(text, "\"sd\":\"000003\"") != NULL);
    if (text)
        cJSON_free(text);
    ogs_sbi_discovery_option_free(option);

    /* an ExtSnssai with sdRanges in additional-snssais: the S-NSSAIs of the NF in the ranges are in the profile */
    option = option_with_snssai(1, 1);
    CHECK_STR("a", discover_with(OpenAPI_nf_type_NEF, option, "additional-snssais",
            "[{\"sst\":3,\"sdRanges\":[{\"start\":\"000001\",\"end\":\"000005\"}]}]"));
    text = members_in_answer('a', "sNssais");
    CHECK(text != NULL && strstr(text, "\"sd\":\"000001\"") != NULL && strstr(text, "\"sd\":\"000003\"") != NULL &&
            strstr(text, "\"sd\":\"000002\"") == NULL);
    if (text)
        cJSON_free(text);
    ogs_sbi_discovery_option_free(option);

    ogs_sbi_nf_instance_remove_all();
}

/* the UPFs that a query for a UPF finds, by the S-NSSAI, the DNN, the TAI and the upf-iwk-eps-ind (iwk: -1 none, 0 false, 1 true) */
static const char *upf_query(uint8_t sst, uint32_t sd, const char *dnn, uint32_t tac, int iwk)
{
    ogs_sbi_discovery_option_t *option = ogs_sbi_discovery_option_new();
    const char *found;

    if (sst) {
        ogs_s_nssai_t s_nssai = snssai(sst, sd);

        ogs_sbi_discovery_option_add_snssais(option, &s_nssai);
    }
    if (dnn)
        ogs_sbi_discovery_option_set_dnn(option, (char *)dnn);
    if (tac) {
        ogs_5gs_tai_t tai;

        memset(&tai, 0, sizeof(tai));
        tai.plmn_id = plmn(1, 1);
        tai.tac.v = tac;
        ogs_sbi_discovery_option_set_tai(option, &tai);
    }
    if (iwk >= 0)
        ogs_sbi_discovery_option_set_upf_iwk_eps_ind(option, iwk ? true : false);
    found = discover(OpenAPI_nf_type_UPF, option);
    ogs_sbi_discovery_option_free(option);
    return found;
}

/*
 * A UPF registers its UpfInfo, each an independent combination of S-NSSAIs with DNNs, TAIs and the support of the interworking with EPS
 * (iwkEpsInd, which is false when it is absent). The NRF finds a UPF that supports the interworking with EPS (upf-iwk-eps-ind true)
 * only with an UpfInfo that has iwkEpsInd true, a UPF that does not (false) with an UpfInfo that has it false or none, and each of
 * the other values of the query has to be in the same UpfInfo. The profile that it returns has the UpfInfo as they were registered.
 *
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “If a UPF supporting interworking with EPS is requested to be discovered, the NRF shall return in the response the UPF instances registered with the upfInfo containing iwkEpsInd set to true.”
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “When present, this IE indicates whether a UPF supporting interworking with EPS needs to be discovered. true: A UPF supporting interworking with EPS is requested to be discovered; false: A UPF not supporting interworking with EPS is requested to be discovered.”
 * TS 29.510 V19.8.0 clause 6.1.6.2.13: “Indicates whether interworking with EPS is supported by the UPF. true: Supported false (default): Not Supported”
 */
static void test_bcd1f5dbe768_the_nrf_finds_the_upf_that_supports_the_interworking_with_eps_by_its_upf_info(void)
{
#define TAI_OF(__tac) ",\"taiList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"" __tac "\"}]"
#define UINFO(__sd, __dnn, __extra) \
    "{\"sNssaiUpfInfoList\":[{\"sNssai\":{\"sst\":1,\"sd\":\"" __sd "\"},\"dnnUpfInfoList\":[{\"dnn\":\"" __dnn "\"}]}]" __extra "}"
    char *text;

    register_json('a', OpenAPI_nf_type_UPF, ",\"upfInfoList\":{"
            "\"1\":" UINFO("000001", "x", ",\"iwkEpsInd\":true" TAI_OF("000001")) ","
            "\"2\":" UINFO("000002", "y", TAI_OF("000002")) "}");
    register_json('b', OpenAPI_nf_type_UPF, ",\"upfInfo\":" UINFO("000001", "x", ",\"iwkEpsInd\":false"));
    register_json('c', OpenAPI_nf_type_UPF, ",\"upfInfo\":" UINFO("000001", "x", ""));
    register_json('d', OpenAPI_nf_type_UPF, "");

    /* the interworking with EPS: only the UpfInfo with iwkEpsInd true; false (or absent) is the one that does not support it */
    CHECK_STR("a", upf_query(0, 0, NULL, 0, 1));
    CHECK_STR("abcd", upf_query(0, 0, NULL, 0, 0));
    CHECK_STR("abcd", upf_query(0, 0, NULL, 0, -1));
    /* with the other values of the query, in the same UpfInfo */
    CHECK_STR("a", upf_query(1, 0x000001, "x", 1, 1));
    CHECK_STR("", upf_query(1, 0x000002, NULL, 0, 1));
    CHECK_STR("ad", upf_query(1, 0x000002, "y", 2, 0));
    /* the S-NSSAI, the DNN and the TAI of one UpfInfo: a has 1/1 x for the TAI 1 and 1/2 y for the TAI 2 */
    CHECK_STR("bcd", upf_query(1, 0x000001, "x", 2, -1));
    CHECK_STR("abcd", upf_query(1, 0x000001, "x", 1, -1));
    CHECK_STR("d", upf_query(1, 0x000002, "x", 0, -1));
    CHECK_STR("ad", upf_query(0, 0, "y", 2, -1));
    CHECK_STR("d", upf_query(0, 0, "y", 1, -1));

    /* the profile returned has the UpfInfo as they were registered: two for a (upfInfoList), one for b (upfInfo), none for d */
    CHECK_STR("abcd", upf_query(0, 0, NULL, 0, -1));
    text = members_in_answer('a', "upfInfoList");
    CHECK(text != NULL && strstr(text, "\"iwkEpsInd\":true") != NULL && strstr(text, "\"sd\":\"000002\"") != NULL &&
            strstr(text, "\"tac\":\"000002\"") != NULL);
    if (text)
        cJSON_free(text);
    text = members_in_answer('b', "upfInfo");
    CHECK(text != NULL && strstr(text, "\"iwkEpsInd\":false") != NULL && strstr(text, "\"dnn\":\"x\"") != NULL);
    if (text)
        cJSON_free(text);
    text = members_in_answer('d', "upfInfo");
    CHECK(text == NULL);
    ogs_sbi_nf_instance_remove_all();
#undef UINFO
#undef TAI_OF
}

/* the text of the member "key" of the NF profile of the NF instance "x" as the NRF would return it ("" when there is none) */
static const char *profile_member(ogs_sbi_nf_instance_t *nf_instance, const char *key)
{
    static char text[1024];
    cJSON *json = built_profile_json(nf_instance), *member = json ? cJSON_GetObjectItemCaseSensitive(json, key) : NULL;
    char *printed = member ? cJSON_PrintUnformatted(member) : NULL;

    snprintf(text, sizeof(text), "%s", printed ? printed : "");
    if (printed)
        cJSON_free(printed);
    if (json)
        cJSON_Delete(json);
    return text;
}

/*
 * A partial update of the NF profile adds, replaces and deletes parameters of the profile and the services of the NF and their
 * parameters. The operations are executed all or none: one on a parameter that does not exist is a conflict, and the profile is
 * left as it was; an update that would leave a profile that is not valid is refused as well. What the update does not touch stays.
 *
 * TS 29.510 V19.8.0 clause 5.2.2.3.1B: “This partial update shall be used to add/delete/replace individual parameters of the NF Instance, and also to add/delete/replace any of the services (and their parameters) offered by the NF Instance.”
 * TS 29.510 V19.8.0 clause 5.2.2.3.1B: “In order to leave the NF Profile in a consistent state, all the operations specified by the PATCH request body shall be executed atomically.”
 * TS 29.510 V19.8.0 clause 5.2.2.3.1B: “If no precondition was defined in the request and another confliction has been detected (e.g. to change value of a non-existing IE), the NRF shall return "409 Conflicting" status code with the ProblemDetails IE providing details of the error.”
 */
static void test_88abee9def38_a_partial_update_adds_replaces_and_deletes_parameters_and_services_all_or_none(void)
{
    ogs_sbi_nf_instance_t *a;
    struct patch_op replace_fqdn[] = {{OpenAPI_patch_operation_replace, "/fqdn", "\"amf2.example.net\""}};
    struct patch_op many[] = {
        {OpenAPI_patch_operation_add, "/allowedNfTypes/-", "\"AMF\""},
        {OpenAPI_patch_operation_replace, "/nfServiceList/s1/priority", "7"},
        {OpenAPI_patch_operation__remove, "/nfServiceList/s2", NULL},
        {OpenAPI_patch_operation_add, "/nfServiceList/s3", "{\"serviceInstanceId\":\"s3\",\"serviceName\":\"namf-loc\","
                "\"versions\":[{\"apiVersionInUri\":\"v1\",\"apiFullVersion\":\"1.0.0\"}],\"scheme\":\"http\",\"nfServiceStatus\":\"REGISTERED\"}"},
        {OpenAPI_patch_operation_add, "/nfServiceList/s3/capacity", "55"},
        {OpenAPI_patch_operation__remove, "/locality", NULL},
    };
    struct patch_op atomic[] = {
        {OpenAPI_patch_operation_replace, "/fqdn", "\"never.example.net\""},
        {OpenAPI_patch_operation__remove, "/nonexistent", NULL},
    };
    struct patch_op conflict_replace[] = {{OpenAPI_patch_operation_replace, "/nonexistent", "1"}};
    struct patch_op conflict_parent[] = {{OpenAPI_patch_operation_add, "/nfServiceList/zz/priority", "1"}};
    struct patch_op conflict_index[] = {{OpenAPI_patch_operation_add, "/allowedNfTypes/9", "\"UDM\""}};
    struct patch_op conflict_twice[] = {
        {OpenAPI_patch_operation__remove, "/capacity", NULL},
        {OpenAPI_patch_operation__remove, "/capacity", NULL},
    };
    struct patch_op invalid[] = {{OpenAPI_patch_operation__remove, "/nfType", NULL}};
    struct patch_op other_id[] = {{OpenAPI_patch_operation_replace, "/nfInstanceId", "\"00000000-0000-4000-8000-0000000000ff\""}};
    struct patch_op escaped[] = {
        {OpenAPI_patch_operation_add, "/nfServiceList/a~1b", "{\"serviceInstanceId\":\"a/b\",\"serviceName\":\"namf-mt\","
                "\"versions\":[{\"apiVersionInUri\":\"v1\",\"apiFullVersion\":\"1.0.0\"}],\"scheme\":\"http\",\"nfServiceStatus\":\"REGISTERED\"}"},
    };
    char before[1024];
    cJSON *json;

    a = register_json('a', OpenAPI_nf_type_AMF, ",\"fqdn\":\"amf1.example.net\",\"heartBeatTimer\":30,\"locality\":\"L1\",\"priority\":5,"
            "\"capacity\":100,\"allowedNfTypes\":[\"SMF\"],\"sNssais\":[{\"sst\":1,\"sd\":\"000001\"}],\"nfServices\":["
            SERVICE("s1", "namf-comm", ",\"priority\":1") "," SERVICE("s2", "namf-evts", "") "]");

    /* a parameter is replaced; the others, the NF services and the heart-beat timer of the profile stay */
    CHECK(send_patch(a, replace_fqdn, 1) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK_STR("\"amf2.example.net\"", profile_member(a, "fqdn"));
    CHECK_STR("\"L1\"", profile_member(a, "locality"));
    CHECK_STR("5", profile_member(a, "priority"));
    CHECK_STR("[\"SMF\"]", profile_member(a, "allowedNfTypes"));
    CHECK_STR("[{\"sst\":1,\"sd\":\"000001\"}]", profile_member(a, "sNssais"));
    CHECK_STR("30", profile_member(a, "heartBeatTimer"));
    CHECK(a->time.heartbeat_interval == 30);
    CHECK(cJSON_GetArraySize(json = cJSON_Parse(profile_member(a, "nfServices"))) == 2);
    cJSON_Delete(json);

    /* several operations: the end of an array, a parameter of a service, a service removed and one added with a parameter, a removal */
    CHECK(send_patch(a, many, 6) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK_STR("[\"SMF\",\"AMF\"]", profile_member(a, "allowedNfTypes"));
    CHECK_STR("", profile_member(a, "locality"));
    json = cJSON_Parse(profile_member(a, "nfServices"));
    CHECK(cJSON_GetArraySize(json) == 2);
    CHECK(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(json, 0), "priority") != NULL &&
            cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(json, 0), "priority")->valueint == 7);
    CHECK(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(json, 1), "capacity") != NULL &&
            cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(json, 1), "capacity")->valueint == 55);
    cJSON_Delete(json);
    CHECK(ogs_sbi_nf_service_find_by_id(a, "s2") == NULL);
    CHECK(ogs_sbi_nf_service_find_by_id(a, "s3") != NULL);

    /* a service whose id has a slash is in the path with ~1 */
    CHECK(send_patch(a, escaped, 1) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(ogs_sbi_nf_service_find_by_id(a, "a/b") != NULL);

    /* all or none: the first operation is valid, the second is a conflict, and the profile is as it was */
    snprintf(before, sizeof(before), "%s", profile_member(a, "fqdn"));
    CHECK(send_patch(a, atomic, 2) == OGS_SBI_HTTP_STATUS_CONFLICT);
    CHECK_STR(before, profile_member(a, "fqdn"));
    CHECK(send_patch(a, conflict_replace, 1) == OGS_SBI_HTTP_STATUS_CONFLICT);
    CHECK(send_patch(a, conflict_parent, 1) == OGS_SBI_HTTP_STATUS_CONFLICT);
    CHECK(send_patch(a, conflict_index, 1) == OGS_SBI_HTTP_STATUS_CONFLICT);
    CHECK_STR("[\"SMF\",\"AMF\"]", profile_member(a, "allowedNfTypes"));
    CHECK(send_patch(a, conflict_twice, 2) == OGS_SBI_HTTP_STATUS_CONFLICT);
    CHECK_STR("100", profile_member(a, "capacity"));

    /* a profile that is not valid is not made, and the NF instance does not change */
    CHECK(send_patch(a, invalid, 1) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(a->nf_type == OpenAPI_nf_type_AMF);
    CHECK(send_patch(a, other_id, 1) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR(before, profile_member(a, "fqdn"));
    CHECK(ogs_sbi_nf_service_find_by_id(a, "s1") != NULL);
    ogs_sbi_nf_instance_remove_all();
}

/* the NF instance "x" is asked for its profile: the status of the answer (the entity-tag is in answer_etag) */
static int retrieve_profile(char x)
{
    (void)retrieve_services(x, NULL, true);
    return answer_status;
}

/*
 * The NRF gives an entity-tag with the profile it creates, returns and updates (not in the answer of a Heart-Beat), and an update that
 * holds the profile against an entity-tag that is not its own is refused with 412 and changes nothing; with the entity-tag it has, or "*",
 * it is done, and the profile has another entity-tag.
 *
 * TS 29.510 V19.8.0 clause 6.1.2.2.4: “It shall contain a server-generated strong validator, that allows further matching of this value (included in subsequent client requests) with a given resource representation stored in the server or in a cache.”
 * TS 29.510 V19.8.0 clause 6.1.2.2.4: “An "Etag" (entity-tag) header shall not be included in HTTP responses for Heart-Beat operation.”
 * TS 29.510 V19.8.0 clause 5.2.2.3.1B: “If "If-Match" header is received with an entity tag different from the entity-tag in NRF for NF profile of the target NF instance, the NRF shall return "412 Precondition Failed" status code with the ProblemDetails IE providing details of the error.”
 */
static void test_88abee9def38_the_entity_tag_of_the_profile_holds_a_partial_update(void)
{
    ogs_sbi_nf_instance_t *a;
    struct patch_op replace_fqdn[] = {{OpenAPI_patch_operation_replace, "/fqdn", "\"amf2.example.net\""}};
    struct patch_op replace_fqdn_again[] = {{OpenAPI_patch_operation_replace, "/fqdn", "\"amf3.example.net\""}};
    struct patch_op heart_beat[] = {{OpenAPI_patch_operation_replace, "/nfStatus", "\"REGISTERED\""}};
    char first[64], second[64];

    a = register_json('a', OpenAPI_nf_type_AMF, ",\"fqdn\":\"amf1.example.net\"");

    /* the profile has a tag, the same until it changes */
    CHECK(retrieve_profile('a') == OGS_SBI_HTTP_STATUS_OK);
    CHECK(answer_etag[0] == '"' && strlen(answer_etag) > 10);
    snprintf(first, sizeof(first), "%s", answer_etag);
    CHECK(retrieve_profile('a') == OGS_SBI_HTTP_STATUS_OK);
    CHECK_STR(first, answer_etag);

    /* an If-Match that is not the tag of the profile: 412 and nothing changes */
    patch_if_match = "\"0123456789abcdef0123456789abcdef\"";
    CHECK(send_patch(a, replace_fqdn, 1) == OGS_SBI_HTTP_STATUS_PRECONDITION_FAILED);
    CHECK_STR("\"amf1.example.net\"", profile_member(a, "fqdn"));
    CHECK(retrieve_profile('a') == OGS_SBI_HTTP_STATUS_OK);
    CHECK_STR(first, answer_etag);

    /* the tag of the profile (among others): done; the answer has the tag of the profile as it is now */
    {
        char list[160];

        snprintf(list, sizeof(list), "\"abc\", %s", first);
        patch_if_match = list;
        CHECK(send_patch(a, replace_fqdn, 1) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
        CHECK_STR("\"amf2.example.net\"", profile_member(a, "fqdn"));
        CHECK(answer_etag[0] == '"' && strcmp(answer_etag, first) != 0);
        snprintf(second, sizeof(second), "%s", answer_etag);
        CHECK(retrieve_profile('a') == OGS_SBI_HTTP_STATUS_OK);
        CHECK_STR(second, answer_etag);

        /* the old tag no longer holds */
        patch_if_match = first;
        CHECK(send_patch(a, replace_fqdn_again, 1) == OGS_SBI_HTTP_STATUS_PRECONDITION_FAILED);
        CHECK_STR("\"amf2.example.net\"", profile_member(a, "fqdn"));
    }

    /* "*" matches any tag; without If-Match there is no precondition */
    patch_if_match = "*";
    CHECK(send_patch(a, replace_fqdn_again, 1) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK_STR("\"amf3.example.net\"", profile_member(a, "fqdn"));
    patch_if_match = NULL;
    CHECK(send_patch(a, replace_fqdn, 1) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK_STR("\"amf2.example.net\"", profile_member(a, "fqdn"));

    /* the answer of a Heart-Beat has no entity-tag */
    CHECK(send_patch(a, heart_beat, 1) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK_STR("", answer_etag);
    ogs_sbi_nf_instance_remove_all();
}

/*
 * An NF that registers again, with a PUT, replaces its profile completely: an NF service that the new profile does not have is not
 * the NF's any more, and the profile that the NRF returns has the NF services of the new one only.
 *
 * TS 29.510 V19.8.0 clause 5.2.2.3.1A: “The content of the PUT request shall contain a representation of the NF Instance to be completely replaced in the NRF.”
 */
static void test_88abee9def38_a_put_replaces_the_nf_services_of_the_profile_completely(void)
{
    ogs_sbi_nf_instance_t *a = register_json('a', OpenAPI_nf_type_NEF, ",\"ipv4Addresses\":[\"127.0.0.5\"],\"nfServices\":["
            SERVICE("s1", "nnef-eventexposure", "") "," SERVICE("s2", "nnef-pfdmanagement", "") "]");
    cJSON *json;

    CHECK(ogs_sbi_nf_service_find_by_id(a, "s1") != NULL && ogs_sbi_nf_service_find_by_id(a, "s2") != NULL);
    CHECK(send_put(a, "REGISTERED", ",\"nfServices\":[" SERVICE("s1", "nnef-eventexposure", "") "," SERVICE("s3", "nnef-smcontext", "") "]")
            == OGS_SBI_HTTP_STATUS_OK);
    CHECK(ogs_sbi_nf_service_find_by_id(a, "s1") != NULL);
    CHECK(ogs_sbi_nf_service_find_by_id(a, "s2") == NULL);
    CHECK(ogs_sbi_nf_service_find_by_id(a, "s3") != NULL);
    json = cJSON_Parse(profile_member(a, "nfServices"));
    CHECK(cJSON_GetArraySize(json) == 2);
    cJSON_Delete(json);
    ogs_sbi_nf_instance_remove_all();
}

int main(void)
{
    if (setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the NRF context\n");
        return 2;
    }

    test_bcd1f5dbe768_the_query_carries_the_requester_and_the_per_plmn_snssais();
    test_bcd1f5dbe768_an_snssai_is_served_when_sst_and_sd_are_the_same();
    test_bcd1f5dbe768_the_nrf_returns_the_nfs_that_serve_the_snssais_of_the_query();
    test_bcd1f5dbe768_the_nrf_applies_the_per_plmn_list_of_the_query();
    test_88abee9def38_a_suspended_or_undiscoverable_nf_is_not_discovered();
    test_bcd1f5dbe768_the_nrf_returns_the_nfs_that_allow_the_requester();
    test_88abee9def38_the_profile_keeps_the_per_plmn_list_the_allowed_attributes_and_the_shutdown_time();
    test_88abee9def38_the_sd_ranges_and_the_wildcard_sd_of_the_profile_serve_the_snssais_of_the_query();
    test_bcd1f5dbe768_the_sd_ranges_and_the_wildcard_sd_serve_the_per_plmn_list_of_the_query();
    test_bcd1f5dbe768_the_sd_ranges_and_the_wildcard_sd_serve_the_slices_of_the_requester();
    test_88abee9def38_an_nf_service_has_its_own_allowed_attributes_that_prevail_over_the_profile();
    test_a3c01de5eb_the_nrf_does_not_compile_a_large_pattern_of_an_nf();
    test_bcd1f5dbe768_the_snssais_of_an_nf_service_prevail_over_those_of_the_nf();
    test_88abee9def38_an_nf_that_leaves_undiscoverable_removes_its_shutdown_time_with_a_put_or_a_patch();
    test_88abee9def38_the_profile_of_a_notification_has_no_authorization_attributes();
    test_88abee9def38_a_change_that_makes_an_nf_start_or_stop_being_authorized_for_a_subscriber_is_notified();
    test_88abee9def38_a_replacement_of_the_profile_notifies_the_subscribers_that_start_or_stop_being_authorized();
    test_bcd1f5dbe768_the_nrf_returns_the_nef_with_the_nef_id_of_the_query();
    test_88abee9def38_the_nrf_returns_the_nf_services_as_a_map_to_a_consumer_that_supports_the_service_map();
    test_88abee9def38_the_nrf_keeps_the_default_notification_subscriptions_and_a_consumer_takes_one_of_the_endpoints();
    test_88abee9def38_the_nrf_keeps_the_vendor_specific_features_and_the_allowed_operations_of_a_registration();
    test_88abee9def38_the_smf_infos_are_independent_combinations_of_snssai_dnn_and_tai();
    test_bcd1f5dbe768_the_dnn_of_the_query_matches_with_or_without_an_operator_identifier();
    test_bcd1f5dbe768_the_smf_info_snssais_have_sd_ranges_and_wildcard_sd();
    test_bcd1f5dbe768_the_nrf_returns_the_additional_snssais_that_the_nf_supports();
    test_bcd1f5dbe768_the_nrf_finds_the_upf_that_supports_the_interworking_with_eps_by_its_upf_info();
    test_88abee9def38_a_partial_update_adds_replaces_and_deletes_parameters_and_services_all_or_none();
    test_88abee9def38_the_entity_tag_of_the_profile_holds_a_partial_update();
    test_88abee9def38_a_put_replaces_the_nf_services_of_the_profile_completely();

    forget_answer();
    forget_sent();
    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
