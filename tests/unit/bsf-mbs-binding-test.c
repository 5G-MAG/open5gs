/*
 * Unit tests of the PCF for an MBS Session bindings of the Nbsf_Management service of the BSF (src/bsf/mbs-binding.c and
 * the message handling of lib/sbi): the operations of TS 29.521 clauses 4.2.2.4 to 4.2.5.4 and the resources of clauses
 * 5.3.9 and 5.3.10. They need no peer.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test bsf-mbs-binding`. A test carries the
 * board case id of the sentence it checks in its name.
 */

#include <unistd.h>
#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "mbs-binding.h"
#include "nbsf-mbs-handler.h"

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

#define PLMN "\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}"
#define TMGI(service) "{\"tmgi\":{\"mbsServiceId\":\"" service "\"," PLMN "}}"
#define TMGI_NID(service, nid) "{\"tmgi\":{\"mbsServiceId\":\"" service "\"," PLMN "},\"nid\":\"" nid "\"}"
#define SSM "{\"ssm\":{\"sourceIpAddr\":{\"ipv4Addr\":\"10.0.0.1\"},\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.1\"}}}"
#define ENDPOINT "{\"ipv4Address\":\"10.1.1.1\",\"transport\":\"TCP\",\"port\":7777}"
#define PCF_ID "8f2b7b88-1111-4aaa-bbbb-000000000001"

static cJSON *json_or_die(const char *json)
{
    cJSON *item = cJSON_Parse(json);

    if (!item) {
        fprintf(stderr, "bad test JSON: %s\n", json);
        exit(2);
    }
    return item;
}

static OpenAPI_pcf_mbs_binding_t *binding(const char *json)
{
    cJSON *item = json_or_die(json);
    OpenAPI_pcf_mbs_binding_t *data = OpenAPI_pcf_mbs_binding_parseFromJSON(item);

    cJSON_Delete(item);
    if (!data) {
        fprintf(stderr, "test JSON is not a PcfMbsBinding: %s\n", json);
        exit(2);
    }
    return data;
}

static OpenAPI_pcf_mbs_binding_patch_t *patch(const char *json)
{
    cJSON *item = json_or_die(json);
    OpenAPI_pcf_mbs_binding_patch_t *data = OpenAPI_pcf_mbs_binding_patch_parseFromJSON(item);

    cJSON_Delete(item);
    if (!data) {
        fprintf(stderr, "test JSON is not a PcfMbsBindingPatch: %s\n", json);
        exit(2);
    }
    return data;
}

/* Registers the binding of the JSON and returns its bindingId (NULL when the BSF refuses); the answer stays in *answer */
static char *register_json(const char *json, bsf_mbs_answer_t *answer)
{
    OpenAPI_pcf_mbs_binding_t *req = binding(json);
    char *id = NULL;

    bsf_mbs_binding_register(req, answer);
    OpenAPI_pcf_mbs_binding_free(req);
    if (answer->binding) id = ogs_strdup(answer->binding->id);
    return id;
}

static OpenAPI_pcf_mbs_binding_t *first(bsf_mbs_answer_t *answer)
{
    if (!answer->list || answer->list->count < 1) return NULL;
    return answer->list->first->data;
}

/*
 * TS 29.521 V19.7.0 clause 4.2.2.4: “If there is not existing MBS Session Binding information for the provided "mbsSessionId" attribute, the BSF shall create a new "Individual PCF for an MBS Session Binding" resource to store the requested PCF for an MBS Session binding.” (case 8528d009f34d)
 * TS 29.521 V19.7.0 clause 4.2.2.4: “The BSF shall then respond to the NF service consumer with an HTTP "201 Created" status code including an HTTP Location header field containing the URI of the created "Individual PCF for an MBS Session Binding" resource, and the response body containing a representation of the created resource within the PcfMbsBinding data structure.” (case 5bb1f00f716b)
 * TS 29.521 V19.7.0 clause 4.2.2.4: “The BSF shall then respond to the NF service consumer with an HTTP "201 Created" status code including an HTTP Location header field containing the URI of the created "Individual PCF for an MBS Session Binding" resource, and the response body containing a representation of the created resource within the PcfMbsBinding data structure.” (case d0b0cdd58822)
 * TS 29.521 V19.7.0 clause 5.6.2.15: “This attribute may be present only in the HTTP POST request.”
 * TS 29.521 V19.7.0 clause 5.6.2.15: “It shall be present in the HTTP POST response, if it is included in the corresponding HTTP POST request”
 * The 201 answer carries the binding with the identifier of the Individual PCF for an MBS Session Binding in its Location; the
 * recovery timestamp is not answered, and the features that both sides support are.
 */
static void test_register_201_representation_5bb1f00f716b(void)
{
    bsf_mbs_answer_t answer;
    OpenAPI_pcf_mbs_binding_t *data;
    char *id;

    id = register_json("{\"mbsSessionId\":" TMGI("000002") ",\"pcfFqdn\":\"pcf.example\",\"pcfIpEndPoints\":[" ENDPOINT "],"
            "\"pcfId\":\"" PCF_ID "\",\"bindLevel\":\"NF_INSTANCE\",\"recoveryTime\":\"2026-01-01T00:00:00Z\","
            "\"suppFeat\":\"3\"}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    CHECK(answer.cause == NULL);
    CHECK(id != NULL);
    CHECK(id && bsf_mbs_binding_find(id) == answer.binding);
    data = answer.data;
    CHECK(data != NULL);
    if (data) {
        CHECK(data->mbs_session_id && data->mbs_session_id->tmgi);
        CHECK_STR("000002", data->mbs_session_id->tmgi->mbs_service_id);
        CHECK_STR("pcf.example", data->pcf_fqdn);
        CHECK(data->pcf_ip_end_points && data->pcf_ip_end_points->count == 1);
        CHECK_STR(PCF_ID, data->pcf_id);
        CHECK_INT(OpenAPI_binding_level_NF_INSTANCE, data->bind_level);
        CHECK(data->recovery_time == NULL);
        CHECK_STR("0", data->supp_feat);        /* the BSF supports no optional feature of its own for the MBS bindings */
    }
    bsf_mbs_answer_clear(&answer);
    if (id) ogs_free(id);

    /* without the features in the request, the answer has none */
    id = register_json("{\"mbsSessionId\":" TMGI("000003") ",\"pcfFqdn\":\"pcf.example\"}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    CHECK(answer.data && answer.data->supp_feat == NULL);
    bsf_mbs_answer_clear(&answer);
    if (id) ogs_free(id);
}

/*
 * TS 29.521 V19.7.0 clause 4.2.2.4: “- at least one of:- the FQDN of the PCF handling the MBS Session, if available, within the "pcfFqdn" attribute; and” (case a1d5aa986695)
 * TS 29.521 V19.7.0 clause 4.2.2.4: “- the IP end point(s) of the PCF handling the MBS Session, if available, within the "pcfIpEndPoints" attribute;” (case 75aa0068214d)
 * TS 29.521 V19.7.0 clause 5.6.2.15: “NOTE: At least one of the "pcfFqdn" attribute or the "pcfIpEndPoints" attribute shall be present.” (case a1d5aa986695)
 * TS 29.521 V19.7.0 clause 5.6.2.15: “Contains the identifier of the MBS Session to which the MBS Session binding is related.” (case 17774739eb52)
 * A registration with an address of the PCF (the FQDN, the IP end points, or both) is accepted; one without is a conditional
 * IE that is mandatory required and missing, and one without a usable MBS Session ID has an incorrect mandatory IE.
 */
static void test_register_needs_session_and_address_a1d5aa986695(void)
{
    bsf_mbs_answer_t answer;
    char *id;

    id = register_json("{\"mbsSessionId\":" TMGI("000010") ",\"pcfFqdn\":\"pcf.example\"}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    bsf_mbs_answer_clear(&answer);
    if (id) ogs_free(id);

    id = register_json("{\"mbsSessionId\":" TMGI("000011") ",\"pcfIpEndPoints\":[" ENDPOINT "]}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    bsf_mbs_answer_clear(&answer);
    if (id) ogs_free(id);

    id = register_json("{\"mbsSessionId\":" TMGI("000012") ",\"pcfId\":\"" PCF_ID "\"}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, answer.status);
    CHECK_STR("MANDATORY_IE_MISSING", answer.cause);
    CHECK(id == NULL);
    bsf_mbs_answer_clear(&answer);

    /* the session of the rejected registration is not bound */
    bsf_mbs_binding_discover("{\"tmgi\":{\"mbsServiceId\":\"000012\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}", NULL, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.list && answer.list->count == 0);
    bsf_mbs_answer_clear(&answer);

    /* an MBS Session ID names a TMGI or an SSM address, nothing else */
    id = register_json("{\"mbsSessionId\":{\"nid\":\"000000000001\"},\"pcfFqdn\":\"pcf.example\"}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, answer.status);
    CHECK_STR("MANDATORY_IE_INCORRECT", answer.cause);
    CHECK(id == NULL);
    bsf_mbs_answer_clear(&answer);
}

/*
 * TS 29.521 V19.7.0 clause 4.2.2.4: “Upon successful processing of the received HTTP POST request, the BSF shall check if there is an existing MBS Session Binding information with the same "mbsSessionId" attribute value.” (case 776485a24374)
 * TS 29.521 V19.7.0 clause 4.2.2.4: “If it is the case, the the BSF shall reject the request with an HTTP "403 Forbidden" status code with the response body containing the MbsExtProblemDetails data structure that shall include the FQDN of the existing PCF within the "pcfFqdn" attribute or the description of the IP endpoints of the existing PCF within the "pcfIpEndPoints" attribute of the MbsBindingResp data structure, and the "cause" attribute of the ProblemDetails data structure set to "EXISTING_BINDING_INFO_FOUND".” (case f92d3f91105c)
 * TS 29.521 V19.7.0 clause 5.7.3: “Indicates that the BSF found an existing PCF binding information for the indicated combination or for the applicable MBS Session.” (case f92d3f91105c)
 * The second registration of the same MBS Session ID (a TMGI, an SSM address, or a TMGI with the same NID) is refused with
 * the PCF of the existing binding, and the existing binding is unchanged; another NID is another value.
 */
static void test_register_existing_403_f92d3f91105c(void)
{
    bsf_mbs_answer_t answer, other;
    char *id, *id2;
    cJSON *member;

    id = register_json("{\"mbsSessionId\":" TMGI("000020") ",\"pcfFqdn\":\"first.example\",\"pcfIpEndPoints\":[" ENDPOINT "]}",
            &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    bsf_mbs_answer_clear(&answer);

    id2 = register_json("{\"mbsSessionId\":" TMGI("000020") ",\"pcfFqdn\":\"second.example\"}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, answer.status);
    CHECK_STR("EXISTING_BINDING_INFO_FOUND", answer.cause);
    CHECK(answer.binding != NULL);
    CHECK(answer.data == NULL);
    CHECK(answer.existing != NULL);
    if (answer.existing) {
        member = cJSON_GetObjectItemCaseSensitive(answer.existing, "pcfFqdn");
        CHECK(member && cJSON_IsString(member) && !strcmp(member->valuestring, "first.example"));
        member = cJSON_GetObjectItemCaseSensitive(answer.existing, "pcfIpEndPoints");
        CHECK(member && cJSON_IsArray(member) && cJSON_GetArraySize(member) == 1);
    }
    /* the binding that the 403 names is the first one, and it is the one that stays */
    CHECK(id && answer.binding && !strcmp(answer.binding->id, id));
    CHECK_STR("first.example", answer.binding ? answer.binding->binding->pcf_fqdn : NULL);
    bsf_mbs_answer_clear(&answer);
    if (id2) ogs_free(id2);

    /* an SSM address is a value of its own, and so is a TMGI with another NID */
    id2 = register_json("{\"mbsSessionId\":" SSM ",\"pcfFqdn\":\"ssm.example\"}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    bsf_mbs_answer_clear(&answer);
    if (id2) ogs_free(id2);
    id2 = register_json("{\"mbsSessionId\":" SSM ",\"pcfFqdn\":\"ssm2.example\"}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, answer.status);
    bsf_mbs_answer_clear(&answer);
    if (id2) ogs_free(id2);

    id2 = register_json("{\"mbsSessionId\":" TMGI_NID("000021", "000000000001") ",\"pcfFqdn\":\"nid1.example\"}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    bsf_mbs_answer_clear(&answer);
    if (id2) ogs_free(id2);
    id2 = register_json("{\"mbsSessionId\":" TMGI_NID("000021", "000000000002") ",\"pcfFqdn\":\"nid2.example\"}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    bsf_mbs_answer_clear(&answer);
    if (id2) ogs_free(id2);
    id2 = register_json("{\"mbsSessionId\":" TMGI_NID("000021", "000000000002") ",\"pcfFqdn\":\"nid2b.example\"}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, answer.status);
    bsf_mbs_answer_clear(&answer);
    if (id2) ogs_free(id2);

    /* the existing binding is still the first one */
    bsf_mbs_binding_discover(TMGI("000020"), NULL, &other);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, other.status);
    CHECK(first(&other) != NULL);
    if (first(&other)) CHECK_STR("first.example", first(&other)->pcf_fqdn);
    bsf_mbs_answer_clear(&other);
    if (id) ogs_free(id);
}

#define PCF_A "\"pcfFqdn\":\"pcf-a.example.com\",\"pcfId\":\"8f2b7b88-1111-4aaa-bbbb-00000000000a\""
#define PCF_B "\"pcfFqdn\":\"pcf-b.example.com\",\"pcfId\":\"8f2b7b88-1111-4aaa-bbbb-00000000000b\""

/* The bindings that the BSF holds for the MBS session of the JSON: how many */
static int bindings_of(const char *session)
{
    bsf_mbs_answer_t answer;
    int count;

    bsf_mbs_binding_discover(session, NULL, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    count = answer.list ? answer.list->count : 0;
    bsf_mbs_answer_clear(&answer);
    return count;
}

/*
 * TS 23.527 V19.5.0 clause 6.4.2: what a PCF registered before it restarted is lost: the registration of a PCF with a newer
 * recovery timestamp removes the bindings that the PCF had registered with an older one, and those of the other PCFs stay.
 * A binding that is changed to another PCF is not one that the first PCF had.
 */
static void test_pcf_restart(void)
{
    bsf_mbs_answer_t answer;
    char *c, *d, *e, *again, *last;

    c = register_json("{\"mbsSessionId\":" TMGI("00000c") "," PCF_A ",\"recoveryTime\":\"2026-01-01T10:00:00Z\"}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    bsf_mbs_answer_clear(&answer);
    d = register_json("{\"mbsSessionId\":" TMGI("00000d") "," PCF_A ",\"recoveryTime\":\"2026-01-01T10:00:00Z\"}", &answer);
    bsf_mbs_answer_clear(&answer);
    e = register_json("{\"mbsSessionId\":" TMGI("00000e") "," PCF_B ",\"recoveryTime\":\"2026-01-01T10:00:00Z\"}", &answer);
    bsf_mbs_answer_clear(&answer);

    /* the same recovery timestamp is the PCF that did not restart */
    again = register_json("{\"mbsSessionId\":" TMGI("00000c") "," PCF_A ",\"recoveryTime\":\"2026-01-01T10:00:00Z\"}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, answer.status);
    CHECK_STR("EXISTING_BINDING_INFO_FOUND", answer.cause);
    bsf_mbs_answer_clear(&answer);
    if (again) ogs_free(again);

    /* a newer one is the PCF that restarted */
    again = register_json("{\"mbsSessionId\":" TMGI("00000c") "," PCF_A ",\"recoveryTime\":\"2026-01-01T11:00:00Z\"}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    bsf_mbs_answer_clear(&answer);
    CHECK_INT(0, bindings_of(TMGI("00000d")));
    CHECK_INT(1, bindings_of(TMGI("00000c")));
    CHECK_INT(1, bindings_of(TMGI("00000e")));

    /* a binding that goes to another PCF is not one that this PCF had before it restarted */
    {
        OpenAPI_pcf_mbs_binding_patch_t *request = patch("{\"pcfId\":\"8f2b7b88-1111-4aaa-bbbb-00000000000d\"}");

        bsf_mbs_binding_update(e, request, &answer);
        CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
        bsf_mbs_answer_clear(&answer);
        OpenAPI_pcf_mbs_binding_patch_free(request);
    }
    last = register_json("{\"mbsSessionId\":" TMGI("00000f") ",\"pcfFqdn\":\"d.example.com\",\"pcfId\":"
            "\"8f2b7b88-1111-4aaa-bbbb-00000000000d\",\"recoveryTime\":\"2026-01-01T12:00:00Z\"}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    bsf_mbs_answer_clear(&answer);
    CHECK_INT(1, bindings_of(TMGI("00000e")));

    bsf_mbs_binding_deregister(last, &answer);
    bsf_mbs_answer_clear(&answer);
    bsf_mbs_binding_deregister(again, &answer);
    bsf_mbs_answer_clear(&answer);
    bsf_mbs_binding_deregister(e, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NO_CONTENT, answer.status);
    bsf_mbs_answer_clear(&answer);
    if (c) ogs_free(c);
    if (d) ogs_free(d);
    if (e) ogs_free(e);
    if (again) ogs_free(again);
    if (last) ogs_free(last);
}

/*
 * TS 29.521 V19.7.0 clause 4.2.4.4: “Upon reception of the HTTP GET request with: "{apiRoot}/nbsf-management/<apiVersion>/pcf-mbs-bindings" as Resource URI, the BSF shall search the corresponding binding information.” (case 768c13d35d9f)
 * TS 29.521 V19.7.0 clause 4.2.4.4: “- if the HTTP GET request from the NF service consumer is accepted and a corresponding "Individual PCF for an MBS Session Binding" resource matching the provided query parameters exists, the BSF shall respond with an HTTP "200 OK" response” (case 1a25547aec22)
 * TS 29.521 V19.7.0 clause 4.2.4.4: “- if there is no PCF binding information for an MBS Session matching the received query parameters, the BSF shall respond with an HTTP "200 OK" response with an empty array (i.e. "[ ]" in JSON).” (case 419a1da9573a)
 * TS 29.521 V19.7.0 clause 5.3.9.3.2: “NOTE 2: In this release of the specification, only a single element shall be provided within the array.” (case a0c42b99cd40)
 * TS 29.521 V19.7.0 clause 5.6.2.15: “or in the HTTP GET response, if the "supp-feat" query parameter is included”
 * A discovery of a bound session answers an array of the one binding, with the features that both sides support when the
 * query offers some; one of an unbound session answers 200 with an empty array.
 */
static void test_discover_200_array_1a25547aec22(void)
{
    bsf_mbs_answer_t answer;
    char *id;

    id = register_json("{\"mbsSessionId\":" TMGI("000030") ",\"pcfFqdn\":\"pcf.example\",\"pcfId\":\"" PCF_ID "\","
            "\"recoveryTime\":\"2026-01-01T00:00:00Z\"}", &answer);
    bsf_mbs_answer_clear(&answer);

    bsf_mbs_binding_discover(TMGI("000030"), NULL, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.cause == NULL);
    CHECK(answer.list && answer.list->count == 1);
    if (first(&answer)) {
        CHECK_STR("pcf.example", first(&answer)->pcf_fqdn);
        CHECK_STR(PCF_ID, first(&answer)->pcf_id);
        CHECK(first(&answer)->recovery_time == NULL);
        CHECK(first(&answer)->supp_feat == NULL);
    }
    bsf_mbs_answer_clear(&answer);

    bsf_mbs_binding_discover(TMGI("000030"), "1", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(first(&answer) != NULL);
    if (first(&answer)) CHECK_STR("0", first(&answer)->supp_feat);
    bsf_mbs_answer_clear(&answer);

    bsf_mbs_binding_discover(TMGI("000031"), NULL, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.cause == NULL);
    CHECK(answer.list != NULL);
    CHECK(answer.list && answer.list->count == 0);
    CHECK(answer.binding == NULL);
    bsf_mbs_answer_clear(&answer);
    if (id) ogs_free(id);
}

/*
 * TS 29.521 V19.7.0 clause 4.2.4.4: “If an invalid combination of query parameters (i.e. a combination without MBS Session Id) is contained in the request URI, the BSF shall respond with an HTTP "400 Bad Request" error code containing "MANDATORY_QUERY_PARAM_MISSING" as application error within the ProblemDetails IE.” (case f934c5515038)
 * TS 29.521 V19.7.0 clause 5.3.9.3.2: “Contains the identifier of the MBS Session to which the requested MBS Session binding is related.”
 */
static void test_discover_without_session_f934c5515038(void)
{
    bsf_mbs_answer_t answer;

    bsf_mbs_binding_discover(NULL, NULL, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, answer.status);
    CHECK_STR("MANDATORY_QUERY_PARAM_MISSING", answer.cause);
    CHECK(answer.list == NULL);
    bsf_mbs_answer_clear(&answer);

    /* only with the offered features, still no MBS Session ID */
    bsf_mbs_binding_discover(NULL, "1", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, answer.status);
    CHECK_STR("MANDATORY_QUERY_PARAM_MISSING", answer.cause);
    bsf_mbs_answer_clear(&answer);

    /* a value that is no MbsSessionId is incorrect, not missing */
    bsf_mbs_binding_discover("not json", NULL, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, answer.status);
    CHECK_STR("MANDATORY_QUERY_PARAM_INCORRECT", answer.cause);
    bsf_mbs_answer_clear(&answer);
    bsf_mbs_binding_discover("{\"nid\":\"000000000001\"}", NULL, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, answer.status);
    CHECK_STR("MANDATORY_QUERY_PARAM_INCORRECT", answer.cause);
    bsf_mbs_answer_clear(&answer);
}

/*
 * TS 29.521 V19.7.0 clause 4.2.4.4: “If more than one Individual PCF for an MBS Session Binding resources are found, the BSF shall respond with an HTTP "400 Bad Request" error code containing "MULTIPLE_BINDING_INFO_FOUND" as application error within the ProblemDetails IE.” (case 4d6e6460213e)
 * TS 29.521 V19.7.0 clause 4.2.4.4: “If more than one Individual PCF for an MBS Session Binding resources are found, the BSF shall respond with an HTTP "400 Bad Request" error code containing "MULTIPLE_BINDING_INFO_FOUND" as application error within the ProblemDetails IE.” (case 81e4871c1762)
 * TS 29.521 V19.7.0 clause 5.7.3: “Indicates that the BSF found more than one binding resource so it cannot provide the selected PCF to the consumer.”
 * The same TMGI is bound under two NIDs; a query without the NID finds both, one with a NID finds that one.
 */
static void test_discover_multiple_4d6e6460213e(void)
{
    bsf_mbs_answer_t answer;
    char *a, *b;

    a = register_json("{\"mbsSessionId\":" TMGI_NID("000040", "000000000001") ",\"pcfFqdn\":\"a.example\"}", &answer);
    bsf_mbs_answer_clear(&answer);
    b = register_json("{\"mbsSessionId\":" TMGI_NID("000040", "000000000002") ",\"pcfFqdn\":\"b.example\"}", &answer);
    bsf_mbs_answer_clear(&answer);

    bsf_mbs_binding_discover(TMGI("000040"), NULL, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, answer.status);
    CHECK_STR("MULTIPLE_BINDING_INFO_FOUND", answer.cause);
    CHECK(answer.list == NULL);
    bsf_mbs_answer_clear(&answer);

    bsf_mbs_binding_discover(TMGI_NID("000040", "000000000002"), NULL, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.list && answer.list->count == 1);
    if (first(&answer)) CHECK_STR("b.example", first(&answer)->pcf_fqdn);
    bsf_mbs_answer_clear(&answer);

    bsf_mbs_binding_discover(TMGI_NID("000040", "000000000003"), NULL, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.list && answer.list->count == 0);
    bsf_mbs_answer_clear(&answer);
    if (a) ogs_free(a);
    if (b) ogs_free(b);
}

/*
 * TS 29.521 V19.7.0 clause 4.2.3.4: “2. Upon success, the BSF shall delete the concerned "Individual PCF for an MBS Session Binding" resource and respond to the NF service consumer with an HTTP "204 No Content" status code.” (case c6c035d9124a)
 * TS 29.521 V19.7.0 clause 4.2.3.4: “If the "Individual PCF for an MBS Session Binding" resource does not exist, the BSF shall respond with "404 Not Found" error code.” (case 8b5b0888d236)
 */
static void test_deregister_204_404_c6c035d9124a(void)
{
    bsf_mbs_answer_t answer;
    char *id;

    id = register_json("{\"mbsSessionId\":" TMGI("000050") ",\"pcfFqdn\":\"pcf.example\"}", &answer);
    bsf_mbs_answer_clear(&answer);
    CHECK(id != NULL);
    if (!id) return;

    bsf_mbs_binding_deregister(id, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NO_CONTENT, answer.status);
    CHECK(answer.data == NULL);
    bsf_mbs_answer_clear(&answer);
    CHECK(bsf_mbs_binding_find(id) == NULL);

    bsf_mbs_binding_deregister(id, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, answer.status);
    bsf_mbs_answer_clear(&answer);
    bsf_mbs_binding_deregister("no-such-binding", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, answer.status);
    bsf_mbs_answer_clear(&answer);

    /* the session is free again: it can be bound anew and is no longer discovered */
    bsf_mbs_binding_discover(TMGI("000050"), NULL, &answer);
    CHECK(answer.list && answer.list->count == 0);
    bsf_mbs_answer_clear(&answer);
    ogs_free(id);
    id = register_json("{\"mbsSessionId\":" TMGI("000050") ",\"pcfFqdn\":\"again.example\"}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    bsf_mbs_answer_clear(&answer);
    if (id) ogs_free(id);
}

/*
 * TS 29.521 V19.7.0 clause 4.2.5.4: “2. Upon successful modification of the PCF for an MBS Session binding, the BSF shall respond with either:” (case b46944f74ece)
 * TS 29.521 V19.7.0 clause 4.2.5.4: “- an HTTP "200 OK" status code with the response body containing a representation of the updated "Individual PCF for an MBS Session Binding" resource wihin the PcfMbsBinding data structure; or”
 * TS 29.521 V19.7.0 clause 4.2.5.4: “- an HTTP "204 No Content" status code.”
 * TS 29.521 V19.7.0 clause 5.6.2.16: “Contains the updated FQDN of the PCF handling the MBS Session.”
 * TS 29.521 V19.7.0 clause 5.6.2.16: “Contains the updated IP end points of the PCF handling the MBS Session.”
 * A modification that changes the binding answers 200 with the updated binding, an empty one answers 204, and a binding
 * is never left without an address of the PCF; an unknown binding is 404.
 */
static void test_update_200_204_404_b46944f74ece(void)
{
    bsf_mbs_answer_t answer;
    OpenAPI_pcf_mbs_binding_patch_t *req;
    char *id;

    id = register_json("{\"mbsSessionId\":" TMGI("000060") ",\"pcfFqdn\":\"old.example\",\"pcfIpEndPoints\":[" ENDPOINT "],"
            "\"recoveryTime\":\"2026-01-01T00:00:00Z\"}", &answer);
    bsf_mbs_answer_clear(&answer);
    CHECK(id != NULL);
    if (!id) return;

    req = patch("{\"pcfFqdn\":\"new.example\",\"pcfId\":\"" PCF_ID "\"}");
    bsf_mbs_binding_update(id, req, &answer);
    OpenAPI_pcf_mbs_binding_patch_free(req);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.data != NULL);
    if (answer.data) {
        CHECK_STR("new.example", answer.data->pcf_fqdn);
        CHECK_STR(PCF_ID, answer.data->pcf_id);
        CHECK(answer.data->pcf_ip_end_points && answer.data->pcf_ip_end_points->count == 1);   /* not mentioned: kept */
        CHECK(answer.data->mbs_session_id && answer.data->mbs_session_id->tmgi);
        CHECK(answer.data->recovery_time == NULL);
    }
    bsf_mbs_answer_clear(&answer);

    /* the new end points replace the old ones, and the discovery finds the updated binding */
    req = patch("{\"pcfIpEndPoints\":[{\"ipv4Address\":\"10.2.2.2\",\"transport\":\"TCP\",\"port\":8888},"
            "{\"ipv4Address\":\"10.2.2.3\",\"transport\":\"TCP\",\"port\":8888}]}");
    bsf_mbs_binding_update(id, req, &answer);
    OpenAPI_pcf_mbs_binding_patch_free(req);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.data && answer.data->pcf_ip_end_points && answer.data->pcf_ip_end_points->count == 2);
    bsf_mbs_answer_clear(&answer);
    bsf_mbs_binding_discover(TMGI("000060"), NULL, &answer);
    CHECK(first(&answer) != NULL);
    if (first(&answer)) {
        CHECK_STR("new.example", first(&answer)->pcf_fqdn);
        CHECK(first(&answer)->pcf_ip_end_points && first(&answer)->pcf_ip_end_points->count == 2);
    }
    bsf_mbs_answer_clear(&answer);

    /* nothing to modify */
    req = patch("{}");
    bsf_mbs_binding_update(id, req, &answer);
    OpenAPI_pcf_mbs_binding_patch_free(req);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NO_CONTENT, answer.status);
    CHECK(answer.data == NULL);
    bsf_mbs_answer_clear(&answer);

    /* an empty list of end points would leave the FQDN: it stays valid; with no FQDN left it would leave no address */
    req = patch("{\"pcfIpEndPoints\":[]}");
    bsf_mbs_binding_update(id, req, &answer);
    OpenAPI_pcf_mbs_binding_patch_free(req);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.data && answer.data->pcf_fqdn != NULL);
    bsf_mbs_answer_clear(&answer);
    ogs_free(id);
    id = register_json("{\"mbsSessionId\":" TMGI("000061") ",\"pcfIpEndPoints\":[" ENDPOINT "]}", &answer);
    bsf_mbs_answer_clear(&answer);
    req = patch("{\"pcfIpEndPoints\":[]}");
    bsf_mbs_binding_update(id, req, &answer);
    OpenAPI_pcf_mbs_binding_patch_free(req);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, answer.status);
    CHECK_STR("MANDATORY_IE_INCORRECT", answer.cause);
    bsf_mbs_answer_clear(&answer);
    bsf_mbs_binding_discover(TMGI("000061"), NULL, &answer);
    CHECK(first(&answer) && first(&answer)->pcf_ip_end_points && first(&answer)->pcf_ip_end_points->count == 1);
    bsf_mbs_answer_clear(&answer);

    req = patch("{\"pcfFqdn\":\"x.example\"}");
    bsf_mbs_binding_update("no-such-binding", req, &answer);
    OpenAPI_pcf_mbs_binding_patch_free(req);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, answer.status);
    bsf_mbs_answer_clear(&answer);
    if (id) ogs_free(id);
}

/*
 * TS 29.521 V19.7.0 clause 5.3.9.3.1: “The existing PCF binding information stored in the BSF for the MBS session and/or a ProblemDetails object shall be returned within the MbsExtProblemDetails data structure.”
 * TS 29.521 V19.7.0 clause 5.3.9.3.2: “This method shall support the URI query parameters specified in table 5.3.9.3.2-1.” (case bcb151ad2b36)
 * TS 29.521 V19.7.0 clause 5.3.9.3.1: “Contains the parameters to request to register a new PCF for an MBS Session Binding.” (case fe7bb2c1053e)
 * TS 29.521 V19.7.0 clause 5.3.9.3.1: “Successful case. A new "Individual PCF for an MBS Session Binding" resource is created and the corresponding URI is returned in an HTTP Location header.” (case d27ba208586d)
 * The bodies of the resource and the query: the registration, the discovery query parameter mbs-session-id (the MbsSessionId as JSON),
 * the array of the answer, the modification, and the 403 with the PCF of the existing binding in the problem body.
 */
static void test_wire_pcf_mbs_bindings_fe7bb2c1053e(void)
{
    ogs_sbi_message_t message, parsed;
    ogs_sbi_request_t *request;
    ogs_sbi_response_t *response;
    OpenAPI_pcf_mbs_binding_t *req;
    OpenAPI_pcf_mbs_binding_patch_t *pat;
    OpenAPI_problem_details_t problem;
    bsf_mbs_answer_t answer;
    char *session;

    ogs_local_conf()->time.message.duration = ogs_time_from_sec(10);

    /* POST {apiRoot}/nbsf-management/v1/pcf-mbs-bindings */
    req = binding("{\"mbsSessionId\":" TMGI("000070") ",\"pcfFqdn\":\"pcf.example\",\"pcfIpEndPoints\":[" ENDPOINT "],"
            "\"pcfId\":\"" PCF_ID "\",\"recoveryTime\":\"2026-01-01T00:00:00Z\",\"suppFeat\":\"1\"}");
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_nbsf_management);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_PCF_MBS_BINDINGS;
    message.PcfMbsBinding = req;
    request = ogs_sbi_build_request(&message);
    CHECK(request != NULL);
    OpenAPI_pcf_mbs_binding_free(req);
    if (!request) return;
    CHECK_STR("nbsf-management", request->h.service.name);
    CHECK_STR("pcf-mbs-bindings", request->h.resource.component[0]);
    CHECK(request->http.content && strstr(request->http.content, "\"mbsSessionId\""));
    ogs_sbi_header_free(&request->h);
    memset(&request->h, 0, sizeof(request->h));
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_POST);
    request->h.uri = ogs_strdup("/nbsf-management/v1/pcf-mbs-bindings");
    CHECK_INT(OGS_OK, ogs_sbi_parse_request(&parsed, request));
    CHECK(parsed.PcfMbsBinding != NULL);
    CHECK(parsed.PcfMbsBindingPatch == NULL);
    CHECK(parsed.PcfBinding == NULL);
    if (parsed.PcfMbsBinding) {
        CHECK(parsed.PcfMbsBinding->mbs_session_id && parsed.PcfMbsBinding->mbs_session_id->tmgi);
        CHECK_STR("pcf.example", parsed.PcfMbsBinding->pcf_fqdn);
        CHECK_STR("1", parsed.PcfMbsBinding->supp_feat);
        bsf_mbs_binding_register(parsed.PcfMbsBinding, &answer);
        CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
        bsf_mbs_answer_clear(&answer);
    }
    ogs_sbi_message_free(&parsed);
    ogs_sbi_request_free(request);

    /* GET {apiRoot}/nbsf-management/v1/pcf-mbs-bindings?mbs-session-id=...&supp-feat=1 */
    session = ogs_strdup(TMGI("000070"));
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_GET;
    message.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_nbsf_management);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_PCF_MBS_BINDINGS;
    message.param.mbs_session_id = session;
    message.param.supp_feat = (char *)"1";
    request = ogs_sbi_build_request(&message);
    CHECK(request != NULL);
    ogs_free(session);
    if (!request) return;
    ogs_sbi_header_free(&request->h);
    memset(&request->h, 0, sizeof(request->h));
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_GET);
    request->h.uri = ogs_strdup("/nbsf-management/v1/pcf-mbs-bindings");
    CHECK_INT(OGS_OK, ogs_sbi_parse_request(&parsed, request));
    CHECK(parsed.param.mbs_session_id != NULL);
    CHECK_STR("1", parsed.param.supp_feat);
    if (parsed.param.mbs_session_id) {
        bsf_mbs_binding_discover(parsed.param.mbs_session_id, parsed.param.supp_feat, &answer);
        CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
        CHECK(answer.list && answer.list->count == 1);

        /* the 200 answer is an array of the binding */
        memset(&message, 0, sizeof(message));
        message.PcfMbsBindingList = answer.list;
        response = ogs_sbi_build_response(&message, OGS_SBI_HTTP_STATUS_OK);
        CHECK(response != NULL);
        if (response) {
            CHECK(response->http.content && response->http.content[0] == '[');
            ogs_sbi_message_free(&parsed);
            response->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_GET);
            response->h.uri = ogs_strdup("http://bsf.example/nbsf-management/v1/pcf-mbs-bindings");
            CHECK_INT(OGS_OK, ogs_sbi_parse_response(&parsed, response));
            CHECK(parsed.PcfMbsBindingList != NULL);
            CHECK(parsed.PcfMbsBindingList && parsed.PcfMbsBindingList->count == 1);
            if (parsed.PcfMbsBindingList && parsed.PcfMbsBindingList->count == 1) {
                OpenAPI_pcf_mbs_binding_t *got = parsed.PcfMbsBindingList->first->data;

                CHECK_STR("pcf.example", got->pcf_fqdn);
                CHECK_STR("0", got->supp_feat);
            }
            ogs_sbi_response_free(response);
        }
        bsf_mbs_answer_clear(&answer);
    }
    ogs_sbi_message_free(&parsed);
    ogs_sbi_request_free(request);

    /* the empty array of a session without binding */
    bsf_mbs_binding_discover(TMGI("000071"), NULL, &answer);
    memset(&message, 0, sizeof(message));
    message.PcfMbsBindingList = answer.list;
    response = ogs_sbi_build_response(&message, OGS_SBI_HTTP_STATUS_OK);
    CHECK(response != NULL);
    if (response) {
        CHECK_STR("[]", response->http.content);
        response->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_GET);
        response->h.uri = ogs_strdup("http://bsf.example/nbsf-management/v1/pcf-mbs-bindings");
        CHECK_INT(OGS_OK, ogs_sbi_parse_response(&parsed, response));
        CHECK(parsed.PcfMbsBindingList != NULL);
        CHECK(parsed.PcfMbsBindingList && parsed.PcfMbsBindingList->count == 0);
        ogs_sbi_message_free(&parsed);
        ogs_sbi_response_free(response);
    }
    bsf_mbs_answer_clear(&answer);

    /* PATCH {apiRoot}/nbsf-management/v1/pcf-mbs-bindings/{bindingId} with the merge patch of the PcfMbsBindingPatch */
    pat = patch("{\"pcfFqdn\":\"new.example\"}");
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_PATCH;
    message.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_nbsf_management);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_PCF_MBS_BINDINGS;
    message.h.resource.component[1] = (char *)"4711";
    message.http.content_type = (char *)OGS_SBI_CONTENT_MERGE_PATCH_TYPE;
    message.PcfMbsBindingPatch = pat;
    request = ogs_sbi_build_request(&message);
    CHECK(request != NULL);
    OpenAPI_pcf_mbs_binding_patch_free(pat);
    if (!request) return;
    ogs_sbi_header_free(&request->h);
    memset(&request->h, 0, sizeof(request->h));
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_PATCH);
    request->h.uri = ogs_strdup("/nbsf-management/v1/pcf-mbs-bindings/4711");
    CHECK_INT(OGS_OK, ogs_sbi_parse_request(&parsed, request));
    CHECK_STR("4711", parsed.h.resource.component[1]);
    CHECK(parsed.PcfMbsBindingPatch != NULL);
    CHECK(parsed.PcfMbsBinding == NULL);
    if (parsed.PcfMbsBindingPatch) CHECK_STR("new.example", parsed.PcfMbsBindingPatch->pcf_fqdn);
    ogs_sbi_message_free(&parsed);
    ogs_sbi_request_free(request);

    /* the 403 of a second registration: ProblemDetails with the cause and the existing PCF as one body */
    req = binding("{\"mbsSessionId\":" TMGI("000070") ",\"pcfFqdn\":\"other.example\"}");
    bsf_mbs_binding_register(req, &answer);
    OpenAPI_pcf_mbs_binding_free(req);
    CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, answer.status);
    memset(&problem, 0, sizeof(problem));
    problem.is_status = true;
    problem.status = answer.status;
    problem.title = (char *)answer.title;
    problem.cause = (char *)answer.cause;
    memset(&message, 0, sizeof(message));
    message.http.content_type = (char *)"application/problem+json";
    message.ProblemDetails = &problem;
    message.AcceptableMbsServInfo = answer.existing;
    response = ogs_sbi_build_response(&message, answer.status);
    CHECK(response != NULL);
    if (response) {
        CHECK(response->http.content && strstr(response->http.content, "\"cause\":\"EXISTING_BINDING_INFO_FOUND\""));
        CHECK(response->http.content && strstr(response->http.content, "\"pcfFqdn\":\"pcf.example\""));
        CHECK(response->http.content && strstr(response->http.content, "\"pcfIpEndPoints\""));
        response->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_POST);
        response->h.uri = ogs_strdup("http://bsf.example/nbsf-management/v1/pcf-mbs-bindings");
        CHECK_INT(OGS_OK, ogs_sbi_parse_response(&parsed, response));
        CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, parsed.res_status);
        CHECK(parsed.ProblemDetails != NULL);
        if (parsed.ProblemDetails) CHECK_STR("EXISTING_BINDING_INFO_FOUND", parsed.ProblemDetails->cause);
        CHECK(parsed.AcceptableMbsServInfo != NULL);
        if (parsed.AcceptableMbsServInfo) {
            cJSON *fqdn = cJSON_GetObjectItemCaseSensitive(parsed.AcceptableMbsServInfo, "pcfFqdn");

            CHECK(fqdn && cJSON_IsString(fqdn) && !strcmp(fqdn->valuestring, "pcf.example"));
            CHECK(cJSON_GetObjectItemCaseSensitive(parsed.AcceptableMbsServInfo, "pcfIpEndPoints") != NULL);
        }
        ogs_sbi_message_free(&parsed);
        ogs_sbi_response_free(response);
    }
    bsf_mbs_answer_clear(&answer);
}

#define ALT_ROOT "https://bsf2.example.org:7777"
#define ALT_ID "54804518-4191-46b3-955c-ac631f953ed8"
#define BINDINGS_PATH "/nbsf-management/v1/pcf-mbs-bindings"
#define ALT_TARGET "nfinst=" ALT_ID

/*
 * A GET or a DELETE for an MBS Session binding that this BSF does not hold is answered with a redirect to the alternative BSF
 * instance that the operator configured (bsf.mbsBinding.alternative): 307 for a temporary and 308 for a permanent one, with
 * the URI of the request at that instance as Location and its instance ID in the 3gpp-Sbi-Target-Nf-Id header. (cases
 * 3a6d83cda868, ab1b490455d5 and bf918dd204e5)
 * TS 29.521 V19.7.0 Table 5.3.9.3.2-4: “Contains an alternative target URI located in an alternative BSF (service) instance towards which the request should be redirected.”
 * TS 29.521 V19.7.0 Table 5.3.9.3.2-5: “Contains the identifier of the target BSF (service) instance towards which the request should be redirected.”
 * TS 29.521 V19.7.0 Table 5.3.10.3.2-5: “Contains an alternative URI of the resource located in an alternative BSF (service) instance towards which the request is redirected.”
 */
static void test_get_and_delete_are_redirected_3a6d83cda868_ab1b490455d5_bf918dd204e5(void)
{
    bsf_mbs_answer_t answer;
    ogs_sbi_response_t *response;
    char *id, *encoded, *expected;

    /* no alternative instance: an empty array and a 404, as before */
    bsf_mbs_binding_discover(TMGI("000090"), NULL, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.location == NULL);
    bsf_mbs_answer_clear(&answer);
    bsf_mbs_binding_deregister("no-such-binding", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, answer.status);
    bsf_mbs_answer_clear(&answer);

    /* a temporary alternative: a GET with no binding of the session, the query as it came, supp-feat too when it came */
    CHECK(bsf_mbs_binding_set_alternative(ALT_ROOT "/", ALT_ID, false));
    encoded = ogs_sbi_url_encode(TMGI("000090"));
    expected = ogs_msprintf(ALT_ROOT BINDINGS_PATH "?mbs-session-id=%s", encoded);
    bsf_mbs_binding_discover(TMGI("000090"), NULL, &answer);
    CHECK_INT(307, answer.status);
    CHECK_STR(expected, answer.location);
    CHECK_STR(ALT_TARGET, answer.target_nf_id);
    CHECK(answer.location && !strchr(answer.location, '{') && !strchr(answer.location, '"'));
    response = bsf_mbs_redirect_response(&answer);
    CHECK(response != NULL);
    if (response) {
        CHECK_INT(307, response->status);
        CHECK_STR(expected, ogs_sbi_header_get(response->http.headers, "Location"));
        CHECK_STR(ALT_TARGET, ogs_sbi_header_get(response->http.headers, "3gpp-Sbi-Target-Nf-Id"));
        ogs_sbi_response_free(response);
    }
    bsf_mbs_answer_clear(&answer);
    ogs_free(expected);
    expected = ogs_msprintf(ALT_ROOT BINDINGS_PATH "?mbs-session-id=%s&supp-feat=1", encoded);
    bsf_mbs_binding_discover(TMGI("000090"), "1", &answer);
    CHECK_INT(307, answer.status);
    CHECK_STR(expected, answer.location);
    bsf_mbs_answer_clear(&answer);
    ogs_free(expected);
    ogs_free(encoded);

    /* a DELETE of a binding that is not here: the resource at the alternative instance */
    bsf_mbs_binding_deregister("no-such-binding", &answer);
    CHECK_INT(307, answer.status);
    CHECK_STR(ALT_ROOT BINDINGS_PATH "/no-such-binding", answer.location);
    CHECK_STR(ALT_TARGET, answer.target_nf_id);
    bsf_mbs_answer_clear(&answer);

    /* a permanent one, with no instance ID: the Location alone */
    CHECK(bsf_mbs_binding_set_alternative(ALT_ROOT, NULL, true));
    bsf_mbs_binding_deregister("no-such-binding", &answer);
    CHECK_INT(308, answer.status);
    CHECK(answer.target_nf_id == NULL);
    response = bsf_mbs_redirect_response(&answer);
    CHECK(response != NULL);
    if (response) {
        CHECK_INT(308, response->status);
        CHECK_STR(ALT_ROOT BINDINGS_PATH "/no-such-binding", ogs_sbi_header_get(response->http.headers, "Location"));
        CHECK(ogs_sbi_header_get(response->http.headers, "3gpp-Sbi-Target-Nf-Id") == NULL);
        ogs_sbi_response_free(response);
    }
    bsf_mbs_answer_clear(&answer);
    bsf_mbs_binding_discover(TMGI("000090"), NULL, &answer);
    CHECK_INT(308, answer.status);
    bsf_mbs_answer_clear(&answer);

    /* a binding that this BSF holds is served and not redirected */
    id = register_json("{\"mbsSessionId\":" TMGI("000091") ",\"pcfFqdn\":\"pcf.example\"}", &answer);
    bsf_mbs_answer_clear(&answer);
    CHECK(id != NULL);
    bsf_mbs_binding_discover(TMGI("000091"), NULL, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.list && answer.list->count == 1 && answer.location == NULL);
    bsf_mbs_answer_clear(&answer);
    if (id) {
        bsf_mbs_binding_deregister(id, &answer);
        CHECK_INT(OGS_SBI_HTTP_STATUS_NO_CONTENT, answer.status);
        bsf_mbs_answer_clear(&answer);
        ogs_free(id);
    }

    /* a value that is no instance of a BSF is refused and the configuration stays */
    CHECK(!bsf_mbs_binding_set_alternative("bsf2.example.org", NULL, false));
    CHECK(!bsf_mbs_binding_set_alternative("ftp://bsf2.example.org", NULL, false));
    CHECK(!bsf_mbs_binding_set_alternative(ALT_ROOT, "not-an-instance-id", false));
    bsf_mbs_binding_deregister("no-such-binding", &answer);
    CHECK_INT(308, answer.status);
    bsf_mbs_answer_clear(&answer);

    /* none again */
    CHECK(bsf_mbs_binding_set_alternative(NULL, NULL, false));
    bsf_mbs_binding_deregister("no-such-binding", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, answer.status);
    bsf_mbs_answer_clear(&answer);
}

/*
 * The DELETE of an Individual PCF for an MBS Session Binding is answered with the mandatory error codes of the DELETE method of table
 * 5.2.7.1-1 of TS 29.500: 429, 500 and 503 for a BSF that has excessive traffic, is out of service or is overloaded (400, 404 and
 * the token errors 401 and 403 are answered elsewhere; 502 is the answer of a relay). Each is off unless the operator configures it.
 * TS 29.521 V19.7.0 clause 5.3.10.3.2: “NOTE 1: The mandatory HTTP error status codes for the HTTP DELETE method listed in table 5.2.7.1-1 of 3GPP TS 29.500 [6] shall also apply.”
 * TS 29.500 V19.7.1 clause 5.2.7.2: “NF_FAILOVER | 500 Internal Server Error | The request is rejected due to the unavailability of the NF, and the requester may trigger an immediate re-selection of an alternative NF based on this information.”
 * TS 29.500 V19.7.1 clause 5.2.7.2: “NF_SERVICE_CONGESTION | 503 Service Unavailable | The NF service instance experiences congestion and performs overload control, which does not allow the request to be processed.”
 * TS 29.500 V19.7.1 clause 5.2.7.2: “NF_SERVICE_CONGESTION_RISK | 429 Too Many Requests | The request is rejected due to excessive traffic which, if continued over time, may lead to (or may increase) an overload situation of the NF service instance.”
 */
static void test_delete_answers_429_500_503_bf918dd204e5(void)
{
    bsf_mbs_answer_t answer;
    ogs_sbi_response_t *response;
    int i;

    /* off unless configured: the DELETE of a binding that is not here is the 404 it was */
    CHECK(!bsf_mbs_binding_check_load(100, &answer));
    CHECK_INT(0, answer.status);

    /* 500 with NF_FAILOVER for the BSF, NF_SERVICE_FAILOVER for its service */
    CHECK(bsf_mbs_binding_configure_unavailable("nf"));
    CHECK(bsf_mbs_binding_check_load(100, &answer));
    CHECK_INT(OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, answer.status);
    CHECK_STR("NF_FAILOVER", answer.cause);
    bsf_mbs_answer_clear(&answer);
    CHECK(bsf_mbs_binding_configure_unavailable("nbsf-management"));
    CHECK(bsf_mbs_binding_check_load(100, &answer));
    CHECK_INT(OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, answer.status);
    CHECK_STR("NF_SERVICE_FAILOVER", answer.cause);
    response = bsf_mbs_error_response(&answer);
    CHECK(response != NULL);
    if (response) {
        CHECK_INT(OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, response->status);
        CHECK(response->http.content && strstr(response->http.content, "\"cause\":\"NF_SERVICE_FAILOVER\""));
        CHECK(ogs_sbi_header_get(response->http.headers, "Retry-After") == NULL);
        ogs_sbi_response_free(response);
    }
    bsf_mbs_answer_clear(&answer);
    CHECK(!bsf_mbs_binding_configure_unavailable("nudr-dr"));
    CHECK(!bsf_mbs_binding_configure_unavailable(NULL));
    bsf_mbs_binding_load_reset();
    CHECK(!bsf_mbs_binding_check_load(100, &answer));

    /* 503 with NF_SERVICE_CONGESTION and the time to come back: the third request of a window of two in 10 s, at second 103 */
    CHECK(!bsf_mbs_binding_configure_overload(0, 10));
    CHECK(!bsf_mbs_binding_configure_overload(2, 0));
    CHECK(bsf_mbs_binding_configure_overload(2, 10));
    CHECK(!bsf_mbs_binding_check_load(100, &answer));
    CHECK(!bsf_mbs_binding_check_load(101, &answer));
    CHECK(bsf_mbs_binding_check_load(103, &answer));
    CHECK_INT(OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE, answer.status);
    CHECK_STR("NF_SERVICE_CONGESTION", answer.cause);
    CHECK_STR("7", answer.retry_after);
    response = bsf_mbs_error_response(&answer);
    CHECK(response != NULL);
    if (response) {
        CHECK_STR("7", ogs_sbi_header_get(response->http.headers, "Retry-After"));
        CHECK(response->http.content && strstr(response->http.content, "\"cause\":\"NF_SERVICE_CONGESTION\""));
        ogs_sbi_response_free(response);
    }
    bsf_mbs_answer_clear(&answer);
    /* the next window is served again */
    CHECK(!bsf_mbs_binding_check_load(110, &answer));
    bsf_mbs_binding_load_reset();

    /* 429 with NF_SERVICE_CONGESTION_RISK: more than three requests in a second */
    CHECK(bsf_mbs_binding_configure_rate_limit(3, 1));
    for (i = 0; i < 3; i++)
        CHECK(!bsf_mbs_binding_check_load(200, &answer));
    CHECK(bsf_mbs_binding_check_load(200, &answer));
    CHECK_INT(OGS_SBI_HTTP_STATUS_TOO_MANY_REQUESTS, answer.status);
    CHECK_STR("NF_SERVICE_CONGESTION_RISK", answer.cause);
    CHECK_STR("1", answer.retry_after);
    bsf_mbs_answer_clear(&answer);
    CHECK(!bsf_mbs_binding_check_load(201, &answer));
    bsf_mbs_binding_load_reset();

    /* what refuses does not delete: the binding is still there after a refused DELETE */
    {
        char *id = register_json("{\"mbsSessionId\":" TMGI("000092") ",\"pcfFqdn\":\"pcf.example\"}", &answer);

        bsf_mbs_answer_clear(&answer);
        CHECK(id != NULL);
        CHECK(bsf_mbs_binding_configure_unavailable("nf"));
        CHECK(bsf_mbs_binding_check_load(300, &answer));
        CHECK(id && bsf_mbs_binding_find(id) != NULL);
        bsf_mbs_answer_clear(&answer);
        bsf_mbs_binding_load_reset();
        if (id) {
            bsf_mbs_binding_deregister(id, &answer);
            CHECK_INT(OGS_SBI_HTTP_STATUS_NO_CONTENT, answer.status);
            bsf_mbs_answer_clear(&answer);
            ogs_free(id);
        }
    }
}

int main(void)
{
    char dir[] = "/tmp/bsf-mbs-binding-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "bsf-mbs-binding", "-c", path, NULL };

    if (!mkdtemp(dir)) return 2;
    snprintf(path, sizeof(path), "%s/bsf.yaml", dir);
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

    bsf_mbs_binding_init();
    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_ERROR);
    ogs_sbi_message_init(32, 32);

    test_register_201_representation_5bb1f00f716b();
    test_register_needs_session_and_address_a1d5aa986695();
    test_register_existing_403_f92d3f91105c();
    test_discover_200_array_1a25547aec22();
    test_discover_without_session_f934c5515038();
    test_discover_multiple_4d6e6460213e();
    test_deregister_204_404_c6c035d9124a();
    test_update_200_204_404_b46944f74ece();
    test_wire_pcf_mbs_bindings_fe7bb2c1053e();
    test_get_and_delete_are_redirected_3a6d83cda868_ab1b490455d5_bf918dd204e5();
    test_delete_answers_429_500_503_bf918dd204e5();
    test_pcf_restart();

    ogs_sbi_message_final();
    bsf_mbs_binding_final();
    printf("bsf-mbs-binding: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
