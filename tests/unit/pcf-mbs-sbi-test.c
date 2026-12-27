/*
 * Unit tests of the PCF as a consumer of the Nbsf_Management service (src/pcf/mbs-sbi.c): the binding that it registers, the
 * PCF that the BSF names for the redirection, when the BSF is asked and when the binding is given up. They need no peer;
 * tests/unit/bsf-mbs-binding-test.c is the BSF side of the exchange.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test pcf-mbs-sbi`. A test carries the board
 * case id of the sentence it checks in its name.
 */

#include <unistd.h>
#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "mbs-sbi.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

#define CHECK_INT(expected, actual) do { \
    long e_ = (long)(expected), a_ = (long)(actual); \
    checks++; \
    if (e_ != a_) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: expected %ld got %ld\n", __FILE__, __LINE__, e_, a_); \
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

#define SSM "{\"ssm\":{\"sourceIpAddr\":{\"ipv4Addr\":\"10.0.0.1\"},\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.1\"}}}"
#define TMGI "{\"tmgi\":{\"mbsServiceId\":\"000002\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}"
#define FLOW "\"mbsFlowDescs\":[\"permit out 17 from 10.0.0.1 to 232.1.1.1 5004\"]"
#define AUDIO_COMP(num, bw) \
    "\"" #num "\":{\"mbsMedCompNum\":" #num "," FLOW ",\"mbsMediaInfo\":{\"mbsMedType\":\"AUDIO\",\"maxReqMbsBwDl\":\"" bw "\"}}"
#define SERV_INFO(comps) "\"mbsServInfo\":{\"mbsMediaComps\":{" comps "}}"

static cJSON *json_or_die(const char *json)
{
    cJSON *item = cJSON_Parse(json);

    if (!item) {
        fprintf(stderr, "bad test JSON: %s\n", json);
        exit(2);
    }
    return item;
}

static OpenAPI_mbs_session_id_t *session_id(const char *json)
{
    cJSON *item = json_or_die(json);
    OpenAPI_mbs_session_id_t *data = OpenAPI_mbs_session_id_parseFromJSON(item);

    cJSON_Delete(item);
    if (!data) {
        fprintf(stderr, "test JSON is not an MbsSessionId: %s\n", json);
        exit(2);
    }
    return data;
}

static OpenAPI_mbs_policy_ctxt_data_t *policy_ctxt(const char *json)
{
    cJSON *item = json_or_die(json);
    OpenAPI_mbs_policy_ctxt_data_t *data = OpenAPI_mbs_policy_ctxt_data_parseFromJSON(item);

    cJSON_Delete(item);
    if (!data) {
        fprintf(stderr, "test JSON is not an MbsPolicyCtxtData: %s\n", json);
        exit(2);
    }
    return data;
}

static OpenAPI_mbs_app_session_ctxt_t *app_ctxt(const char *json)
{
    cJSON *item = json_or_die(json);
    OpenAPI_mbs_app_session_ctxt_t *data = OpenAPI_mbs_app_session_ctxt_parseFromJSON(item);

    cJSON_Delete(item);
    if (!data) {
        fprintf(stderr, "test JSON is not an MbsAppSessionCtxt: %s\n", json);
        exit(2);
    }
    return data;
}

/*
 * TS 29.521 V19.7.0 clause 4.2.2.4: “1. The NF service consumer (e.g. PCF for an MBS Session) shall invoke the Nbsf_Management_Register service operation to register a new PCF for an MBS Session binding at the BSF. The NF service consumer shall send for this purpose an HTTP POST request targeting the "PCF for an MBS Session Bindings" resource URI, i.e. "{apiRoot}/nbsf-management/<apiVersion>/pcf-mbs-bindings", with the request body containing the PcfMbsBinding data structure that shall include:” (case b1f0371ab4a4)
 * TS 29.521 V19.7.0 clause 4.2.2.4: “- the identifier of the MBS Session to which the MBS Session binding is related, within the "mbsSessionId" attribute; and” (case b1f0371ab4a4)
 * TS 29.521 V19.7.0 clause 4.2.2.4: “- the IP end point(s) of the PCF handling the MBS Session, if available, within the "pcfIpEndPoints" attribute;” (case b1f0371ab4a4)
 * TS 29.521 V19.7.0 clause 4.2.2.4: “- the identifier of the PCF instance handling the concerned MBS Session, within the "pcfId" attribute;” (case b1f0371ab4a4)
 * TS 29.521 V19.7.0 clause 4.2.2.4: “- the recovery timestamp of the NF service consumer (e.g. PCF for an MBS Session), within the "recoveryTime" attribute.” (case b1f0371ab4a4)
 * TS 29.513 V19.7.0 clause 8.6.3.2: “the PCF shall invoke the Nbsf_Management_Register service operation by sending an HTTP POST request targeting the resource URI of the "PCF for an MBS Session Bindings" resource.” (case fb4365d0bccc)
 */
static void test_binding_wire_fb4365d0bccc(void)
{
    OpenAPI_mbs_session_id_t *id = session_id(SSM);
    OpenAPI_list_t *endpoints = OpenAPI_list_create();
    OpenAPI_pcf_mbs_binding_t *binding;
    cJSON *json;
    const cJSON *item, *endpoint;

    CHECK(endpoints != NULL);
    {
        OpenAPI_ip_end_point_t *ep = ogs_calloc(1, sizeof(*ep));

        ep->ipv4_address = ogs_strdup("192.0.2.7");
        ep->is_port = true;
        ep->port = 7777;
        OpenAPI_list_add(endpoints, ep);
    }
    binding = pcf_mbs_binding_build(id, "0e7a3d2c-6f5b-41ed-9b7d-0a1b2c3d4e5f", NULL, endpoints, "2026-01-01T00:00:00Z");
    CHECK(binding != NULL);
    OpenAPI_mbs_session_id_free(id);
    if (!binding) return;

    json = OpenAPI_pcf_mbs_binding_convertToJSON(binding);
    CHECK(json != NULL);
    if (json) {
        item = cJSON_GetObjectItemCaseSensitive(json, "mbsSessionId");
        CHECK(item != NULL);
        CHECK(cJSON_GetObjectItemCaseSensitive(item, "ssm") != NULL);
        item = cJSON_GetObjectItemCaseSensitive(json, "pcfId");
        CHECK(cJSON_IsString(item));
        if (cJSON_IsString(item)) CHECK_STR("0e7a3d2c-6f5b-41ed-9b7d-0a1b2c3d4e5f", item->valuestring);
        item = cJSON_GetObjectItemCaseSensitive(json, "recoveryTime");
        CHECK(cJSON_IsString(item));
        if (cJSON_IsString(item)) CHECK_STR("2026-01-01T00:00:00Z", item->valuestring);
        /* at least one of the FQDN and the IP end points: the end points are there, and no empty FQDN */
        CHECK(cJSON_GetObjectItemCaseSensitive(json, "pcfFqdn") == NULL);
        item = cJSON_GetObjectItemCaseSensitive(json, "pcfIpEndPoints");
        CHECK(cJSON_IsArray(item));
        endpoint = cJSON_IsArray(item) ? cJSON_GetArrayItem(item, 0) : NULL;
        CHECK(endpoint != NULL);
        if (endpoint) {
            const cJSON *v4 = cJSON_GetObjectItemCaseSensitive(endpoint, "ipv4Address");
            const cJSON *port = cJSON_GetObjectItemCaseSensitive(endpoint, "port");

            CHECK(cJSON_IsString(v4));
            if (cJSON_IsString(v4)) CHECK_STR("192.0.2.7", v4->valuestring);
            CHECK(cJSON_IsNumber(port));
            if (cJSON_IsNumber(port)) CHECK_INT(7777, (int)port->valuedouble);
        }
        cJSON_Delete(json);
    }
    OpenAPI_pcf_mbs_binding_free(binding);
}

/*
 * TS 29.521 V19.7.0 clause 4.2.2.4: “2. Upon successful processing of the received HTTP POST request, the BSF shall check if there is an existing MBS Session Binding information with the same "mbsSessionId" attribute value. If it is the case, the the BSF shall reject the request with an HTTP "403 Forbidden" status code with the response body containing the MbsExtProblemDetails data structure that shall include the FQDN of the existing PCF within the "pcfFqdn" attribute or the description of the IP endpoints of the existing PCF within the "pcfIpEndPoints" attribute of the MbsBindingResp data structure, and the "cause" attribute of the ProblemDetails data structure set to "EXISTING_BINDING_INFO_FOUND".” (case f92d3f91105c)
 * TS 29.537 V19.4.0 Table 6.1.3.2.3.1-3: “n/a | | | 308 Permanent Redirect | Permanent Redirection. Another PCF already serves the MBS Session.” (case 0f428e760482)
 * TS 29.537 V19.4.0 Table 6.1.3.2.3.1-5: “Location | string | M | 1 | Contains the URI (i.e. "apiRoot") of the PCF currently handling the MBS Session and towards which the request is redirected.” (case cb82a00bb674)
 */
static void test_binding_api_root_cb82a00bb674(void)
{
    cJSON *existing;
    char *root;

    /* the FQDN of the existing PCF */
    existing = json_or_die("{\"pcfFqdn\":\"pcf.example.org\",\"pcfIpEndPoints\":[{\"ipv4Address\":\"192.0.2.7\",\"port\":7777}]}");
    root = pcf_mbs_binding_api_root("https", existing);
    CHECK(root != NULL);
    if (root) CHECK_STR("https://pcf.example.org", root);
    ogs_free(root);
    cJSON_Delete(existing);

    /* or the IP end points of it: IPv4 with a port, IPv6 within brackets, no port */
    existing = json_or_die("{\"pcfIpEndPoints\":[{\"ipv4Address\":\"192.0.2.7\",\"port\":7777}]}");
    root = pcf_mbs_binding_api_root("http", existing);
    CHECK(root != NULL);
    if (root) CHECK_STR("http://192.0.2.7:7777", root);
    ogs_free(root);
    cJSON_Delete(existing);

    existing = json_or_die("{\"pcfIpEndPoints\":[{\"ipv6Address\":\"2001:db8::7\"}]}");
    root = pcf_mbs_binding_api_root("http", existing);
    CHECK(root != NULL);
    if (root) CHECK_STR("http://[2001:db8::7]", root);
    ogs_free(root);
    cJSON_Delete(existing);

    /* nothing to redirect to */
    existing = json_or_die("{\"cause\":\"EXISTING_BINDING_INFO_FOUND\"}");
    CHECK(pcf_mbs_binding_api_root("http", existing) == NULL);
    cJSON_Delete(existing);
    CHECK(pcf_mbs_binding_api_root("http", NULL) == NULL);
}

/*
 * TS 29.537 V19.4.0 clause 5.2.2.2.2: “- if MBS Service Information is present within the "mbsServInfo" attribute, the MBS session is an instance of a location-dependent MBS service, and if the "AreaSessPolicy" feature is supported, the Area Session Policy ID is present within the "areaSessPolId" attribute, and the PCF is not already serving this location-dependent MBS service (i.e., there is no MBS Policy Association at the PCF for the MBS Session ID provided within "mbsSessionId" attribute), or if the MBS Service Information is not present, the PCF may interact with the BSF by invoking the Nbsf_Management_Register service operation, as specified in clause 4.2.2.4 of 3GPP TS 29.521 [21], to check whether there is already a PCF serving the MBS Session, and if it is not the case, register itself as the PCF serving the MBS session;” (case 04a06df64cb2)
 * TS 29.537 V19.4.0 clause 5.2.2.2.2: “NOTE 1: Interacting with the BSF is not necessary in a deployment with a single PCF.” (case 04a06df64cb2)
 */
static void test_bsf_check_wanted_04a06df64cb2(void)
{
    OpenAPI_mbs_policy_ctxt_data_t *plain = policy_ctxt("{\"mbsSessionId\":" SSM "}");
    OpenAPI_mbs_policy_ctxt_data_t *info = policy_ctxt("{\"mbsSessionId\":" SSM "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}");
    OpenAPI_mbs_policy_ctxt_data_t *area = policy_ctxt("{\"mbsSessionId\":" SSM ",\"areaSessPolId\":7,"
            SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}");
    const uint64_t with = PCF_MBS_FEATURE_AREA_SESS_POLICY;

    /* no service information: the BSF is asked, unless the PCF serves the session or holds the binding already */
    CHECK(pcf_mbs_bsf_check_wanted(plain, 0, false, false));
    CHECK(pcf_mbs_bsf_check_wanted(plain, with, false, false));
    CHECK(!pcf_mbs_bsf_check_wanted(plain, with, true, false));
    CHECK(!pcf_mbs_bsf_check_wanted(plain, with, false, true));

    /* service information of a session that is not an instance of a location-dependent service: no check */
    CHECK(!pcf_mbs_bsf_check_wanted(info, with, false, false));

    /* an instance of a location-dependent service (the Area Session Policy ID, the feature) not served yet: the check */
    CHECK(pcf_mbs_bsf_check_wanted(area, with, false, false));
    CHECK(!pcf_mbs_bsf_check_wanted(area, 0, false, false));
    CHECK(!pcf_mbs_bsf_check_wanted(area, with, true, false));
    CHECK(!pcf_mbs_bsf_check_wanted(area, with, false, true));

    OpenAPI_mbs_policy_ctxt_data_free(plain);
    OpenAPI_mbs_policy_ctxt_data_free(info);
    OpenAPI_mbs_policy_ctxt_data_free(area);
}

/*
 * TS 29.537 V19.4.0 clause 5.2.2.2.2: “NOTE 3: The PCF also deregisters at the BSF from being the PCF serving the MBS Session using the procedure defined in clause 4.2.3.4 of 3GPP TS 29.521 [21], if the PCF created such MBS Session binding as defined above in this clause. Interacting with the BSF to deregister from being the PCF serving the MBS Session is not necessary in a deployment with a single PCF.” (case c9701621f0e7)
 * TS 29.537 V19.4.0 clause 5.2.2.2.2: “NOTE 4: For a location-dependent MBS service, the PCF deregisters at the BSF from being the PCF serving the MBS Session as indicated in NOTE 3 above only if it is the last MBS Policy Association associated to the location-dependent MBS service (i.e., associated to the corresponding MBS Session ID).” (case c9701621f0e7)
 */
static void test_session_in_use_c9701621f0e7(void)
{
    OpenAPI_mbs_session_id_t *id = session_id(SSM);
    OpenAPI_mbs_session_id_t *other = session_id(TMGI);
    char *base = pcf_mbs_session_key(id, false, 0);
    char *other_base = pcf_mbs_session_key(other, false, 0);
    pcf_mbs_answer_t answer;
    OpenAPI_mbs_policy_ctxt_data_t *first = policy_ctxt("{\"mbsSessionId\":" SSM ",\"areaSessPolId\":7,\"suppFeat\":\"1\"}");
    OpenAPI_mbs_policy_ctxt_data_t *second = policy_ctxt("{\"mbsSessionId\":" SSM ",\"areaSessPolId\":8,\"suppFeat\":\"1\"}");
    OpenAPI_mbs_app_session_ctxt_t *ctx = app_ctxt("{\"mbsSessionId\":" SSM "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}");
    char *first_id = NULL, *second_id = NULL, *ctx_id = NULL;

    CHECK(base != NULL);
    CHECK(other_base != NULL);
    CHECK(!pcf_mbs_session_in_use(base));

    memset(&answer, 0, sizeof(answer));
    pcf_mbs_policy_create(first, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    if (answer.policy) first_id = ogs_strdup(answer.policy->id);
    pcf_mbs_answer_clear(&answer);
    memset(&answer, 0, sizeof(answer));
    pcf_mbs_policy_create(second, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    if (answer.policy) second_id = ogs_strdup(answer.policy->id);
    pcf_mbs_answer_clear(&answer);

    /* the associations of the instances of the location-dependent service are those of the one MBS Session ID */
    CHECK(pcf_mbs_session_in_use(base));
    CHECK(!pcf_mbs_session_in_use(other_base));

    if (first_id) {
        memset(&answer, 0, sizeof(answer));
        pcf_mbs_policy_delete(first_id, &answer);
        pcf_mbs_answer_clear(&answer);
    }
    CHECK(pcf_mbs_session_in_use(base));

    /* an MBS Application Session Context of the session also keeps it in use */
    memset(&answer, 0, sizeof(answer));
    pcf_mbs_appctx_create(ctx, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    if (answer.appctx) ctx_id = ogs_strdup(answer.appctx->id);
    pcf_mbs_answer_clear(&answer);

    if (second_id) {
        memset(&answer, 0, sizeof(answer));
        pcf_mbs_policy_delete(second_id, &answer);
        pcf_mbs_answer_clear(&answer);
    }
    CHECK(pcf_mbs_session_in_use(base));
    if (ctx_id) {
        memset(&answer, 0, sizeof(answer));
        pcf_mbs_appctx_delete(ctx_id, &answer);
        pcf_mbs_answer_clear(&answer);
    }
    CHECK(!pcf_mbs_session_in_use(base));

    ogs_free(first_id);
    ogs_free(second_id);
    ogs_free(ctx_id);
    ogs_free(base);
    ogs_free(other_base);
    OpenAPI_mbs_policy_ctxt_data_free(first);
    OpenAPI_mbs_policy_ctxt_data_free(second);
    OpenAPI_mbs_app_session_ctxt_free(ctx);
    OpenAPI_mbs_session_id_free(id);
    OpenAPI_mbs_session_id_free(other);
}

#define BSF_BINDING_URI "http://bsf1.example:7777/nbsf-management/v1/pcf-mbs-bindings/0001"
#define BSF_BINDING_URI_OTHER "http://bsf2.example:7777/nbsf-management/v1/pcf-mbs-bindings/0002"

static pcf_mbs_bsf_delete_action_e bsf_delete(int status, const char *location, const char *retry_after, const char *body,
        int redirects, int retries, char **target, int *delay)
{
    return pcf_mbs_bsf_delete_decide(status, BSF_BINDING_URI, location, retry_after, body, body ? strlen(body) : 0, redirects,
            retries, target, delay);
}

/*
 * TS 29.521 V19.7.0 clause 5.3.10.3.2: “Successful case: The "Individual PCF for an MBS Session Binding" resource is successfully deleted.” (case bf918dd204e5)
 * TS 29.500 V19.7.1 clause 5.2.7.1: “This means that all 3GPP NFs shall support the processing of the specific HTTP status code for the specific HTTP method, when received in a HTTP response message.” (case bf918dd204e5)
 */
static void test_bsf_delete_answers_bf918dd204e5(void)
{
    static const int refused[] = { 400, 401, 403, 500, 501, 502, 504 };
    char *target = NULL;
    int delay = -1;
    size_t i;

    /* 204: the binding is gone. 404: the BSF has none, so nothing is left to remove */
    CHECK_INT(PCF_MBS_BSF_DELETE_DONE, bsf_delete(204, NULL, NULL, NULL, 0, 0, &target, &delay));
    CHECK_INT(PCF_MBS_BSF_DELETE_DONE, bsf_delete(404, NULL, NULL, "{\"status\":404,\"cause\":\"BINDING_NOT_FOUND\"}", 0, 0, &target, &delay));
    CHECK(target == NULL);

    /* the other mandatory codes of the DELETE are not a success and are not asked again */
    for (i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {
        CHECK_INT(PCF_MBS_BSF_DELETE_FAILED, bsf_delete(refused[i], NULL, NULL, "{\"status\":500,\"cause\":\"SYSTEM_FAILURE\"}", 0, 0, &target, &delay));
        CHECK(target == NULL);
    }
}

/*
 * TS 29.521 V19.7.0 clause 5.3.10.3.2: “Contains an alternative URI of the resource located in an alternative BSF (service) instance towards which the request is redirected.” (case bf918dd204e5)
 * TS 29.500 V19.7.1 clause 6.10.9.1: “The HTTP client should then send the HTTP request towards the new target NF service instance using the same or a different SCP.” (case bf918dd204e5)
 */
static void test_bsf_delete_redirect_bf918dd204e5(void)
{
    char *target = NULL;
    int delay = -1;
    int status;

    /* 307 and 308: the DELETE goes to the URI of the Location */
    for (status = 307; status <= 308; status++) {
        target = NULL;
        CHECK_INT(PCF_MBS_BSF_DELETE_REDIRECT, bsf_delete(status, BSF_BINDING_URI_OTHER, NULL, NULL, 0, 0, &target, &delay));
        CHECK(target != NULL);
        if (target) CHECK_STR(BSF_BINDING_URI_OTHER, target);
        ogs_free(target);
    }
    /* a Location that is a path goes on the origin of the URI that was asked */
    target = NULL;
    CHECK_INT(PCF_MBS_BSF_DELETE_REDIRECT, bsf_delete(307, "/nbsf-management/v1/pcf-mbs-bindings/0003", NULL, NULL, 1, 0, &target, &delay));
    if (target) CHECK_STR("http://bsf1.example:7777/nbsf-management/v1/pcf-mbs-bindings/0003", target);
    ogs_free(target);

    /* a redirection that gives no URI that can be used, and the one after the last that is followed, leave the binding */
    target = NULL;
    CHECK_INT(PCF_MBS_BSF_DELETE_FAILED, bsf_delete(307, NULL, NULL, NULL, 0, 0, &target, &delay));
    CHECK_INT(PCF_MBS_BSF_DELETE_FAILED, bsf_delete(307, "not a uri", NULL, NULL, 0, 0, &target, &delay));
    CHECK_INT(PCF_MBS_BSF_DELETE_FAILED, bsf_delete(308, BSF_BINDING_URI_OTHER, NULL, NULL, PCF_MBS_BSF_REDIRECT_MAX_HOPS, 0, &target, &delay));
    CHECK(target == NULL);
}

/*
 * TS 29.500 V19.7.1 clause 6.10.9.1: “The HTTP client should then send the HTTP request towards the target NF service instance using the SCP indicated in the 307 or 308 response; when doing so, the HTTP client shall ignore the information received in the Location header field if it receives a 307 Temporary Redirect or 308 Permanent Redirect response with the cause attribute set to "SCP_REDIRECTION" and including a Location header field, and it shall use the apiRoot included in targetScp IE as the apiRoot of the request URI to retransmit the HTTP request message via the alternative SCP.” (case bf918dd204e5)
 */
static void test_bsf_delete_scp_redirect_bf918dd204e5(void)
{
    static const char scp[] = "{\"cause\":\"SCP_REDIRECTION\",\"targetScp\":\"http://scp2.example:8080\"}";
    static const char other[] = "{\"cause\":\"SOMETHING_ELSE\",\"targetScp\":\"http://scp2.example:8080\"}";
    char *target = NULL;
    int delay = -1;

    /* the apiRoot of the SCP and the path of the request; the Location is not used */
    CHECK_INT(PCF_MBS_BSF_DELETE_REDIRECT, bsf_delete(307, "http://ignored.example/x", NULL, scp, 0, 0, &target, &delay));
    CHECK(target != NULL);
    if (target) CHECK_STR("http://scp2.example:8080/nbsf-management/v1/pcf-mbs-bindings/0001", target);
    ogs_free(target);

    /* a RedirectResponse that is not about an SCP leaves the Location in use */
    target = NULL;
    CHECK_INT(PCF_MBS_BSF_DELETE_REDIRECT, bsf_delete(308, BSF_BINDING_URI_OTHER, NULL, other, 0, 0, &target, &delay));
    if (target) CHECK_STR(BSF_BINDING_URI_OTHER, target);
    ogs_free(target);
}

/*
 * TS 29.500 V19.7.1 clause 6.4.2.3: “The HTTP header field "Retry-After" may be added in the response to indicate how long the NF Service Consumer has to wait before making a new request.” (case bf918dd204e5)
 * TS 29.500 V19.7.1 clause 6.4.2.1: “If possible, traffic diversion shall always be preferred to throttling; the result of the throttling is a permanent rejection of the transaction.” (case bf918dd204e5)
 */
static void test_bsf_delete_overload_bf918dd204e5(void)
{
    static const int overloaded[] = { 429, 503 };
    char *target = NULL;
    int delay;
    size_t i;

    for (i = 0; i < sizeof(overloaded) / sizeof(overloaded[0]); i++) {
        /* the wait is the one that the BSF gives, within the longest that the PCF takes */
        delay = -1;
        CHECK_INT(PCF_MBS_BSF_DELETE_RETRY, bsf_delete(overloaded[i], NULL, "7", NULL, 0, 0, &target, &delay));
        CHECK_INT(7, delay);
        delay = -1;
        CHECK_INT(PCF_MBS_BSF_DELETE_RETRY, bsf_delete(overloaded[i], NULL, "100000", NULL, 0, 0, &target, &delay));
        CHECK_INT(PCF_MBS_BSF_RETRY_MAX_SECONDS, delay);
        delay = -1;
        CHECK_INT(PCF_MBS_BSF_DELETE_RETRY, bsf_delete(overloaded[i], NULL, "0", NULL, 0, 1, &target, &delay));
        CHECK_INT(1, delay);
        /* no Retry-After, or one that is not a number of seconds (an HTTP date): the wait of the PCF */
        delay = -1;
        CHECK_INT(PCF_MBS_BSF_DELETE_RETRY, bsf_delete(overloaded[i], NULL, NULL, NULL, 0, 0, &target, &delay));
        CHECK_INT(PCF_MBS_BSF_RETRY_DEFAULT_SECONDS, delay);
        delay = -1;
        CHECK_INT(PCF_MBS_BSF_DELETE_RETRY, bsf_delete(overloaded[i], NULL, "Wed, 21 Oct 2026 07:28:00 GMT", NULL, 0, 0, &target, &delay));
        CHECK_INT(PCF_MBS_BSF_RETRY_DEFAULT_SECONDS, delay);
        /* after the last time that it is sent again the BSF is not asked any more */
        CHECK_INT(PCF_MBS_BSF_DELETE_FAILED, bsf_delete(overloaded[i], NULL, "7", NULL, 0, PCF_MBS_BSF_RETRY_MAX, &target, &delay));
    }
    CHECK(target == NULL);
}

int main(void)
{
    char dir[] = "/tmp/pcf-mbs-sbi-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "pcf-mbs-sbi", "-c", path, NULL };

    if (!mkdtemp(dir)) return 2;
    snprintf(path, sizeof(path), "%s/pcf.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return 2;
    fputs("logger:\n  level: error\n", fp);
    fclose(fp);
    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot initialise the application\n");
        return 2;
    }
    unlink(path);
    rmdir(dir);

    pcf_mbs_policy_init();
    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_ERROR);
    ogs_sbi_message_init(32, 32);

    test_binding_wire_fb4365d0bccc();
    test_binding_api_root_cb82a00bb674();
    test_bsf_check_wanted_04a06df64cb2();
    test_session_in_use_c9701621f0e7();
    test_bsf_delete_answers_bf918dd204e5();
    test_bsf_delete_redirect_bf918dd204e5();
    test_bsf_delete_scp_redirect_bf918dd204e5();
    test_bsf_delete_overload_bf918dd204e5();

    ogs_sbi_message_final();
    pcf_mbs_policy_final();
    printf("pcf-mbs-sbi: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
