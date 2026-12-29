/*
 * Unit tests of the pcf-mbs-bindings resources of the Nbsf_Management service of the BSF, through the handler that puts them on
 * the SBI (bsf_nbsf_mbs_binding_handle in src/bsf/nbsf-mbs-handler.c): the requests are built and parsed as the SBI does, and what
 * the BSF sends is caught where it would leave the process. The data types are those of TS 29.521 clause 5.6 and of the pinned
 * OpenAPI file TS29521_Nbsf_Management.yaml (Rel-19, V19.7.0). They need no peer.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test bsf-mbs-rows`. A test carries the board
 * case id of the sentence it checks in its name.
 */

#include <unistd.h>
#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "mbs-binding.h"
#include "nbsf-mbs-handler.h"

static int checks, failures;
extern int __bsf_log_domain;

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
#define SSM "{\"ssm\":{\"sourceIpAddr\":{\"ipv4Addr\":\"10.0.0.1\"},\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.1\"}}}"
#define ENDPOINT "{\"ipv4Address\":\"10.1.1.1\",\"transport\":\"TCP\",\"port\":7777}"
#define ENDPOINT2 "{\"ipv4Address\":\"10.1.1.2\",\"transport\":\"TCP\",\"port\":8888}"
#define PCF_ID "8f2b7b88-1111-4aaa-bbbb-000000000001"
#define PCF_ID2 "8f2b7b88-2222-4aaa-bbbb-000000000002"
#define BINDINGS_URI "/nbsf-management/v1/pcf-mbs-bindings"

/* What the BSF sent for the last request: the stream is a stand in, and what would leave the process is kept here */
typedef struct reply_s {
    int answers;
    int status;
    char *content;
    char *content_type;
    char *location;
    char *target_nf;
    char *cause;
} reply_t;
static reply_t reply;
static int dummy_stream;

static void reply_clear(void)
{
    if (reply.content) ogs_free(reply.content);
    if (reply.content_type) ogs_free(reply.content_type);
    if (reply.location) ogs_free(reply.location);
    if (reply.target_nf) ogs_free(reply.target_nf);
    if (reply.cause) ogs_free(reply.cause);
    memset(&reply, 0, sizeof(reply));
}

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);
bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause);
ogs_sbi_server_t *__wrap_ogs_sbi_server_from_stream(ogs_sbi_stream_t *stream);
char *__wrap_ogs_sbi_server_uri(ogs_sbi_server_t *server, ogs_sbi_header_t *h);

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    const char *value;

    (void)stream;
    reply_clear();
    reply.answers = 1;
    reply.status = response->status;
    if (response->http.content) reply.content = ogs_strdup(response->http.content);
    if ((value = ogs_sbi_header_get(response->http.headers, "Content-Type"))) reply.content_type = ogs_strdup(value);
    if ((value = ogs_sbi_header_get(response->http.headers, "Location"))) reply.location = ogs_strdup(value);
    if ((value = ogs_sbi_header_get(response->http.headers, "3gpp-Sbi-Target-Nf-Id"))) reply.target_nf = ogs_strdup(value);
    ogs_sbi_response_free(response);
    return true;
}

bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause)
{
    (void)stream; (void)message; (void)title; (void)detail;
    reply_clear();
    reply.answers = 1;
    reply.status = status;
    if (cause) reply.cause = ogs_strdup(cause);
    return true;
}

ogs_sbi_server_t *__wrap_ogs_sbi_server_from_stream(ogs_sbi_stream_t *stream)
{
    return (ogs_sbi_server_t *)stream;
}

char *__wrap_ogs_sbi_server_uri(ogs_sbi_server_t *server, ogs_sbi_header_t *h)
{
    (void)server;
    return ogs_msprintf("http://bsf.example:7777/%s/%s/%s/%s", h->service.name, h->api.version, h->resource.component[0],
            h->resource.component[1]);
}

static cJSON *json_or_die(const char *json)
{
    cJSON *item = cJSON_Parse(json);

    if (!item) {
        fprintf(stderr, "bad test JSON: %s\n", json);
        exit(2);
    }
    return item;
}

/* The reply of the BSF as JSON, NULL when it has no body */
static cJSON *reply_json(void)
{
    return reply.content ? cJSON_Parse(reply.content) : NULL;
}

static bool has_key(cJSON *json, const char *key)
{
    return json && cJSON_GetObjectItemCaseSensitive(json, key) != NULL;
}

static const char *string_of(cJSON *json, const char *key)
{
    cJSON *item = json ? cJSON_GetObjectItemCaseSensitive(json, key) : NULL;

    return item && cJSON_IsString(item) ? item->valuestring : NULL;
}

/* One request to the pcf-mbs-bindings resources: built as a consumer builds it, parsed as the SBI parses it, and handled by the BSF.
 * body is the JSON of the PcfMbsBinding (POST) or of the PcfMbsBindingPatch (PATCH); session and supp_feat are the query. */
static void call(const char *method, const char *id, const char *body, const char *session, const char *supp_feat)
{
    ogs_sbi_message_t message, parsed;
    ogs_sbi_request_t *request;
    cJSON *item = NULL;
    char *uri;

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)method;
    message.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_nbsf_management);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_PCF_MBS_BINDINGS;
    message.h.resource.component[1] = (char *)id;
    message.param.mbs_session_id = (char *)session;
    message.param.supp_feat = (char *)supp_feat;
    if (body && !strcmp(method, OGS_SBI_HTTP_METHOD_POST)) {
        item = json_or_die(body);
        message.PcfMbsBinding = OpenAPI_pcf_mbs_binding_parseFromJSON(item);
        if (!message.PcfMbsBinding) { fprintf(stderr, "test JSON is not a PcfMbsBinding: %s\n", body); exit(2); }
    } else if (body && !strcmp(method, OGS_SBI_HTTP_METHOD_PATCH)) {
        item = json_or_die(body);
        message.PcfMbsBindingPatch = OpenAPI_pcf_mbs_binding_patch_parseFromJSON(item);
        if (!message.PcfMbsBindingPatch) { fprintf(stderr, "test JSON is not a PcfMbsBindingPatch: %s\n", body); exit(2); }
        message.http.content_type = (char *)OGS_SBI_CONTENT_MERGE_PATCH_TYPE;
    }
    request = ogs_sbi_build_request(&message);
    CHECK(request != NULL);
    if (item) cJSON_Delete(item);
    if (message.PcfMbsBinding) OpenAPI_pcf_mbs_binding_free(message.PcfMbsBinding);
    if (message.PcfMbsBindingPatch) OpenAPI_pcf_mbs_binding_patch_free(message.PcfMbsBindingPatch);
    if (!request) exit(2);

    uri = id ? ogs_msprintf(BINDINGS_URI "/%s", id) : ogs_strdup(BINDINGS_URI);
    ogs_sbi_header_free(&request->h);
    memset(&request->h, 0, sizeof(request->h));
    request->h.method = ogs_strdup(method);
    request->h.uri = uri;
    if (ogs_sbi_parse_request(&parsed, request) != OGS_OK) {
        fprintf(stderr, "the request %s %s does not parse: %s\n", method, request->h.uri, request->http.content ? request->http.content : "");
        CHECK(false);
        exit(2);
    }
    reply_clear();
    bsf_nbsf_mbs_binding_handle((ogs_sbi_stream_t *)&dummy_stream, &parsed);
    CHECK_INT(1, reply.answers);
    ogs_sbi_message_free(&parsed);
    ogs_sbi_request_free(request);
}

/* The bindingId of the Location of the 201 answer, a copy */
static char *id_of_location(void)
{
    char *slash;

    if (!reply.location) return NULL;
    slash = strrchr(reply.location, '/');
    return slash ? ogs_strdup(slash + 1) : NULL;
}

/* Registers the binding of the JSON through the handler and returns the bindingId of the Location, NULL when it is not a 201 */
static char *post(const char *json)
{
    char *id;

    call(OGS_SBI_HTTP_METHOD_POST, NULL, json, NULL, NULL);
    if (reply.status != OGS_SBI_HTTP_STATUS_CREATED) return NULL;
    id = id_of_location();
    CHECK(id != NULL);
    return id;
}

static void forget(char *id)
{
    if (!id) return;
    call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL, NULL);
    ogs_free(id);
}

/* The array of an answer to the discovery of a session, NULL when the answer is not an array */
static cJSON *discover(const char *session, const char *supp_feat)
{
    cJSON *array;

    call(OGS_SBI_HTTP_METHOD_GET, NULL, NULL, session, supp_feat);
    array = reply_json();
    if (array && !cJSON_IsArray(array)) { cJSON_Delete(array); return NULL; }
    return array;
}

/*
 * TS 29.521 V19.7.0 Table 5.3.1-1: “Individual PCF for an MBS Session Binding | /pcf-mbs-bindings/{bindingId} | DELETE | Deregister an existing PCF for an MBS Session Binding.” (case 0a16cce2a615)
 * TS 29.513 V19.7.0 clause 8.6.3.4: “2. Upon success, the BSF shall send an HTTP "204 No Content" response to the PCF and remove the corresponding stored PCF for an MBS session binding information.” (case 26d88cf96bbb)
 * A DELETE of the Individual PCF for an MBS Session Binding resource deregisters the binding: 204 and nothing left.
 */
static void test_0a16cce2a615_26d88cf96bbb_delete_of_the_individual_binding_deregisters_it(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000101") ",\"pcfFqdn\":\"pcf.example\"}");

    CHECK(id != NULL);
    CHECK(id && bsf_mbs_binding_find(id) != NULL);
    call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NO_CONTENT, reply.status);
    CHECK(id && bsf_mbs_binding_find(id) == NULL);
    ogs_free(id);
}

/*
 * TS 29.521 V19.7.0 Table 5.3.1-1: “PCF for an MBS Session Bindings | /pcf-mbs-bindings | GET | Retrieve PCF for an MBS Session Binding information.” (case 0b227da3cc69)
 * A GET of the collection with the MBS Session ID retrieves the binding information of the session.
 */
static void test_0b227da3cc69_get_of_the_collection_retrieves_the_binding(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000102") ",\"pcfFqdn\":\"pcf.example\"}");
    cJSON *array = discover(TMGI("000102"), NULL);

    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    CHECK(array != NULL && cJSON_GetArraySize(array) == 1);
    if (array && cJSON_GetArraySize(array) == 1)
        CHECK_STR("pcf.example", string_of(cJSON_GetArrayItem(array, 0), "pcfFqdn"));
    if (array) cJSON_Delete(array);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 Table 5.3.1-1: “PCF for an MBS Session Bindings | /pcf-mbs-bindings | POST | Register a new PCF for an MBS Session Binding.” (case f42e4cf6b1bc)
 * A POST to the collection registers a new PCF for an MBS Session Binding: 201 and the resource with its own bindingId.
 */
static void test_f42e4cf6b1bc_post_to_the_collection_registers_a_new_binding(void)
{
    char *first = post("{\"mbsSessionId\":" TMGI("000103") ",\"pcfFqdn\":\"pcf.example\"}");
    char *second = post("{\"mbsSessionId\":" TMGI("000104") ",\"pcfFqdn\":\"pcf.example\"}");

    CHECK(first != NULL && second != NULL);
    CHECK(first && second && strcmp(first, second));
    CHECK(first && bsf_mbs_binding_find(first) != NULL);
    CHECK(second && bsf_mbs_binding_find(second) != NULL);
    forget(first);
    forget(second);
}

/*
 * TS 29.521 V19.7.0 Table 5.3.1-1: “Individual PCF for an MBS Session Binding | /pcf-mbs-bindings/{bindingId} | PATCH | Modify an existing PCF for an MBS Session Binding.” (case e8116c9f0fe6)
 * TS 29.513 V19.7.0 clause 8.6.3.3: “2. Upon success, the BSF shall send an HTTP "200 OK" response to the PCF and update the corresponding PCF for an MBS session binding information.” (case df590951de98)
 * A PATCH of the Individual PCF for an MBS Session Binding resource modifies the binding.
 */
static void test_e8116c9f0fe6_df590951de98_patch_of_the_individual_binding_modifies_it(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000105") ",\"pcfFqdn\":\"old.example\"}");
    cJSON *body;

    call(OGS_SBI_HTTP_METHOD_PATCH, id, "{\"pcfFqdn\":\"new.example\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    body = reply_json();
    CHECK_STR("new.example", string_of(body, "pcfFqdn"));
    CHECK(id && bsf_mbs_binding_find(id) && !strcmp(bsf_mbs_binding_find(id)->binding->pcf_fqdn, "new.example"));
    if (body) cJSON_Delete(body);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 clause 4.2.5.1: “This service operation also allows the NF service consumer to update existing PCF for an MBS Session binding information for an MBS Session at the BSF by providing the information to be updated (e.g. PCF instance, PCF addresses), and the BSF update the MBS session binding information.” (case 0e6a6a341602)
 * The PCF instance and the PCF addresses of a binding are updated, and the BSF updates the MBS session binding information.
 */
static void test_0e6a6a341602_the_pcf_instance_and_addresses_are_updated(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000106") ",\"pcfFqdn\":\"old.example\",\"pcfId\":\"" PCF_ID "\"}");
    cJSON *array;
    cJSON *binding;

    call(OGS_SBI_HTTP_METHOD_PATCH, id,
            "{\"pcfId\":\"" PCF_ID2 "\",\"pcfFqdn\":\"new.example\",\"pcfIpEndPoints\":[" ENDPOINT2 "]}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    array = discover(TMGI("000106"), NULL);
    binding = array ? cJSON_GetArrayItem(array, 0) : NULL;
    CHECK_STR(PCF_ID2, string_of(binding, "pcfId"));
    CHECK_STR("new.example", string_of(binding, "pcfFqdn"));
    CHECK(binding && cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(binding, "pcfIpEndPoints")) == 1);
    if (array) cJSON_Delete(array);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 clause 4.2.2.1: “In addition, this service operation also allows a NF service consumer (e.g. PCF for an MBS session) to register the session binding information for an MBS Session at the BSF, by providing the MBS Session ID, the identifier of the selected PCF for the MBS Session and the related information (e.g. PCF (service) set information), and the BSF stores the information.” (case 3922b6e4f5be)
 * The BSF stores the MBS Session ID, the selected PCF and the related information (PCF set, binding level), and answers them.
 */
static void test_3922b6e4f5be_the_session_binding_information_is_stored(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000107") ",\"pcfFqdn\":\"pcf.example\",\"pcfId\":\"" PCF_ID "\","
            "\"pcfSetId\":\"set1.pcfset.5gc.mnc001.mcc001\",\"bindLevel\":\"NF_SET\"}");
    cJSON *array = discover(TMGI("000107"), NULL);
    cJSON *binding = array ? cJSON_GetArrayItem(array, 0) : NULL;

    CHECK(id != NULL);
    CHECK_STR(PCF_ID, string_of(binding, "pcfId"));
    CHECK_STR("set1.pcfset.5gc.mnc001.mcc001", string_of(binding, "pcfSetId"));
    CHECK_STR("NF_SET", string_of(binding, "bindLevel"));
    CHECK(has_key(binding, "mbsSessionId"));
    if (array) cJSON_Delete(array);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 clause 4.2.3.1: “- Deregister an individual PCF for an MBS Session binding information.” (case 43658ba088bc)
 * The Deregistration service operation deregisters an individual PCF for an MBS Session binding: the session has no binding after it.
 */
static void test_43658ba088bc_deregistration_of_an_individual_binding_is_supported(void)
{
    bsf_mbs_answer_t answer;
    char *id = post("{\"mbsSessionId\":" TMGI("000108") ",\"pcfFqdn\":\"pcf.example\"}");
    cJSON *array;

    CHECK(id != NULL);
    bsf_mbs_binding_deregister(id, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NO_CONTENT, answer.status);
    bsf_mbs_answer_clear(&answer);
    array = discover(TMGI("000108"), NULL);
    CHECK(array != NULL && cJSON_GetArraySize(array) == 0);
    if (array) cJSON_Delete(array);
    if (id) ogs_free(id);
}

/*
 * TS 29.521 V19.7.0 clause 4.2.2.1: “- Register a new PCF for an MBS Session binding information.” (case 4cd0cc2ccd87)
 * The Registration service operation registers a new PCF for an MBS Session binding: 201 and a resource for it.
 */
static void test_4cd0cc2ccd87_registration_of_a_new_binding_is_supported(void)
{
    bsf_mbs_answer_t answer;
    OpenAPI_pcf_mbs_binding_t *request;
    cJSON *item = json_or_die("{\"mbsSessionId\":" TMGI("000109") ",\"pcfFqdn\":\"pcf.example\"}");

    request = OpenAPI_pcf_mbs_binding_parseFromJSON(item);
    cJSON_Delete(item);
    CHECK(request != NULL);
    if (!request) return;
    bsf_mbs_binding_register(request, &answer);
    OpenAPI_pcf_mbs_binding_free(request);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    CHECK(answer.binding != NULL && bsf_mbs_binding_find(answer.binding->id) == answer.binding);
    if (answer.binding) {
        char *id = ogs_strdup(answer.binding->id);

        bsf_mbs_answer_clear(&answer);
        forget(id);
    } else {
        bsf_mbs_answer_clear(&answer);
    }
}

/*
 * TS 29.521 V19.7.0 clause 4.2.2.4: “- the identifier of the PCF set to which the PCF instance handling the concerned MBS Session belongs, within the "pcfSetId" attribute;” (case 5c0066c5798f)
 * The pcfSetId of the registration is kept with the binding and answered.
 */
static void test_5c0066c5798f_the_pcf_set_id_of_the_registration_is_kept(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000110") ",\"pcfFqdn\":\"pcf.example\",\"pcfSetId\":\"set7.pcfset.5gc.mnc001.mcc001\"}");
    bsf_mbs_binding_t *entry = id ? bsf_mbs_binding_find(id) : NULL;
    cJSON *array = discover(TMGI("000110"), NULL);

    CHECK(entry != NULL);
    CHECK_STR("set7.pcfset.5gc.mnc001.mcc001", entry ? entry->binding->pcf_set_id : NULL);
    CHECK_STR("set7.pcfset.5gc.mnc001.mcc001", array ? string_of(cJSON_GetArrayItem(array, 0), "pcfSetId") : NULL);
    if (array) cJSON_Delete(array);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 clause 4.2.3.1: “This service operation also allows the NF service consumer to delete existing PCF for an MBS Session binding information for an MBS Session at the BSF. It is executed by deleting the corresponding "Individual PCF for an MBS Session Binding" resource. The operation is invoked by issuing an HTTP DELETE request targeting the resource URI representing the specific PCF for an MBS Session binding information that is to be deleted.” (case 5fdb5d15e1ac)
 * After the deletion the BSF holds no binding for the MBS Session, and a registration for it is accepted again.
 */
static void test_5fdb5d15e1ac_the_binding_information_of_the_session_is_deleted(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000111") ",\"pcfFqdn\":\"first.example\"}");
    char *again;
    cJSON *array;

    call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NO_CONTENT, reply.status);
    array = discover(TMGI("000111"), NULL);
    CHECK(array != NULL && cJSON_GetArraySize(array) == 0);
    if (array) cJSON_Delete(array);
    again = post("{\"mbsSessionId\":" TMGI("000111") ",\"pcfFqdn\":\"second.example\"}");
    CHECK(again != NULL);
    if (id) ogs_free(id);
    forget(again);
}

/*
 * TS 29.521 V19.7.0 clause 4.2.3.1: “This service operation also allows the NF service consumer to delete existing PCF for an MBS Session binding information for an MBS Session at the BSF. It is executed by deleting the corresponding "Individual PCF for an MBS Session Binding" resource. The operation is invoked by issuing an HTTP DELETE request targeting the resource URI representing the specific PCF for an MBS Session binding information that is to be deleted.” (case 7033700b4ad2)
 * The DELETE targets the URI of one binding and deletes that one: the binding of another session stays.
 */
static void test_7033700b4ad2_delete_targets_the_resource_of_one_binding(void)
{
    char *one = post("{\"mbsSessionId\":" TMGI("000112") ",\"pcfFqdn\":\"one.example\"}");
    char *two = post("{\"mbsSessionId\":" TMGI("000113") ",\"pcfFqdn\":\"two.example\"}");

    CHECK(one != NULL && two != NULL);
    call(OGS_SBI_HTTP_METHOD_DELETE, one, NULL, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NO_CONTENT, reply.status);
    CHECK(one && bsf_mbs_binding_find(one) == NULL);
    CHECK(two && bsf_mbs_binding_find(two) != NULL);
    if (one) ogs_free(one);
    forget(two);
}

/*
 * TS 29.521 V19.7.0 clause 4.2.2.4: “- the recovery timestamp of the NF service consumer (e.g. PCF for an MBS Session), within the "recoveryTime" attribute.” (case 761c922aa05c)
 * The recovery timestamp of the registration is kept by the BSF with the binding.
 */
static void test_761c922aa05c_the_recovery_timestamp_of_the_registration_is_kept(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000114") ",\"pcfFqdn\":\"pcf.example\",\"recoveryTime\":\"2026-01-01T00:00:00Z\"}");
    bsf_mbs_binding_t *entry = id ? bsf_mbs_binding_find(id) : NULL;

    CHECK(entry != NULL);
    CHECK(entry && entry->binding->recovery_time != NULL);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 clause 4.2.2.4: “If the NF service consumer (e.g. PCF for an MBS Session) provides the PCF instance ID within the "pcfId" attribute, and optionally the recovery timestamp within "recoveryTime" attribute, the BSF may use this information to carry out the clean-up procedures defined in subclause 6.4 of 3GPP TS 23.527 [17], if necessary.” (case 84597964e461)
 * Implementation choice, the specification is silent on what the BSF does with them: the BSF keeps the PCF instance ID and the
 * recovery timestamp that the consumer provides, so that it can run the clean up of TS 23.527 clause 6.4 with them.
 */
static void test_84597964e461_the_pcf_id_and_recovery_time_are_kept_for_the_cleanup(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000115") ",\"pcfFqdn\":\"pcf.example\",\"pcfId\":\"" PCF_ID "\","
            "\"recoveryTime\":\"2026-02-02T02:02:02Z\"}");
    bsf_mbs_binding_t *entry = id ? bsf_mbs_binding_find(id) : NULL;

    CHECK(entry != NULL);
    CHECK_STR(PCF_ID, entry ? entry->binding->pcf_id : NULL);
    CHECK_STR("2026-02-02T02:02:02Z", entry ? entry->binding->recovery_time : NULL);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 clause 4.2.2.4: “- the identifier of the PCF instance handling the concerned MBS Session, within the "pcfId" attribute;” (case d5f227e21886)
 * The pcfId of the registration is kept with the binding and answered.
 */
static void test_d5f227e21886_the_pcf_id_of_the_registration_is_kept_and_answered(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000116") ",\"pcfFqdn\":\"pcf.example\",\"pcfId\":\"" PCF_ID "\"}");
    cJSON *body = reply_json();
    cJSON *array;

    CHECK_STR(PCF_ID, string_of(body, "pcfId"));
    if (body) cJSON_Delete(body);
    array = discover(TMGI("000116"), NULL);
    CHECK_STR(PCF_ID, array ? string_of(cJSON_GetArrayItem(array, 0), "pcfId") : NULL);
    if (array) cJSON_Delete(array);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 clause 4.2.5.4: “1. The NF service consumer (e.g. PCF handling the MBS Session) shall invoke the Nbsf_Management_Update service operation to request the modification of an existing PCF for an MBS Session binding information for an MBS Session at the BSF. The NF service consumer shall send for this purpose an HTTP PATCH request targeting the URI of the concerned "Individual PCF for an MBS Session Binding" resource, i.e. "{apiRoot}/nbsf-management/<apiVersion>/pcf-mbs-bindings/{bindingId}", with the request body containing the PcfMbsBindingPatch data structure including the requested modifications.” (case d72633b8a7c9)
 * An HTTP PATCH targeting the Individual resource with the PcfMbsBindingPatch modifies the binding; for a resource that is not
 * there the BSF answers 404.
 */
static void test_d72633b8a7c9_patch_with_the_binding_patch_modifies_the_binding(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000117") ",\"pcfFqdn\":\"old.example\"}");

    call(OGS_SBI_HTTP_METHOD_PATCH, id, "{\"pcfFqdn\":\"new.example\",\"pcfIpEndPoints\":[" ENDPOINT "]}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    CHECK(id && bsf_mbs_binding_find(id) && !strcmp(bsf_mbs_binding_find(id)->binding->pcf_fqdn, "new.example"));
    CHECK(id && bsf_mbs_binding_find(id) && bsf_mbs_binding_find(id)->binding->pcf_ip_end_points->count == 1);
    forget(id);
    call(OGS_SBI_HTTP_METHOD_PATCH, "no-such-binding", "{\"pcfFqdn\":\"new.example\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, reply.status);
}

/*
 * TS 29.521 V19.7.0 clause 4.2.3.1: “This service operation also allows the NF service consumer to delete existing PCF for an MBS Session binding information for an MBS Session at the BSF. It is executed by deleting the corresponding "Individual PCF for an MBS Session Binding" resource. The operation is invoked by issuing an HTTP DELETE request targeting the resource URI representing the specific PCF for an MBS Session binding information that is to be deleted.” (case dc49ac48a168)
 * The resource is deleted: it is gone for the next request, which finds nothing to delete.
 */
static void test_dc49ac48a168_the_deregistration_deletes_the_individual_resource(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000118") ",\"pcfFqdn\":\"pcf.example\"}");

    call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NO_CONTENT, reply.status);
    call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, reply.status);
    call(OGS_SBI_HTTP_METHOD_PATCH, id, "{\"pcfFqdn\":\"x.example\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, reply.status);
    if (id) ogs_free(id);
}

/*
 * TS 29.521 V19.7.0 clause 4.2.2.4: “- the level of binding of the PCF handling the concerned MBS Session, within the "bindLevel" attribute; and” (case ecbff615edf6)
 * Both values of the BindingLevel of the pinned OpenAPI file (NF_SET and NF_INSTANCE) are kept and answered.
 */
static void test_ecbff615edf6_the_binding_level_of_the_registration_is_kept(void)
{
    static const char *levels[] = { "NF_SET", "NF_INSTANCE" };
    char session[32];
    int i;

    for (i = 0; i < 2; i++) {
        char *id;
        cJSON *array;

        snprintf(session, sizeof(session), "00012%d", i);
        {
            char *json = ogs_msprintf("{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\"," PLMN "}},\"pcfFqdn\":\"pcf.example\","
                    "\"bindLevel\":\"%s\"}", session, levels[i]);
            id = post(json);
            ogs_free(json);
        }
        {
            char *query = ogs_msprintf("{\"tmgi\":{\"mbsServiceId\":\"%s\"," PLMN "}}", session);

            array = discover(query, NULL);
            ogs_free(query);
        }
        CHECK_STR(levels[i], array ? string_of(cJSON_GetArrayItem(array, 0), "bindLevel") : NULL);
        if (array) cJSON_Delete(array);
        forget(id);
    }
}

/*
 * TS 29.521 V19.7.0 clause 4.2.5.1: “- Update an existing PCF for an MBS Session binding information.” (case fbbca3c45acf)
 * The Update service operation updates an existing binding: the answer is 200 with the updated resource.
 */
static void test_fbbca3c45acf_update_of_an_existing_binding_is_supported(void)
{
    bsf_mbs_answer_t answer;
    OpenAPI_pcf_mbs_binding_patch_t *request;
    cJSON *item = json_or_die("{\"pcfFqdn\":\"updated.example\"}");
    char *id = post("{\"mbsSessionId\":" TMGI("000130") ",\"pcfFqdn\":\"pcf.example\"}");

    request = OpenAPI_pcf_mbs_binding_patch_parseFromJSON(item);
    cJSON_Delete(item);
    CHECK(request != NULL && id != NULL);
    if (request && id) {
        bsf_mbs_binding_update(id, request, &answer);
        CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
        CHECK(answer.data != NULL && !strcmp(answer.data->pcf_fqdn, "updated.example"));
        bsf_mbs_answer_clear(&answer);
    }
    if (request) OpenAPI_pcf_mbs_binding_patch_free(request);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 Table 5.3.10.3.1-3: “n/a | | | 204 No Content | Successful case: The "Individual PCF for an MBS Session Binding" resource is successfully modified and no content is returned in the response body.” (case 0063875f32a2)
 * A modification that has nothing to change is answered 204 No Content, without a body.
 */
static void test_0063875f32a2_a_modification_without_content_is_answered_204(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000131") ",\"pcfFqdn\":\"pcf.example\"}");

    call(OGS_SBI_HTTP_METHOD_PATCH, id, "{}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NO_CONTENT, reply.status);
    CHECK(reply.content == NULL);
    CHECK(id && !strcmp(bsf_mbs_binding_find(id)->binding->pcf_fqdn, "pcf.example"));
    forget(id);
}

/*
 * TS 29.521 V19.7.0 Table 5.6.2.16-1: “pcfFqdn | Fqdn | O | 0..1 | Contains the updated FQDN of the PCF handling the MBS Session. |” (case 00e70f234a2c)
 * The updated FQDN replaces the one of the binding, and the other attributes stay.
 */
static void test_00e70f234a2c_the_updated_fqdn_replaces_the_fqdn(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000132") ",\"pcfFqdn\":\"old.example\",\"pcfIpEndPoints\":[" ENDPOINT "],\"pcfId\":\"" PCF_ID "\"}");
    bsf_mbs_binding_t *entry = id ? bsf_mbs_binding_find(id) : NULL;

    call(OGS_SBI_HTTP_METHOD_PATCH, id, "{\"pcfFqdn\":\"new.example\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    CHECK_STR("new.example", entry ? entry->binding->pcf_fqdn : NULL);
    CHECK_STR(PCF_ID, entry ? entry->binding->pcf_id : NULL);
    CHECK(entry && entry->binding->pcf_ip_end_points && entry->binding->pcf_ip_end_points->count == 1);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 clause A.2: “Represents the requested modification to an Individual PCF for an MBS Session binding.” (case 05a13f8f038e)
 * The PcfMbsBindingPatch has the properties pcfFqdn, pcfIpEndPoints and pcfId of the pinned OpenAPI file (and no other), and the
 * BSF applies a modification that has them all.
 */
static void test_05a13f8f038e_the_binding_patch_has_the_three_properties(void)
{
    cJSON *item = json_or_die("{\"pcfFqdn\":\"new.example\",\"pcfIpEndPoints\":[" ENDPOINT2 "],\"pcfId\":\"" PCF_ID2 "\","
            "\"bindLevel\":\"NF_SET\",\"recoveryTime\":\"2026-01-01T00:00:00Z\"}");
    OpenAPI_pcf_mbs_binding_patch_t *request = OpenAPI_pcf_mbs_binding_patch_parseFromJSON(item);
    cJSON *round, *member;
    int members = 0;

    cJSON_Delete(item);
    CHECK(request != NULL);
    if (!request) return;
    round = OpenAPI_pcf_mbs_binding_patch_convertToJSON(request);
    CHECK(round != NULL);
    cJSON_ArrayForEach(member, round) members++;
    CHECK_INT(3, members);
    CHECK(has_key(round, "pcfFqdn") && has_key(round, "pcfIpEndPoints") && has_key(round, "pcfId"));
    CHECK(!has_key(round, "bindLevel") && !has_key(round, "recoveryTime"));
    if (round) cJSON_Delete(round);
    OpenAPI_pcf_mbs_binding_patch_free(request);
}

/*
 * TS 29.521 V19.7.0 clause A.2: “summary: Request the modification of an existing Individual PCF for an MBS Session Binding resource.” (case 0b9c92588bca)
 * The PATCH operation of the Individual resource: modifies an existing binding, and answers 404 for one that does not exist.
 */
static void test_0b9c92588bca_patch_requests_the_modification_of_an_existing_binding(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000133") ",\"pcfFqdn\":\"pcf.example\"}");

    call(OGS_SBI_HTTP_METHOD_PATCH, id, "{\"pcfId\":\"" PCF_ID "\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    CHECK_STR(PCF_ID, id ? bsf_mbs_binding_find(id)->binding->pcf_id : NULL);
    forget(id);
    call(OGS_SBI_HTTP_METHOD_PATCH, "0e0e0e0e-0e0e-0e0e-0e0e-0e0e0e0e0e0e", "{\"pcfId\":\"" PCF_ID "\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, reply.status);
}

/*
 * TS 29.521 V19.7.0 clause A.2: “- Individual PCF for an MBS Session Binding (Document)” (case 0c383d14cf6e)
 * The Individual resource is a Document: it takes PATCH and DELETE; a GET or a POST on it is a method that it does not allow.
 */
static void test_0c383d14cf6e_the_individual_resource_is_a_document(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000134") ",\"pcfFqdn\":\"pcf.example\"}");

    call(OGS_SBI_HTTP_METHOD_GET, id, NULL, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, reply.status);
    call(OGS_SBI_HTTP_METHOD_POST, id, "{\"mbsSessionId\":" TMGI("000135") ",\"pcfFqdn\":\"pcf.example\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, reply.status);
    CHECK(id && bsf_mbs_binding_find(id) != NULL);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 Table 5.6.2.15-1: “pcfId | NfInstanceId | O | 0..1 | Contains the identifier of the PCF instance handling the concerned MBS Session. |” (case 2479692b5bfd)
 * The pcfId is optional: a registration without it is accepted and the answer has none; with it, the answer has it.
 */
static void test_2479692b5bfd_the_pcf_id_is_optional(void)
{
    char *without = post("{\"mbsSessionId\":" TMGI("000136") ",\"pcfFqdn\":\"pcf.example\"}");
    cJSON *body = reply_json();
    char *with;

    CHECK(without != NULL);
    CHECK(!has_key(body, "pcfId"));
    if (body) cJSON_Delete(body);
    with = post("{\"mbsSessionId\":" TMGI("000137") ",\"pcfFqdn\":\"pcf.example\",\"pcfId\":\"" PCF_ID "\"}");
    body = reply_json();
    CHECK(with != NULL);
    CHECK(has_key(body, "pcfId"));
    if (body) cJSON_Delete(body);
    forget(without);
    forget(with);
}

/*
 * TS 29.521 V19.7.0 clause A.2: “OK. The Individual PCF for an MBS Session Binding resource is successfully modified and” (case 258ccedf1a2b)
 * After a successful modification of the resource, what the BSF holds and answers for the session is the modified binding.
 */
static void test_258ccedf1a2b_the_modified_resource_is_what_the_session_has(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000138") ",\"pcfFqdn\":\"old.example\"}");
    cJSON *array;

    call(OGS_SBI_HTTP_METHOD_PATCH, id, "{\"pcfFqdn\":\"modified.example\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    array = discover(TMGI("000138"), NULL);
    CHECK(array != NULL && cJSON_GetArraySize(array) == 1);
    CHECK_STR("modified.example", array ? string_of(cJSON_GetArrayItem(array, 0), "pcfFqdn") : NULL);
    if (array) cJSON_Delete(array);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 Table 5.3.9.3.1-3: “MbsExtProblemDetails | O | 0..1 | 403 Forbidden | The existing PCF binding information stored in the BSF for the MBS session and/or a ProblemDetails object shall be returned within the MbsExtProblemDetails data structure. (NOTE 2)” (case 263ff7e1af24)
 * The 403 for a session that has a binding carries the binding of that session (MbsBindingResp) in the problem body.
 */
static void test_263ff7e1af24_the_403_carries_the_binding_of_the_session(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000139") ",\"pcfFqdn\":\"first.example\"}");
    cJSON *body;

    call(OGS_SBI_HTTP_METHOD_POST, NULL, "{\"mbsSessionId\":" TMGI("000139") ",\"pcfFqdn\":\"second.example\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, reply.status);
    body = reply_json();
    CHECK_STR("first.example", string_of(body, "pcfFqdn"));
    if (body) cJSON_Delete(body);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 Table 5.6.2.15-1: “bindLevel | BindingLevel | O | 0..1 | Contains the level of binding of the PCF handling the MBS Session. |” (case 2b8f8aafdfac)
 * The bindLevel is optional: a registration without it is accepted and the binding has none.
 */
static void test_2b8f8aafdfac_the_binding_level_is_optional(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000140") ",\"pcfFqdn\":\"pcf.example\"}");
    cJSON *array = discover(TMGI("000140"), NULL);

    CHECK(id != NULL);
    CHECK(array != NULL && cJSON_GetArraySize(array) == 1);
    CHECK(array && !has_key(cJSON_GetArrayItem(array, 0), "bindLevel"));
    if (array) cJSON_Delete(array);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 Table 5.6.2.16-1: “pcfIpEndPoints | array(IpEndPoint) | O | 1..N | Contains the updated IP end points of the PCF handling the MBS Session. |” (case 2e3f4c3ec287)
 * The updated IP end points replace the list of the binding as a whole; an empty list is refused and the binding stays.
 */
static void test_2e3f4c3ec287_the_updated_ip_end_points_replace_the_list(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000141") ",\"pcfIpEndPoints\":[" ENDPOINT "," ENDPOINT2 "]}");
    bsf_mbs_binding_t *entry = id ? bsf_mbs_binding_find(id) : NULL;

    CHECK(entry && entry->binding->pcf_ip_end_points->count == 2);
    call(OGS_SBI_HTTP_METHOD_PATCH, id, "{\"pcfIpEndPoints\":[" ENDPOINT2 "]}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    CHECK(entry && entry->binding->pcf_ip_end_points->count == 1);
    call(OGS_SBI_HTTP_METHOD_PATCH, id, "{\"pcfIpEndPoints\":[]}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, reply.status);
    CHECK(entry && entry->binding->pcf_ip_end_points->count == 1);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 Table 5.6.2.18-1: “pcfIpEndPoints | array(IpEndPoint) | C | 1..N | IP end points of the PCF handling the MBS Session. (NOTE) |” (case 31d2441ba5f6)
 * The MbsBindingResp of the 403 carries the IP end points of the existing PCF, and no FQDN when the PCF registered none.
 */
static void test_31d2441ba5f6_the_403_has_the_ip_end_points_of_the_existing_pcf(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000142") ",\"pcfIpEndPoints\":[" ENDPOINT "]}");
    cJSON *body, *points;

    call(OGS_SBI_HTTP_METHOD_POST, NULL, "{\"mbsSessionId\":" TMGI("000142") ",\"pcfFqdn\":\"other.example\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, reply.status);
    body = reply_json();
    points = body ? cJSON_GetObjectItemCaseSensitive(body, "pcfIpEndPoints") : NULL;
    CHECK(points != NULL && cJSON_GetArraySize(points) == 1);
    CHECK(!has_key(body, "pcfFqdn"));
    if (body) cJSON_Delete(body);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 Table 5.3.10.3.2-3: “n/a | | | 204 No Content | Successful case: The "Individual PCF for an MBS Session Binding" resource is successfully deleted.” (case 3d29c889ab7c)
 * The deletion is answered 204 No Content, without a body.
 */
static void test_3d29c889ab7c_the_deletion_is_answered_204_without_content(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000143") ",\"pcfFqdn\":\"pcf.example\"}");

    call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NO_CONTENT, reply.status);
    CHECK(reply.content == NULL);
    if (id) ogs_free(id);
}

/*
 * TS 29.521 V19.7.0 clause 5.3.10.1: “This resource represents an "Individual PCF for an MBS Session Binding" registered at the BSF.” (case 669e5f73bc04)
 * The registered binding is a resource of its own at the BSF, found by its bindingId.
 */
static void test_669e5f73bc04_the_registered_binding_is_an_individual_resource(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000144") ",\"pcfFqdn\":\"pcf.example\"}");

    CHECK(id != NULL);
    CHECK(id && bsf_mbs_binding_find(id) != NULL);
    CHECK(reply.location && strstr(reply.location, BINDINGS_URI "/") && strstr(reply.location, id));
    forget(id);
}

/*
 * TS 29.521 V19.7.0 Table 5.3.9.3.1-3: “NOTE: The mandatory HTTP error status codes for the HTTP POST method listed in table 5.2.7.1-1 of 3GPP TS 29.500 [6] shall also apply. NOTE 2: Failure cases are described in clause 5.7.” (case 67a9eb7b037d)
 * The mandatory error codes of TS 29.500 apply to the POST: 400 for a body without a PCF address, 403 for a session that has a binding,
 * 429, 500 and 503 for a BSF that is busy, out of service or overloaded (what the operator configures puts it there). The
 * codes 411, 413 and 415 belong to the HTTP server and are not reached by the handler.
 */
static void test_67a9eb7b037d_the_mandatory_error_codes_apply_to_the_post(void)
{
    char *id;
    cJSON *body;

    call(OGS_SBI_HTTP_METHOD_POST, NULL, "{\"mbsSessionId\":" TMGI("000145") "}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, reply.status);
    body = reply_json();
    CHECK_STR("MANDATORY_IE_MISSING", string_of(body, "cause"));
    if (body) cJSON_Delete(body);

    id = post("{\"mbsSessionId\":" TMGI("000145") ",\"pcfFqdn\":\"pcf.example\"}");
    call(OGS_SBI_HTTP_METHOD_POST, NULL, "{\"mbsSessionId\":" TMGI("000145") ",\"pcfFqdn\":\"other.example\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, reply.status);

    CHECK(bsf_mbs_binding_configure_unavailable("nf"));
    call(OGS_SBI_HTTP_METHOD_POST, NULL, "{\"mbsSessionId\":" TMGI("000146") ",\"pcfFqdn\":\"pcf.example\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, reply.status);
    bsf_mbs_binding_load_reset();

    CHECK(bsf_mbs_binding_configure_overload(1, 100));
    call(OGS_SBI_HTTP_METHOD_POST, NULL, "{\"mbsSessionId\":" TMGI("000146") ",\"pcfFqdn\":\"pcf.example\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, reply.status);
    forget(id_of_location());
    call(OGS_SBI_HTTP_METHOD_POST, NULL, "{\"mbsSessionId\":" TMGI("000147") ",\"pcfFqdn\":\"pcf.example\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE, reply.status);
    bsf_mbs_binding_load_reset();

    CHECK(bsf_mbs_binding_configure_rate_limit(1, 100));
    call(OGS_SBI_HTTP_METHOD_POST, NULL, "{\"mbsSessionId\":" TMGI("000147") ",\"pcfFqdn\":\"pcf.example\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, reply.status);
    forget(id_of_location());
    call(OGS_SBI_HTTP_METHOD_POST, NULL, "{\"mbsSessionId\":" TMGI("000148") ",\"pcfFqdn\":\"pcf.example\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_TOO_MANY_REQUESTS, reply.status);
    bsf_mbs_binding_load_reset();
    forget(id);
}

/*
 * TS 29.521 V19.7.0 clause 4.2.4.4: “2. Upon reception of the HTTP GET request with: "{apiRoot}/nbsf-management/<apiVersion>/pcf-mbs-bindings" as Resource URI, the BSF shall search the corresponding binding information. Then,” (case 6b147ee98e02)
 * The binding that matches the provided query parameter is returned: each session gets its own binding and no other.
 */
static void test_6b147ee98e02_the_binding_matching_the_query_is_returned(void)
{
    char *one = post("{\"mbsSessionId\":" TMGI("000150") ",\"pcfFqdn\":\"one.example\"}");
    char *two = post("{\"mbsSessionId\":" SSM ",\"pcfFqdn\":\"two.example\"}");
    cJSON *array = discover(TMGI("000150"), NULL);

    CHECK(array != NULL && cJSON_GetArraySize(array) == 1);
    CHECK_STR("one.example", array ? string_of(cJSON_GetArrayItem(array, 0), "pcfFqdn") : NULL);
    if (array) cJSON_Delete(array);
    array = discover(SSM, NULL);
    CHECK(array != NULL && cJSON_GetArraySize(array) == 1);
    CHECK_STR("two.example", array ? string_of(cJSON_GetArrayItem(array, 0), "pcfFqdn") : NULL);
    if (array) cJSON_Delete(array);
    forget(one);
    forget(two);
}

/*
 * TS 29.521 V19.7.0 Table 5.6.2.16-1: “pcfId | NfInstanceId | O | 0..1 | Contains the updated identifier of the PCF instance handling the concerned MBS Session. |” (case 6e5b5f10d991)
 * The updated identifier of the PCF instance replaces the pcfId of the binding.
 */
static void test_6e5b5f10d991_the_updated_pcf_id_replaces_the_pcf_id(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000151") ",\"pcfFqdn\":\"pcf.example\",\"pcfId\":\"" PCF_ID "\"}");

    call(OGS_SBI_HTTP_METHOD_PATCH, id, "{\"pcfId\":\"" PCF_ID2 "\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    CHECK_STR(PCF_ID2, id ? bsf_mbs_binding_find(id)->binding->pcf_id : NULL);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 clause A.2: “summary: Create a new Individual PCF for an MBS Session binding.” (case 9c616fa24a41)
 * The POST of the collection creates a new Individual resource: 201, the Location of it and the binding in the body.
 */
static void test_9c616fa24a41_post_creates_a_new_individual_binding(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000152") ",\"pcfFqdn\":\"pcf.example\"}");
    cJSON *body = reply_json();

    CHECK(id != NULL);
    CHECK(has_key(body, "mbsSessionId"));
    CHECK_STR("pcf.example", string_of(body, "pcfFqdn"));
    CHECK(reply.location && strstr(reply.location, "/pcf-mbs-bindings/"));
    if (body) cJSON_Delete(body);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 clause A.2: “summary: Create a new Individual PCF for an MBS Session binding.” (case 944bff5d5124)
 * A new Individual resource is created for each session; a session that has one does not get a second.
 */
static void test_944bff5d5124_a_new_individual_resource_is_created_for_each_session(void)
{
    char *one = post("{\"mbsSessionId\":" TMGI("000153") ",\"pcfFqdn\":\"pcf.example\"}");
    char *two = post("{\"mbsSessionId\":" TMGI("000154") ",\"pcfFqdn\":\"pcf.example\"}");
    char *again;

    CHECK(one != NULL && two != NULL && one && two && strcmp(one, two));
    again = post("{\"mbsSessionId\":" TMGI("000153") ",\"pcfFqdn\":\"pcf.example\"}");
    CHECK(again == NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, reply.status);
    forget(one);
    forget(two);
}

/*
 * TS 29.521 V19.7.0 Table 5.6.2.15-1: “pcfIpEndPoints | array(IpEndPoint) | C | 1..N | Contains the IP end points of the PCF handling the MBS Session. This attribute shall be provided, if available. (NOTE) |” (case 9857eea43ed9)
 * The IP end points of the PCF are provided when available: they are stored with all their members and answered.
 */
static void test_9857eea43ed9_the_ip_end_points_of_the_pcf_are_kept_and_answered(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000155") ",\"pcfIpEndPoints\":[" ENDPOINT "," ENDPOINT2 "]}");
    cJSON *array = discover(TMGI("000155"), NULL);
    cJSON *points = array ? cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(array, 0), "pcfIpEndPoints") : NULL;
    cJSON *first = points ? cJSON_GetArrayItem(points, 0) : NULL;

    CHECK(points != NULL && cJSON_GetArraySize(points) == 2);
    CHECK_STR("10.1.1.1", string_of(first, "ipv4Address"));
    CHECK_STR("TCP", string_of(first, "transport"));
    CHECK(first && cJSON_GetObjectItemCaseSensitive(first, "port") && cJSON_GetObjectItemCaseSensitive(first, "port")->valueint == 7777);
    if (array) cJSON_Delete(array);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 Table 5.6.2.15-1: “pcfSetId | NfSetId | O | 0..1 | Contains the identifier of the PCF set to which the PCF instance handling the MBS Session belongs. |” (case acac078354f2)
 * The pcfSetId is optional: a registration without it is accepted and the binding has none.
 */
static void test_acac078354f2_the_pcf_set_id_is_optional(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000156") ",\"pcfFqdn\":\"pcf.example\"}");
    cJSON *array = discover(TMGI("000156"), NULL);

    CHECK(id != NULL);
    CHECK(array != NULL && cJSON_GetArraySize(array) == 1);
    CHECK(array && !has_key(cJSON_GetArrayItem(array, 0), "pcfSetId"));
    if (array) cJSON_Delete(array);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 Table 5.3.10.3.1-3: “PcfMbsBinding | M | 1 | 200 OK | Successful case: The "Individual PCF for an MBS Session Binding" resource is successfully modified and a representation of the updated resource is returned in the response body.” (case acda7220c81b)
 * The 200 answer of a modification has the updated resource as a PcfMbsBinding, with its mandatory mbsSessionId.
 */
static void test_acda7220c81b_the_200_of_a_modification_is_the_updated_binding(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000157") ",\"pcfFqdn\":\"old.example\"}");
    cJSON *body, *item;
    OpenAPI_pcf_mbs_binding_t *parsed;

    call(OGS_SBI_HTTP_METHOD_PATCH, id, "{\"pcfFqdn\":\"new.example\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    CHECK(reply.content_type && strstr(reply.content_type, "application/json"));
    body = reply_json();
    parsed = body ? OpenAPI_pcf_mbs_binding_parseFromJSON(body) : NULL;
    CHECK(parsed != NULL);
    item = body ? cJSON_GetObjectItemCaseSensitive(body, "mbsSessionId") : NULL;
    CHECK(item != NULL);
    CHECK_STR("new.example", parsed ? parsed->pcf_fqdn : NULL);
    if (parsed) OpenAPI_pcf_mbs_binding_free(parsed);
    if (body) cJSON_Delete(body);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 clause 5.3.9.1: “This resource represents the collection of PCF for an MBS Session Bindings registered at the BSF.” (case b39c84104b18)
 * The collection holds every registered binding: each of three sessions finds its own binding in it, and one deregistered leaves.
 */
static void test_b39c84104b18_the_collection_holds_the_registered_bindings(void)
{
    char *ids[3];
    char session[32], *query;
    cJSON *array;
    int i;

    for (i = 0; i < 3; i++) {
        char *json;

        snprintf(session, sizeof(session), "00016%d", i);
        json = ogs_msprintf("{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\"," PLMN "}},\"pcfFqdn\":\"pcf%d.example\"}", session, i);
        ids[i] = post(json);
        ogs_free(json);
    }
    for (i = 0; i < 3; i++) {
        char *fqdn = ogs_msprintf("pcf%d.example", i);

        snprintf(session, sizeof(session), "00016%d", i);
        query = ogs_msprintf("{\"tmgi\":{\"mbsServiceId\":\"%s\"," PLMN "}}", session);
        array = discover(query, NULL);
        CHECK_STR(fqdn, array ? string_of(cJSON_GetArrayItem(array, 0), "pcfFqdn") : NULL);
        if (array) cJSON_Delete(array);
        ogs_free(query);
        ogs_free(fqdn);
    }
    forget(ids[1]);
    array = discover("{\"tmgi\":{\"mbsServiceId\":\"000161\"," PLMN "}}", NULL);
    CHECK(array != NULL && cJSON_GetArraySize(array) == 0);
    if (array) cJSON_Delete(array);
    forget(ids[0]);
    forget(ids[2]);
}

/*
 * TS 29.521 V19.7.0 clause A.2: “description: IP end points of the PCF handling the MBS Session.” (case bd4bbf60e8f0)
 * The IP end points are an array of at least one IpEndPoint (minItems 1 of the pinned OpenAPI file): a registration that gives an
 * empty array and no FQDN has no PCF address and is refused; a modification to an empty array is refused.
 */
static void test_bd4bbf60e8f0_the_ip_end_points_are_a_list_of_at_least_one(void)
{
    char *id;

    call(OGS_SBI_HTTP_METHOD_POST, NULL, "{\"mbsSessionId\":" TMGI("000170") ",\"pcfIpEndPoints\":[]}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, reply.status);
    id = post("{\"mbsSessionId\":" TMGI("000170") ",\"pcfIpEndPoints\":[" ENDPOINT "]}");
    CHECK(id != NULL);
    call(OGS_SBI_HTTP_METHOD_PATCH, id, "{\"pcfIpEndPoints\":[]}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, reply.status);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 Table 5.6.2.18-1: “pcfFqdn | Fqdn | C | 0..1 | FQDN of the PCF handling the MBS Session. (NOTE) |” (case c9603ef490e8)
 * The MbsBindingResp of the 403 carries the FQDN of the existing PCF, and no end points when the PCF registered none.
 */
static void test_c9603ef490e8_the_403_has_the_fqdn_of_the_existing_pcf(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000171") ",\"pcfFqdn\":\"first.example\"}");
    cJSON *body;

    call(OGS_SBI_HTTP_METHOD_POST, NULL, "{\"mbsSessionId\":" TMGI("000171") ",\"pcfIpEndPoints\":[" ENDPOINT "]}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, reply.status);
    body = reply_json();
    CHECK_STR("first.example", string_of(body, "pcfFqdn"));
    CHECK(!has_key(body, "pcfIpEndPoints"));
    if (body) cJSON_Delete(body);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 Table 5.3.9.3.1-3: “MbsExtProblemDetails | O | 0..1 | 403 Forbidden | The existing PCF binding information stored in the BSF for the MBS session and/or a ProblemDetails object shall be returned within the MbsExtProblemDetails data structure. (NOTE 2)” (case cfb99c4d8f04)
 * TS 29.513 V19.7.0 clause 8.6.3.2: “- if there is already a PCF handling the MBS session (i.e., there is an existing PCF for an MBS session binding stored at the BSF for the MBS session identified by the received MBS session ID), the BSF shall reject the request and return in the response the information of the PCF currently handling the MBS session as defined in clause 4.2.2.4 of 3GPP TS 29.521 [22].” (case 61fe75c066ea)
 * The 403 answer is one MbsExtProblemDetails: the ProblemDetails (status, cause) and the existing binding information in one body.
 */
static void test_cfb99c4d8f04_61fe75c066ea_the_403_is_a_problem_details_with_the_existing_binding(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000172") ",\"pcfFqdn\":\"first.example\",\"pcfIpEndPoints\":[" ENDPOINT "]}");
    cJSON *body, *status;

    call(OGS_SBI_HTTP_METHOD_POST, NULL, "{\"mbsSessionId\":" TMGI("000172") ",\"pcfFqdn\":\"second.example\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, reply.status);
    CHECK(reply.content_type && strstr(reply.content_type, "application/problem+json"));
    body = reply_json();
    status = body ? cJSON_GetObjectItemCaseSensitive(body, "status") : NULL;
    CHECK(status != NULL && status->valueint == 403);
    CHECK_STR("EXISTING_BINDING_INFO_FOUND", string_of(body, "cause"));
    CHECK_STR("first.example", string_of(body, "pcfFqdn"));
    CHECK(has_key(body, "pcfIpEndPoints"));
    if (body) cJSON_Delete(body);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 clause A.2: “description: Contains the binding information for a PCF for an MBS Session.” (case d41a9bd3ce41)
 * The MbsBindingResp has only the pcfFqdn and the pcfIpEndPoints of the pinned OpenAPI file: the 403 shows no other member of
 * the existing binding (pcfId, pcfSetId, bindLevel, recoveryTime) beside the ProblemDetails.
 */
static void test_d41a9bd3ce41_the_binding_information_of_the_403_has_the_fqdn_and_end_points_only(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000173") ",\"pcfFqdn\":\"first.example\",\"pcfIpEndPoints\":[" ENDPOINT "],"
            "\"pcfId\":\"" PCF_ID "\",\"pcfSetId\":\"set1.pcfset.5gc.mnc001.mcc001\",\"bindLevel\":\"NF_SET\","
            "\"recoveryTime\":\"2026-01-01T00:00:00Z\"}");
    cJSON *body;

    call(OGS_SBI_HTTP_METHOD_POST, NULL, "{\"mbsSessionId\":" TMGI("000173") ",\"pcfFqdn\":\"second.example\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, reply.status);
    body = reply_json();
    CHECK(has_key(body, "pcfFqdn") && has_key(body, "pcfIpEndPoints"));
    CHECK(!has_key(body, "pcfId") && !has_key(body, "pcfSetId") && !has_key(body, "bindLevel") && !has_key(body, "recoveryTime"));
    CHECK(!has_key(body, "mbsSessionId"));
    if (body) cJSON_Delete(body);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 Table 5.3.9.3.1-4: “Location | string | M | 1 | Contains the URI of the newly created resource, according to the structure: {apiRoot}/nbsf-management/<apiVersion>/pcf-mbs-bindings/{bindingId}” (case d482c11de24e)
 * The 201 answer has the Location header: the structure of the resource URI of the Nbsf_Management service, the pcf-mbs-bindings
 * resource and the bindingId of the new resource. The apiRoot is that of the server, which the test stands in for.
 */
static void test_d482c11de24e_the_201_has_the_location_of_the_new_resource(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000174") ",\"pcfFqdn\":\"pcf.example\"}");
    char *expected = id ? ogs_msprintf("http://bsf.example:7777/nbsf-management/v1/pcf-mbs-bindings/%s", id) : NULL;

    CHECK(id != NULL);
    CHECK_STR(expected ? expected : "", reply.location);
    if (expected) ogs_free(expected);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 clause A.2: “description: Parameters to request the modification of the PCF for an MBS Session Binding.” (case d65f329a3422)
 * The parameters of a modification (FQDN, IP end points and PCF instance together) are all applied in one request.
 */
static void test_d65f329a3422_all_the_parameters_of_a_modification_are_applied(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000175") ",\"pcfFqdn\":\"old.example\",\"pcfIpEndPoints\":[" ENDPOINT "],\"pcfId\":\"" PCF_ID "\"}");
    bsf_mbs_binding_t *entry = id ? bsf_mbs_binding_find(id) : NULL;

    call(OGS_SBI_HTTP_METHOD_PATCH, id, "{\"pcfFqdn\":\"new.example\",\"pcfIpEndPoints\":[" ENDPOINT2 "],\"pcfId\":\"" PCF_ID2 "\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    CHECK_STR("new.example", entry ? entry->binding->pcf_fqdn : NULL);
    CHECK_STR(PCF_ID2, entry ? entry->binding->pcf_id : NULL);
    CHECK(entry && entry->binding->pcf_ip_end_points && entry->binding->pcf_ip_end_points->count == 1);
    CHECK_STR("10.1.1.2", entry ? ((OpenAPI_ip_end_point_t *)entry->binding->pcf_ip_end_points->first->data)->ipv4_address : NULL);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 Table 5.6.2.15-1: “pcfFqdn | Fqdn | C | 0..1 | Contains the FQDN of the PCF handling the MBS Session. This attribute shall be provided, if available. (NOTE) |” (case d75b51a3b03a)
 * The FQDN of the PCF is provided when available: it is stored and answered by the discovery.
 */
static void test_d75b51a3b03a_the_fqdn_of_the_pcf_is_kept_and_answered(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000176") ",\"pcfFqdn\":\"pcf.example.org\"}");
    cJSON *array = discover(TMGI("000176"), NULL);

    CHECK_STR("pcf.example.org", array ? string_of(cJSON_GetArrayItem(array, 0), "pcfFqdn") : NULL);
    CHECK(array && !has_key(cJSON_GetArrayItem(array, 0), "pcfIpEndPoints"));
    if (array) cJSON_Delete(array);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 clause A.2: “description: Represents an Individual PCF for an MBS Session binding.” (case dce11a3d0f8c)
 * The PcfMbsBinding of an answer has only the members of the type of the pinned OpenAPI file, and the mandatory mbsSessionId.
 */
static void test_dce11a3d0f8c_the_binding_has_the_members_of_the_pcf_mbs_binding(void)
{
    static const char *allowed[] = { "mbsSessionId", "pcfFqdn", "pcfIpEndPoints", "pcfId", "pcfSetId", "bindLevel", "recoveryTime", "suppFeat" };
    char *id = post("{\"mbsSessionId\":" TMGI("000177") ",\"pcfFqdn\":\"pcf.example\",\"pcfIpEndPoints\":[" ENDPOINT "],\"pcfId\":\"" PCF_ID "\","
            "\"pcfSetId\":\"set1.pcfset.5gc.mnc001.mcc001\",\"bindLevel\":\"NF_INSTANCE\"}");
    cJSON *body = reply_json(), *member;
    size_t i;

    CHECK(has_key(body, "mbsSessionId"));
    cJSON_ArrayForEach(member, body) {
        bool known = false;

        for (i = 0; i < sizeof(allowed) / sizeof(allowed[0]); i++)
            if (!strcmp(member->string, allowed[i])) known = true;
        CHECK(known);
    }
    if (body) cJSON_Delete(body);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 clause A.2: “summary: Request the deletion of an existing Individual PCF for an MBS Session Binding.” (case e0620579c83f)
 * The DELETE operation requests the deletion of an existing binding: 204 for it, 404 for one that does not exist.
 */
static void test_e0620579c83f_delete_requests_the_deletion_of_an_existing_binding(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000178") ",\"pcfFqdn\":\"pcf.example\"}");

    call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NO_CONTENT, reply.status);
    call(OGS_SBI_HTTP_METHOD_DELETE, "0e0e0e0e-0e0e-0e0e-0e0e-0e0e0e0e0e0e", NULL, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, reply.status);
    if (id) ogs_free(id);
}

/*
 * TS 29.521 V19.7.0 clause A.2: “Represents the identifier of the Individual PCF for an MBS Session Binding resource.” (case e184f00a061c)
 * The bindingId in the path identifies the Individual resource: the identifier of the Location addresses that binding and no other.
 */
static void test_e184f00a061c_the_binding_id_identifies_the_individual_resource(void)
{
    char *one = post("{\"mbsSessionId\":" TMGI("000179") ",\"pcfFqdn\":\"one.example\"}");
    char *two = post("{\"mbsSessionId\":" TMGI("000180") ",\"pcfFqdn\":\"two.example\"}");

    call(OGS_SBI_HTTP_METHOD_PATCH, two, "{\"pcfFqdn\":\"changed.example\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    CHECK_STR("one.example", one ? bsf_mbs_binding_find(one)->binding->pcf_fqdn : NULL);
    CHECK_STR("changed.example", two ? bsf_mbs_binding_find(two)->binding->pcf_fqdn : NULL);
    forget(one);
    forget(two);
}

/*
 * TS 29.521 V19.7.0 Table 5.3.9.3.2-3: “array(PcfMbsBinding) (NOTE 2) | M | 0..N | 200 OK | Successful case. The "Individual PCF for an MBS Session Binding" resource matching the provided query parameter(s) is returned.” (case e57a643de4cb)
 * The 200 answer is an array of PcfMbsBinding: the binding of the session, or the empty array "[]" for a session without one;
 * a single element at most in this release (NOTE 2).
 */
static void test_e57a643de4cb_the_200_is_an_array_of_at_most_one_binding(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000181") ",\"pcfFqdn\":\"pcf.example\"}");
    cJSON *array = discover(TMGI("000181"), NULL);

    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    CHECK(array != NULL && cJSON_GetArraySize(array) == 1);
    if (array) cJSON_Delete(array);
    array = discover(TMGI("000182"), NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    CHECK_STR("[]", reply.content);
    if (array) cJSON_Delete(array);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 Table 5.3.9.3.2-1: “mbs-session-id | MbsSessionId | M | 1 | Contains the identifier of the MBS Session to which the requested MBS Session binding is related.” (case e5bc8f065520)
 * The mbs-session-id query parameter is mandatory: a GET without it is answered 400, and one with a value that is no MbsSessionId too.
 */
static void test_e5bc8f065520_the_mbs_session_id_query_parameter_is_mandatory(void)
{
    cJSON *body;

    call(OGS_SBI_HTTP_METHOD_GET, NULL, NULL, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, reply.status);
    body = reply_json();
    CHECK_STR("MANDATORY_QUERY_PARAM_MISSING", string_of(body, "cause"));
    if (body) cJSON_Delete(body);
    call(OGS_SBI_HTTP_METHOD_GET, NULL, NULL, "{\"nothing\":1}", NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, reply.status);
    body = reply_json();
    CHECK_STR("MANDATORY_QUERY_PARAM_INCORRECT", string_of(body, "cause"));
    if (body) cJSON_Delete(body);
}

/*
 * TS 29.521 V19.7.0 Table 5.6.2.15-1: “recoveryTime | DateTime | O | 0..1 | Contains the recovery timestamp of the NF service consumer (e.g. PCF handling the MBS Session). This attribute may be present only in the HTTP POST request. |” (case efc960323fe9)
 * The recovery timestamp of the registration is not answered by the 201, by the discovery or by a modification.
 */
static void test_efc960323fe9_the_recovery_time_is_only_in_the_post_request(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000183") ",\"pcfFqdn\":\"pcf.example\",\"recoveryTime\":\"2026-01-01T00:00:00Z\"}");
    cJSON *body = reply_json(), *array;

    CHECK(!has_key(body, "recoveryTime"));
    if (body) cJSON_Delete(body);
    array = discover(TMGI("000183"), NULL);
    CHECK(array && !has_key(cJSON_GetArrayItem(array, 0), "recoveryTime"));
    if (array) cJSON_Delete(array);
    call(OGS_SBI_HTTP_METHOD_PATCH, id, "{\"pcfFqdn\":\"new.example\"}", NULL, NULL);
    body = reply_json();
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    CHECK(!has_key(body, "recoveryTime"));
    if (body) cJSON_Delete(body);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 Table 5.3.10.3.1-2: “PcfMbsBindingPatch | M | 1 | Contains the requested modifications to the PCF for an MBS Session Binding.” (case f03a369a256d)
 * The PcfMbsBindingPatch is mandatory in the request body: a PATCH without it is answered 400 and the binding stays.
 */
static void test_f03a369a256d_the_patch_body_is_mandatory(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000184") ",\"pcfFqdn\":\"pcf.example\"}");

    call(OGS_SBI_HTTP_METHOD_PATCH, id, NULL, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, reply.status);
    CHECK_STR("MANDATORY_IE_MISSING", reply.cause);
    CHECK_STR("pcf.example", id ? bsf_mbs_binding_find(id)->binding->pcf_fqdn : NULL);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 clause A.2: “summary: Retrieve an existing PCF for an MBS Session binding.” (case f040e0ed0b5c)
 * The GET operation retrieves an existing binding by the identifier of its session, whether a TMGI or a source specific address.
 */
static void test_f040e0ed0b5c_get_retrieves_an_existing_binding_of_a_session(void)
{
    char *id = post("{\"mbsSessionId\":" SSM ",\"pcfFqdn\":\"ssm.example\"}");
    cJSON *array = discover(SSM, NULL);

    CHECK(array != NULL && cJSON_GetArraySize(array) == 1);
    CHECK_STR("ssm.example", array ? string_of(cJSON_GetArrayItem(array, 0), "pcfFqdn") : NULL);
    if (array) cJSON_Delete(array);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 clause A.2: “existing PCF binding information for the MBS session.” (case fa0d9eb2cfbc)
 * The existing PCF binding information for the MBS session is that of the binding that stays: the 403 shows its end points with
 * all their members, and the binding is not changed by the refused registration.
 */
static void test_fa0d9eb2cfbc_the_403_shows_the_existing_binding_information(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000185") ",\"pcfIpEndPoints\":[" ENDPOINT "]}");
    cJSON *body, *points;

    call(OGS_SBI_HTTP_METHOD_POST, NULL, "{\"mbsSessionId\":" TMGI("000185") ",\"pcfIpEndPoints\":[" ENDPOINT2 "]}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, reply.status);
    body = reply_json();
    points = body ? cJSON_GetObjectItemCaseSensitive(body, "pcfIpEndPoints") : NULL;
    CHECK_STR("10.1.1.1", points ? string_of(cJSON_GetArrayItem(points, 0), "ipv4Address") : NULL);
    CHECK(id && bsf_mbs_binding_find(id)->binding->pcf_ip_end_points->count == 1);
    if (body) cJSON_Delete(body);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 clause A.2: “- PCF for an MBS Session Bindings (Collection)” (case fa10d034aa90)
 * The collection takes the POST that registers and the GET that retrieves; a PATCH or a DELETE on it is a method that it does not allow.
 */
static void test_fa10d034aa90_the_collection_takes_post_and_get_only(void)
{
    cJSON *array = discover(TMGI("000186"), NULL);

    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    if (array) cJSON_Delete(array);
    call(OGS_SBI_HTTP_METHOD_PATCH, NULL, "{\"pcfFqdn\":\"x.example\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, reply.status);
    call(OGS_SBI_HTTP_METHOD_DELETE, NULL, NULL, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, reply.status);
}

/*
 * TS 29.521 V19.7.0 clause A.2: “The existing PCF binding information stored in the BSF for the MBS session is” (case fe9ada03398f)
 * The 403 returns the information stored for the session, with the status 403; a registration of another session is not refused.
 */
static void test_fe9ada03398f_the_403_is_for_the_session_that_has_a_binding(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000187") ",\"pcfFqdn\":\"first.example\"}");
    char *other;

    call(OGS_SBI_HTTP_METHOD_POST, NULL, "{\"mbsSessionId\":" TMGI("000187") ",\"pcfFqdn\":\"second.example\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, reply.status);
    other = post("{\"mbsSessionId\":" TMGI("000188") ",\"pcfFqdn\":\"second.example\"}");
    CHECK(other != NULL);
    forget(id);
    forget(other);
}

/*
 * TS 29.521 V19.7.0 clause A.2: “OK. The Individual PCF for an MBS Session Binding resource is successfully modified and” (case ff4ce841e480)
 * The successfully modified resource is answered 200 with a representation of it, in JSON.
 */
static void test_ff4ce841e480_the_modified_resource_is_answered_with_its_representation(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000189") ",\"pcfFqdn\":\"pcf.example\"}");
    cJSON *body;

    call(OGS_SBI_HTTP_METHOD_PATCH, id, "{\"pcfId\":\"" PCF_ID "\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    body = reply_json();
    CHECK_STR(PCF_ID, string_of(body, "pcfId"));
    CHECK_STR("pcf.example", string_of(body, "pcfFqdn"));
    if (body) cJSON_Delete(body);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 Table 5.3.9.3.2-1: “supp-feat | SupportedFeatures | C | 0..1 | Contains the list of features supported by the NF service consumer and used to filter irrelevant responses related to unsupported features. This query parameter shall be included if feature negocation needs to take place.” (case 39a8f800c8cb)
 * The supp-feat query parameter is included when the feature negotiation needs to take place: with it the answer carries the
 * features that both support (none here, as the BSF has no optional feature of its own for the MBS bindings), without it none.
 */
static void test_39a8f800c8cb_the_supp_feat_query_parameter_negotiates_the_features(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000190") ",\"pcfFqdn\":\"pcf.example\"}");
    cJSON *array = discover(TMGI("000190"), "1");

    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    CHECK_STR("0", array ? string_of(cJSON_GetArrayItem(array, 0), "suppFeat") : NULL);
    if (array) cJSON_Delete(array);
    array = discover(TMGI("000190"), NULL);
    CHECK(array && !has_key(cJSON_GetArrayItem(array, 0), "suppFeat"));
    if (array) cJSON_Delete(array);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 Table 5.3.9.3.2-3: “ProblemDetails | O | 0..1 | 400 Bad Request | (NOTE 3)” (case e23981df89eb)
 * A GET that cannot be served for its query is answered 400 with a ProblemDetails: status and cause.
 */
static void test_e23981df89eb_a_get_with_a_bad_query_is_answered_400_with_problem_details(void)
{
    cJSON *body, *status;

    call(OGS_SBI_HTTP_METHOD_GET, NULL, NULL, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, reply.status);
    CHECK(reply.content_type && strstr(reply.content_type, "application/problem+json"));
    body = reply_json();
    status = body ? cJSON_GetObjectItemCaseSensitive(body, "status") : NULL;
    CHECK(status != NULL && status->valueint == 400);
    CHECK(string_of(body, "cause") != NULL);
    if (body) cJSON_Delete(body);
}

#define ALT_ROOT "https://bsf2.example.org:7777"
#define ALT_ID "54804518-4191-46b3-955c-ac631f953ed8"

static void alternative_off(void)
{
    CHECK(bsf_mbs_binding_set_alternative(NULL, NULL, false));
}

/*
 * TS 29.513 V19.7.0 clause 8.6.2.1: “When multiple and separately addressable PCFs are deployed, the BSF, as described in clause 8.6.2.2, is required in order to ensure that a consumer NF (e.g. AF, NEF, MBSF, MB-SMF) reaches over N5/N30/Nmb12/N7mb the PCF currently handling the MBS session.” (case 22b5ac919923)
 * Two PCFs each handle one MBS session and register at the BSF; a consumer that asks the BSF for a session gets the address of
 * the PCF that handles that session, and the address of the other PCF for the other session, so that it reaches the right PCF.
 */
static void test_22b5ac919923_a_consumer_reaches_the_pcf_that_handles_the_session_through_the_bsf(void)
{
    char *first = post("{\"mbsSessionId\":" TMGI("000401") ",\"pcfFqdn\":\"pcf-a.example\",\"pcfIpEndPoints\":[" ENDPOINT "]}");
    char *second = post("{\"mbsSessionId\":" TMGI("000402") ",\"pcfFqdn\":\"pcf-b.example\",\"pcfIpEndPoints\":[" ENDPOINT2 "]}");
    cJSON *array, *binding, *end_points;

    CHECK(first != NULL && second != NULL);
    array = discover(TMGI("000401"), NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    binding = array ? cJSON_GetArrayItem(array, 0) : NULL;
    CHECK_STR("pcf-a.example", string_of(binding, "pcfFqdn"));
    end_points = binding ? cJSON_GetObjectItemCaseSensitive(binding, "pcfIpEndPoints") : NULL;
    CHECK(end_points != NULL && cJSON_GetArraySize(end_points) == 1);
    CHECK_STR("10.1.1.1", end_points ? string_of(cJSON_GetArrayItem(end_points, 0), "ipv4Address") : NULL);
    if (array) cJSON_Delete(array);
    array = discover(TMGI("000402"), NULL);
    CHECK_STR("pcf-b.example", array ? string_of(cJSON_GetArrayItem(array, 0), "pcfFqdn") : NULL);
    if (array) cJSON_Delete(array);
    forget(first);
    forget(second);
}

/*
 * TS 29.521 V19.7.0 clause 5.3.10.3.2: “This method shall support the URI query parameters specified in table 5.3.10.3.2-1.” (case 4a99d5820e1d)
 * TS 29.521 V19.7.0 Table 5.3.10.3.2-1: “n/a | | | |” (case 4a99d5820e1d)
 * The DELETE of an Individual PCF for an MBS Session Binding has no URI query parameter: the request with none deregisters it.
 */
static void test_4a99d5820e1d_the_delete_of_a_binding_needs_no_query_parameter(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000403") ",\"pcfFqdn\":\"pcf.example\"}");

    CHECK(id != NULL);
    call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NO_CONTENT, reply.status);
    CHECK(id && bsf_mbs_binding_find(id) == NULL);
    if (id) ogs_free(id);
}

/*
 * TS 29.521 V19.7.0 clause 5.3.10.3.2: “This method shall support the request data structures specified in table 5.3.10.3.2-2 and the response data structures and response codes specified in table 5.3.10.3.2-3.” (case 4d43727d6c69)
 * TS 29.521 V19.7.0 Table 5.3.10.3.2-2: “n/a | | |” (case 4d43727d6c69)
 * TS 29.521 V19.7.0 Table 5.3.10.3.2-3: “n/a | | | 204 No Content | Successful case: The "Individual PCF for an MBS Session Binding" resource is successfully deleted.” (case 4d43727d6c69)
 * TS 29.521 V19.7.0 Table 5.3.10.3.2-3: “RedirectResponse | O | 0..1 | 307 Temporary Redirect | Temporary redirection. (NOTE 2)” (case 4d43727d6c69)
 * TS 29.521 V19.7.0 Table 5.3.10.3.2-3: “RedirectResponse | O | 0..1 | 308 Permanent Redirect | Permanent redirection. (NOTE 2)” (case 4d43727d6c69)
 * The DELETE has no request body: it answers 204 with no body, and, for a binding that this BSF does not hold, the redirect (307
 * or 308) to the alternative BSF instance with its Location and the instance ID, as the operator configured it.
 */
static void test_4d43727d6c69_the_delete_takes_no_body_and_answers_204_or_a_redirect(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000404") ",\"pcfFqdn\":\"pcf.example\"}");

    call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NO_CONTENT, reply.status);
    CHECK(reply.content == NULL);

    CHECK(bsf_mbs_binding_set_alternative(ALT_ROOT, ALT_ID, false));
    call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_TEMPORARY_REDIRECT, reply.status);
    CHECK(reply.location && id && strstr(reply.location, ALT_ROOT BINDINGS_URI "/") && strstr(reply.location, id));
    CHECK_STR("nfinst=" ALT_ID, reply.target_nf);
    CHECK(bsf_mbs_binding_set_alternative(ALT_ROOT, ALT_ID, true));
    call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT, reply.status);
    alternative_off();

    call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, reply.status);
    if (id) ogs_free(id);
}

/*
 * TS 29.521 V19.7.0 clause 5.3.10.3.1: “This method shall support the URI query parameters specified in table 5.3.10.3.1-1.” (case 5dc8178c318e)
 * TS 29.521 V19.7.0 Table 5.3.10.3.1-1: “n/a | | | |” (case 5dc8178c318e)
 * The PATCH of an Individual PCF for an MBS Session Binding has no URI query parameter: the request with none modifies it.
 */
static void test_5dc8178c318e_the_patch_of_a_binding_needs_no_query_parameter(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000405") ",\"pcfFqdn\":\"old.example\"}");

    call(OGS_SBI_HTTP_METHOD_PATCH, id, "{\"pcfFqdn\":\"new.example\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    CHECK(id && bsf_mbs_binding_find(id) && !strcmp(bsf_mbs_binding_find(id)->binding->pcf_fqdn, "new.example"));
    forget(id);
}

/*
 * TS 29.521 V19.7.0 clause 5.3.9.3.2: “This method shall support the request data structures specified in table 5.3.9.3.2-2 and the response data structures and response codes specified in table 5.3.9.3.2-3.” (case 5ed3fa42049a)
 * TS 29.521 V19.7.0 Table 5.3.9.3.2-2: “n/a | | |” (case 5ed3fa42049a)
 * TS 29.521 V19.7.0 Table 5.3.9.3.2-3: “array(PcfMbsBinding) (NOTE 2) | M | 0..N | 200 OK | Successful case. The "Individual PCF for an MBS Session Binding" resource matching the provided query parameter(s) is returned.” (case 5ed3fa42049a)
 * TS 29.521 V19.7.0 Table 5.3.9.3.2-3: “RedirectResponse | O | 0..1 | 307 Temporary Redirect | Temporary redirection. (NOTE 4)” (case 5ed3fa42049a)
 * TS 29.521 V19.7.0 Table 5.3.9.3.2-3: “ProblemDetails | O | 0..1 | 400 Bad Request | (NOTE 3)” (case 5ed3fa42049a)
 * The GET of the collection takes no request body and answers 200 with an array of PcfMbsBinding (one element for the session
 * that has a binding, none for one that has not), the 307 redirect to the alternative BSF instance for a session without a binding
 * here when the operator named one, and 400 with a ProblemDetails for a query that lacks the session.
 */
static void test_5ed3fa42049a_the_get_answers_an_array_a_redirect_or_a_problem(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000406") ",\"pcfFqdn\":\"pcf.example\"}");
    cJSON *array, *body;

    array = discover(TMGI("000406"), NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    CHECK(array != NULL && cJSON_GetArraySize(array) == 1);
    CHECK(array && has_key(cJSON_GetArrayItem(array, 0), "mbsSessionId"));
    if (array) cJSON_Delete(array);
    array = discover(TMGI("000407"), NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    CHECK(array != NULL && cJSON_GetArraySize(array) == 0);
    if (array) cJSON_Delete(array);

    CHECK(bsf_mbs_binding_set_alternative(ALT_ROOT, NULL, false));
    call(OGS_SBI_HTTP_METHOD_GET, NULL, NULL, TMGI("000407"), NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_TEMPORARY_REDIRECT, reply.status);
    CHECK(reply.location && !strncmp(reply.location, ALT_ROOT BINDINGS_URI "?mbs-session-id=", sizeof(ALT_ROOT BINDINGS_URI "?mbs-session-id=") - 1));
    alternative_off();

    call(OGS_SBI_HTTP_METHOD_GET, NULL, NULL, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, reply.status);
    body = reply_json();
    CHECK(has_key(body, "status") && has_key(body, "cause"));
    if (body) cJSON_Delete(body);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 clause 5.3.10.2: “This resource shall support the resource URI variables defined in table 5.3.10.2-1.” (case 6ce847bba414)
 * TS 29.521 V19.7.0 Table 5.3.10.2-1: “bindingId | string | Represents the identifier of the "Individual PCF for an MBS Session Binding" resource. To enable that the value is used as part of a URI, the string shall only contain characters allowed according to the "lower-with-hyphen" naming convention defined in 3GPP TS 29.501 [7].” (case 6ce847bba414)
 * The bindingId that the BSF gives a binding has only lower case letters, digits and hyphens, so that it is a part of a URI; the
 * resource {apiRoot}/nbsf-management/<apiVersion>/pcf-mbs-bindings/{bindingId} of that id is the binding and no other.
 */
static void test_6ce847bba414_the_binding_id_is_a_uri_variable_of_the_individual_resource(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000408") ",\"pcfFqdn\":\"pcf.example\"}");
    char *other = post("{\"mbsSessionId\":" TMGI("000409") ",\"pcfFqdn\":\"other.example\"}");
    const char *c;

    CHECK(id != NULL && other != NULL && strcmp(id ? id : "", other ? other : ""));
    for (c = id ? id : ""; *c; c++)
        CHECK((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '-');
    CHECK(id && strlen(id) > 0);
    call(OGS_SBI_HTTP_METHOD_PATCH, id, "{\"pcfFqdn\":\"changed.example\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    CHECK(id && bsf_mbs_binding_find(id) && !strcmp(bsf_mbs_binding_find(id)->binding->pcf_fqdn, "changed.example"));
    CHECK(other && bsf_mbs_binding_find(other) && !strcmp(bsf_mbs_binding_find(other)->binding->pcf_fqdn, "other.example"));
    forget(id);
    forget(other);
}

/*
 * TS 29.521 V19.7.0 clause 4.2.5.4: “If errors occur when processing the HTTP PATCH request, the BSF shall apply the error handling procedures specified in subclause 5.7.” (case 75c0196cebe7)
 * TS 29.521 V19.7.0 clause 5.7.1: “HTTP error handling shall be supported as specified in clause 5.2.4 of 3GPP TS 29.500 [6].” (case 75c0196cebe7)
 * The errors of a PATCH are answered as HTTP errors: 404 with a ProblemDetails for a binding that is not here, 400 with the cause
 * for a request without its PcfMbsBindingPatch, and 500 with the cause of the failover when the BSF is out of service.
 */
static void test_75c0196cebe7_the_errors_of_a_patch_are_answered_as_http_errors(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000410") ",\"pcfFqdn\":\"pcf.example\"}");
    cJSON *body;

    call(OGS_SBI_HTTP_METHOD_PATCH, "no-such-binding", "{\"pcfFqdn\":\"new.example\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, reply.status);
    CHECK(reply.content_type && strstr(reply.content_type, "application/problem+json"));
    body = reply_json();
    CHECK(body != NULL && cJSON_GetObjectItemCaseSensitive(body, "status") &&
            cJSON_GetObjectItemCaseSensitive(body, "status")->valueint == 404);
    if (body) cJSON_Delete(body);

    call(OGS_SBI_HTTP_METHOD_PATCH, id, NULL, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, reply.status);
    CHECK_STR("MANDATORY_IE_MISSING", reply.cause);

    CHECK(bsf_mbs_binding_configure_unavailable("nf"));
    call(OGS_SBI_HTTP_METHOD_PATCH, id, "{\"pcfFqdn\":\"new.example\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, reply.status);
    body = reply_json();
    CHECK_STR("NF_FAILOVER", string_of(body, "cause"));
    if (body) cJSON_Delete(body);
    bsf_mbs_binding_load_reset();
    CHECK(id && bsf_mbs_binding_find(id) && !strcmp(bsf_mbs_binding_find(id)->binding->pcf_fqdn, "pcf.example"));
    forget(id);
}

/*
 * TS 29.521 V19.7.0 clause 5.3.9.3.1: “This method shall support the URI query parameters specified in table 5.3.9.3.1-1.” (case b9f872652f00)
 * TS 29.521 V19.7.0 Table 5.3.9.3.1-1: “n/a | | | |” (case b9f872652f00)
 * The POST to the collection has no URI query parameter: the registration with none creates the binding.
 */
static void test_b9f872652f00_the_post_to_the_collection_needs_no_query_parameter(void)
{
    char *id;

    call(OGS_SBI_HTTP_METHOD_POST, NULL, "{\"mbsSessionId\":" TMGI("000411") ",\"pcfFqdn\":\"pcf.example\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, reply.status);
    id = id_of_location();
    CHECK(id != NULL && bsf_mbs_binding_find(id) != NULL);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 clause 5.3.10.3.1: “This method shall support the request data structures specified in table 5.3.10.3.1-2 and the response data structures and response codes specified in table 5.3.10.3.1-3.” (case c67f7bb98284)
 * TS 29.521 V19.7.0 Table 5.3.10.3.1-2: “PcfMbsBindingPatch | M | 1 | Contains the requested modifications to the PCF for an MBS Session Binding.” (case c67f7bb98284)
 * TS 29.521 V19.7.0 Table 5.3.10.3.1-3: “PcfMbsBinding | M | 1 | 200 OK | Successful case: The "Individual PCF for an MBS Session Binding" resource is successfully modified and a representation of the updated resource is returned in the response body.” (case c67f7bb98284)
 * TS 29.521 V19.7.0 Table 5.3.10.3.1-3: “n/a | | | 204 No Content | Successful case: The "Individual PCF for an MBS Session Binding" resource is successfully modified and no content is returned in the response body.” (case c67f7bb98284)
 * The PATCH takes the PcfMbsBindingPatch as its body, which is mandatory (400 without it), and answers 200 with the PcfMbsBinding
 * that holds the modification or 204 with no content when the patch asks for none.
 */
static void test_c67f7bb98284_the_patch_takes_the_binding_patch_and_answers_200_or_204(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000412") ",\"pcfFqdn\":\"old.example\"}");
    cJSON *body;

    call(OGS_SBI_HTTP_METHOD_PATCH, id, "{\"pcfFqdn\":\"new.example\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    body = reply_json();
    CHECK_STR("new.example", string_of(body, "pcfFqdn"));
    CHECK(has_key(body, "mbsSessionId"));
    if (body) cJSON_Delete(body);
    call(OGS_SBI_HTTP_METHOD_PATCH, id, "{}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NO_CONTENT, reply.status);
    CHECK(reply.content == NULL);
    call(OGS_SBI_HTTP_METHOD_PATCH, id, NULL, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, reply.status);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 clause 4.2.3.4: “If errors occur when processing the HTTP DELETE request, the BSF shall apply the error handling procedures specified in subclause 5.7.” (case d2bfc2b9ff49)
 * The errors of a DELETE are answered as HTTP errors: 404 with a ProblemDetails for a binding that is not here, and the 500 with
 * the cause of the failover when the BSF is out of service, in which case the binding stays.
 */
static void test_d2bfc2b9ff49_the_errors_of_a_delete_are_answered_as_http_errors(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000413") ",\"pcfFqdn\":\"pcf.example\"}");
    cJSON *body;

    call(OGS_SBI_HTTP_METHOD_DELETE, "no-such-binding", NULL, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, reply.status);
    CHECK(reply.content_type && strstr(reply.content_type, "application/problem+json"));
    body = reply_json();
    CHECK(body != NULL && cJSON_GetObjectItemCaseSensitive(body, "status") &&
            cJSON_GetObjectItemCaseSensitive(body, "status")->valueint == 404);
    if (body) cJSON_Delete(body);

    CHECK(bsf_mbs_binding_configure_unavailable("nf"));
    call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, reply.status);
    body = reply_json();
    CHECK_STR("NF_FAILOVER", string_of(body, "cause"));
    if (body) cJSON_Delete(body);
    bsf_mbs_binding_load_reset();
    CHECK(id && bsf_mbs_binding_find(id) != NULL);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 clause 4.2.4.4: “If errors occur when processing the HTTP GET request, the BSF shall apply the error handling procedures, as specified in subclause 5.7.” (case d4e3868c48e5)
 * TS 29.521 V19.7.0 Table 5.7.3-1: “MULTIPLE_BINDING_INFO_FOUND | 400 Bad Request | Indicates that the BSF found more than one binding resource so it cannot provide the selected PCF to the consumer. (NOTE 1)” (case d4e3868c48e5)
 * The errors of a GET are answered as HTTP errors: 400 with a ProblemDetails and a cause for a query without the session or with
 * one that is not an MbsSessionId, and 500 with the cause of the failover when the BSF is out of service.
 */
static void test_d4e3868c48e5_the_errors_of_a_get_are_answered_as_http_errors(void)
{
    cJSON *body;

    call(OGS_SBI_HTTP_METHOD_GET, NULL, NULL, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, reply.status);
    CHECK(reply.content_type && strstr(reply.content_type, "application/problem+json"));
    body = reply_json();
    CHECK_STR("MANDATORY_QUERY_PARAM_MISSING", string_of(body, "cause"));
    if (body) cJSON_Delete(body);
    call(OGS_SBI_HTTP_METHOD_GET, NULL, NULL, "{\"tmgi\":{}}", NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, reply.status);
    body = reply_json();
    CHECK_STR("MANDATORY_QUERY_PARAM_INCORRECT", string_of(body, "cause"));
    if (body) cJSON_Delete(body);

    CHECK(bsf_mbs_binding_configure_unavailable("nf"));
    call(OGS_SBI_HTTP_METHOD_GET, NULL, NULL, TMGI("000414"), NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, reply.status);
    body = reply_json();
    CHECK_STR("NF_FAILOVER", string_of(body, "cause"));
    if (body) cJSON_Delete(body);
    bsf_mbs_binding_load_reset();
}

/*
 * TS 29.513 V19.7.0 clause 8.6.3.1: “These procedures concern the storage, update, discovery and removal of MBS session binding information in the BSF and the retrieval of binding information from the BSF.” (case d58cf164266a)
 * The BSF stores the binding that a PCF registers, updates it, gives it to a consumer that discovers it, and removes it: after the
 * removal the discovery finds none.
 */
static void test_d58cf164266a_the_bsf_stores_updates_discovers_and_removes_a_binding(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000415") ",\"pcfFqdn\":\"first.example\"}");
    cJSON *array;

    CHECK(id != NULL && bsf_mbs_binding_find(id) != NULL);
    call(OGS_SBI_HTTP_METHOD_PATCH, id, "{\"pcfFqdn\":\"second.example\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    array = discover(TMGI("000415"), NULL);
    CHECK_STR("second.example", array ? string_of(cJSON_GetArrayItem(array, 0), "pcfFqdn") : NULL);
    if (array) cJSON_Delete(array);
    call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NO_CONTENT, reply.status);
    array = discover(TMGI("000415"), NULL);
    CHECK(array != NULL && cJSON_GetArraySize(array) == 0);
    if (array) cJSON_Delete(array);
    if (id) ogs_free(id);
}

/*
 * TS 29.521 V19.7.0 clause 5.3.9.3.1: “This method shall support the request data structures specified in table 5.3.9.3.1-2 and the response data structures and response codes specified in table 5.3.9.3.1-3.” (case f72e6d268fab)
 * TS 29.521 V19.7.0 Table 5.3.9.3.1-2: “PcfMbsBinding | M | 1 | Contains the parameters to request to register a new PCF for an MBS Session Binding.” (case f72e6d268fab)
 * TS 29.521 V19.7.0 Table 5.3.9.3.1-3: “PcfMbsBinding | M | 1 | 201 Created | Successful case. A new "Individual PCF for an MBS Session Binding" resource is created and the corresponding URI is returned in an HTTP Location header.” (case f72e6d268fab)
 * TS 29.521 V19.7.0 Table 5.3.9.3.1-3: “MbsExtProblemDetails | O | 0..1 | 403 Forbidden | The existing PCF binding information stored in the BSF for the MBS session and/or a ProblemDetails object shall be returned within the MbsExtProblemDetails data structure. (NOTE 2)” (case f72e6d268fab)
 * The POST takes the PcfMbsBinding as its body, which is mandatory (400 without it), and answers 201 with the PcfMbsBinding and
 * the Location of the new resource, or 403 with the existing binding information for a session that has a binding.
 */
static void test_f72e6d268fab_the_post_takes_the_pcf_binding_and_answers_201_or_403(void)
{
    char *id;
    cJSON *body;

    call(OGS_SBI_HTTP_METHOD_POST, NULL, "{\"mbsSessionId\":" TMGI("000416") ",\"pcfFqdn\":\"pcf.example\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, reply.status);
    body = reply_json();
    CHECK_STR("pcf.example", string_of(body, "pcfFqdn"));
    CHECK(has_key(body, "mbsSessionId"));
    if (body) cJSON_Delete(body);
    CHECK(reply.location != NULL);
    id = id_of_location();

    call(OGS_SBI_HTTP_METHOD_POST, NULL, "{\"mbsSessionId\":" TMGI("000416") ",\"pcfFqdn\":\"other.example\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, reply.status);
    body = reply_json();
    CHECK_STR("pcf.example", string_of(body, "pcfFqdn"));
    CHECK_STR("EXISTING_BINDING_INFO_FOUND", string_of(body, "cause"));
    if (body) cJSON_Delete(body);

    call(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, reply.status);
    forget(id);
}

/*
 * TS 29.521 V19.7.0 clause 5.3.9.2: “This resource shall support the resource URI variables defined in table 5.3.9.2-1.” (case f7fdd51049ce)
 * TS 29.521 V19.7.0 Table 5.3.9.2-1: “apiRoot | string | See subclause 5.1.” (case f7fdd51049ce)
 * The collection has no URI variable but the apiRoot: the registration and the discovery on {apiRoot}/nbsf-management/<apiVersion>/pcf-mbs-bindings
 * work with no other component, and the Location of the new binding is under the apiRoot of the server that answered.
 */
static void test_f7fdd51049ce_the_collection_has_the_api_root_as_its_only_uri_variable(void)
{
    char *id;
    cJSON *array;

    call(OGS_SBI_HTTP_METHOD_POST, NULL, "{\"mbsSessionId\":" TMGI("000417") ",\"pcfFqdn\":\"pcf.example\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, reply.status);
    CHECK(reply.location && !strncmp(reply.location, "http://bsf.example:7777" BINDINGS_URI "/", sizeof("http://bsf.example:7777" BINDINGS_URI "/") - 1));
    id = id_of_location();
    array = discover(TMGI("000417"), NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    CHECK(array != NULL && cJSON_GetArraySize(array) == 1);
    if (array) cJSON_Delete(array);
    forget(id);
}

/*
 * TS 29.513 V19.7.0 clause 8.6.3.5: “2. Once the request is accepted and a PCF for an MBS session binding resource matching the provided query parameter(s) exists, the BSF shall send an HTTP "200 OK" response to the NF service consumer with the address information of the PCF currently handling the MBS session (i.e. PCF address(es), and if available, the associated PCF set ID, the PCF instance ID and the SBA binding level information).” (case 1debbe363973)
 * The 200 answer has the PCF addresses (FQDN and IP end points) and, when the PCF registered them, the PCF set ID, the PCF
 * instance ID and the SBA binding level.
 */
static void test_1debbe363973_the_200_has_the_pcf_address_set_id_instance_id_and_binding_level(void)
{
    char *id = post("{\"mbsSessionId\":" TMGI("000418") ",\"pcfFqdn\":\"pcf.example\",\"pcfIpEndPoints\":[" ENDPOINT "],"
            "\"pcfId\":\"" PCF_ID "\",\"pcfSetId\":\"set1.pcfset.5gc.mnc001.mcc001\",\"bindLevel\":\"NF_SET\"}");
    cJSON *array = discover(TMGI("000418"), NULL), *binding = array ? cJSON_GetArrayItem(array, 0) : NULL;

    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    CHECK_STR("pcf.example", string_of(binding, "pcfFqdn"));
    CHECK(binding && cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(binding, "pcfIpEndPoints")) == 1);
    CHECK_STR("set1.pcfset.5gc.mnc001.mcc001", string_of(binding, "pcfSetId"));
    CHECK_STR(PCF_ID, string_of(binding, "pcfId"));
    CHECK_STR("NF_SET", string_of(binding, "bindLevel"));
    if (array) cJSON_Delete(array);
    forget(id);
}

/*
 * TS 29.513 V19.7.0 clause 8.6.3.2: “- for location-dependent MBS sessions and if there is no PCF already handling the MBS session, register the PCF sending the request as the PCF handling the MBS session by creating the corresponding PCF for an MBS session binding resource and storing the received information. The BSF shall then send back a successful response to the PCF as defined in clause 4.2.2.4 of 3GPP TS 29.521 [22]; or” (case e7262465ba3b)
 * For a session that no PCF handles, the BSF registers the requesting PCF: it creates the binding resource, stores what the request
 * gave (FQDN, IP end points, instance ID) and answers 201 with the Location of the resource.
 */
static void test_e7262465ba3b_the_pcf_is_registered_when_no_pcf_handles_the_session(void)
{
    char *id;
    bsf_mbs_binding_t *entry;
    cJSON *array;

    array = discover(TMGI("000419"), NULL);
    CHECK(array != NULL && cJSON_GetArraySize(array) == 0);
    if (array) cJSON_Delete(array);
    call(OGS_SBI_HTTP_METHOD_POST, NULL, "{\"mbsSessionId\":" TMGI("000419") ",\"pcfFqdn\":\"pcf.example\",\"pcfIpEndPoints\":["
            ENDPOINT "],\"pcfId\":\"" PCF_ID "\"}", NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, reply.status);
    CHECK(reply.location != NULL);
    id = id_of_location();
    entry = id ? bsf_mbs_binding_find(id) : NULL;
    CHECK(entry != NULL);
    if (entry) {
        CHECK_STR("pcf.example", entry->binding->pcf_fqdn);
        CHECK_STR(PCF_ID, entry->binding->pcf_id);
        CHECK(entry->binding->pcf_ip_end_points && entry->binding->pcf_ip_end_points->count == 1);
    }
    array = discover(TMGI("000419"), NULL);
    CHECK(array != NULL && cJSON_GetArraySize(array) == 1);
    if (array) cJSON_Delete(array);
    forget(id);
}

int main(void)
{
    char dir[] = "/tmp/bsf-mbs-rows-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "bsf-mbs-rows", "-c", path, NULL };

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
    ogs_log_install_domain(&__bsf_log_domain, "bsf", OGS_LOG_FATAL);
    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_ERROR);
    ogs_sbi_message_init(32, 32);
    ogs_local_conf()->time.message.duration = ogs_time_from_sec(10);

    test_0a16cce2a615_26d88cf96bbb_delete_of_the_individual_binding_deregisters_it();
    test_0b227da3cc69_get_of_the_collection_retrieves_the_binding();
    test_f42e4cf6b1bc_post_to_the_collection_registers_a_new_binding();
    test_e8116c9f0fe6_df590951de98_patch_of_the_individual_binding_modifies_it();
    test_0e6a6a341602_the_pcf_instance_and_addresses_are_updated();
    test_3922b6e4f5be_the_session_binding_information_is_stored();
    test_43658ba088bc_deregistration_of_an_individual_binding_is_supported();
    test_4cd0cc2ccd87_registration_of_a_new_binding_is_supported();
    test_5c0066c5798f_the_pcf_set_id_of_the_registration_is_kept();
    test_5fdb5d15e1ac_the_binding_information_of_the_session_is_deleted();
    test_7033700b4ad2_delete_targets_the_resource_of_one_binding();
    test_761c922aa05c_the_recovery_timestamp_of_the_registration_is_kept();
    test_84597964e461_the_pcf_id_and_recovery_time_are_kept_for_the_cleanup();
    test_d5f227e21886_the_pcf_id_of_the_registration_is_kept_and_answered();
    test_d72633b8a7c9_patch_with_the_binding_patch_modifies_the_binding();
    test_dc49ac48a168_the_deregistration_deletes_the_individual_resource();
    test_ecbff615edf6_the_binding_level_of_the_registration_is_kept();
    test_fbbca3c45acf_update_of_an_existing_binding_is_supported();
    test_0063875f32a2_a_modification_without_content_is_answered_204();
    test_00e70f234a2c_the_updated_fqdn_replaces_the_fqdn();
    test_05a13f8f038e_the_binding_patch_has_the_three_properties();
    test_0b9c92588bca_patch_requests_the_modification_of_an_existing_binding();
    test_0c383d14cf6e_the_individual_resource_is_a_document();
    test_2479692b5bfd_the_pcf_id_is_optional();
    test_258ccedf1a2b_the_modified_resource_is_what_the_session_has();
    test_263ff7e1af24_the_403_carries_the_binding_of_the_session();
    test_2b8f8aafdfac_the_binding_level_is_optional();
    test_2e3f4c3ec287_the_updated_ip_end_points_replace_the_list();
    test_31d2441ba5f6_the_403_has_the_ip_end_points_of_the_existing_pcf();
    test_3d29c889ab7c_the_deletion_is_answered_204_without_content();
    test_669e5f73bc04_the_registered_binding_is_an_individual_resource();
    test_67a9eb7b037d_the_mandatory_error_codes_apply_to_the_post();
    test_6b147ee98e02_the_binding_matching_the_query_is_returned();
    test_6e5b5f10d991_the_updated_pcf_id_replaces_the_pcf_id();
    test_9c616fa24a41_post_creates_a_new_individual_binding();
    test_944bff5d5124_a_new_individual_resource_is_created_for_each_session();
    test_9857eea43ed9_the_ip_end_points_of_the_pcf_are_kept_and_answered();
    test_acac078354f2_the_pcf_set_id_is_optional();
    test_acda7220c81b_the_200_of_a_modification_is_the_updated_binding();
    test_b39c84104b18_the_collection_holds_the_registered_bindings();
    test_bd4bbf60e8f0_the_ip_end_points_are_a_list_of_at_least_one();
    test_c9603ef490e8_the_403_has_the_fqdn_of_the_existing_pcf();
    test_cfb99c4d8f04_61fe75c066ea_the_403_is_a_problem_details_with_the_existing_binding();
    test_d41a9bd3ce41_the_binding_information_of_the_403_has_the_fqdn_and_end_points_only();
    test_d482c11de24e_the_201_has_the_location_of_the_new_resource();
    test_d65f329a3422_all_the_parameters_of_a_modification_are_applied();
    test_d75b51a3b03a_the_fqdn_of_the_pcf_is_kept_and_answered();
    test_dce11a3d0f8c_the_binding_has_the_members_of_the_pcf_mbs_binding();
    test_e0620579c83f_delete_requests_the_deletion_of_an_existing_binding();
    test_e184f00a061c_the_binding_id_identifies_the_individual_resource();
    test_e57a643de4cb_the_200_is_an_array_of_at_most_one_binding();
    test_e5bc8f065520_the_mbs_session_id_query_parameter_is_mandatory();
    test_efc960323fe9_the_recovery_time_is_only_in_the_post_request();
    test_f03a369a256d_the_patch_body_is_mandatory();
    test_f040e0ed0b5c_get_retrieves_an_existing_binding_of_a_session();
    test_fa0d9eb2cfbc_the_403_shows_the_existing_binding_information();
    test_fa10d034aa90_the_collection_takes_post_and_get_only();
    test_fe9ada03398f_the_403_is_for_the_session_that_has_a_binding();
    test_ff4ce841e480_the_modified_resource_is_answered_with_its_representation();
    test_39a8f800c8cb_the_supp_feat_query_parameter_negotiates_the_features();
    test_e23981df89eb_a_get_with_a_bad_query_is_answered_400_with_problem_details();
    test_22b5ac919923_a_consumer_reaches_the_pcf_that_handles_the_session_through_the_bsf();
    test_4a99d5820e1d_the_delete_of_a_binding_needs_no_query_parameter();
    test_4d43727d6c69_the_delete_takes_no_body_and_answers_204_or_a_redirect();
    test_5dc8178c318e_the_patch_of_a_binding_needs_no_query_parameter();
    test_5ed3fa42049a_the_get_answers_an_array_a_redirect_or_a_problem();
    test_6ce847bba414_the_binding_id_is_a_uri_variable_of_the_individual_resource();
    test_75c0196cebe7_the_errors_of_a_patch_are_answered_as_http_errors();
    test_b9f872652f00_the_post_to_the_collection_needs_no_query_parameter();
    test_c67f7bb98284_the_patch_takes_the_binding_patch_and_answers_200_or_204();
    test_d2bfc2b9ff49_the_errors_of_a_delete_are_answered_as_http_errors();
    test_d4e3868c48e5_the_errors_of_a_get_are_answered_as_http_errors();
    test_d58cf164266a_the_bsf_stores_updates_discovers_and_removes_a_binding();
    test_f72e6d268fab_the_post_takes_the_pcf_binding_and_answers_201_or_403();
    test_f7fdd51049ce_the_collection_has_the_api_root_as_its_only_uri_variable();
    test_1debbe363973_the_200_has_the_pcf_address_set_id_instance_id_and_binding_level();
    test_e7262465ba3b_the_pcf_is_registered_when_no_pcf_handles_the_session();

    reply_clear();
    ogs_sbi_message_final();
    bsf_mbs_binding_final();
    printf("bsf-mbs-rows: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
