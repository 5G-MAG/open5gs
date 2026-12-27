/*
 * Unit tests of the IPTV configuration data that the UDR holds (src/udr/iptv-config.c and the message handling of lib/sbi): the
 * resources IPTV Configurations and Individual IPTV Configuration of TS 29.519 clauses 6.2.11 and 6.2.12 and the data type
 * IptvConfigData of clause 6.4.2.9. They need no peer.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test udr-iptv-config`. A test carries the board
 * case id of the sentence it checks in its name.
 */

#include <unistd.h>
#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "iptv-config.h"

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

#define RES_URI_BASE "http://udr.example/nudr-dr/v1/application-data/iptvConfigData"

/* a multicast access control entry, and an IPTV configuration with one or two of them */
#define MAC_V4(group) "{\"multicastV4Addr\":\"" group "\",\"accStatus\":\"FULLY_ALLOWED\"}"
#define MAC_V4_NO(group) "{\"multicastV4Addr\":\"" group "\",\"accStatus\":\"NO_ALLOWED\"}"
#define CONFIG(who, extra, ctrls) "{" who "," extra "\"afAppId\":\"iptv-app\",\"multiAccCtrls\":{" ctrls "}}"

static OpenAPI_iptv_config_data_t *data_of(const char *text)
{
    cJSON *json = cJSON_Parse(text);
    OpenAPI_iptv_config_data_t *data = json ? OpenAPI_iptv_config_data_parseFromJSON(json) : NULL;

    if (json) cJSON_Delete(json);
    CHECK(data != NULL);
    return data;
}

static OpenAPI_iptv_config_data_patch_t *patch_of(const char *text)
{
    cJSON *json = cJSON_Parse(text);
    OpenAPI_iptv_config_data_patch_t *patch = json ? OpenAPI_iptv_config_data_patch_parseFromJSON(json) : NULL;

    if (json) cJSON_Delete(json);
    CHECK(patch != NULL);
    return patch;
}

static int put(const char *id, const char *text, udr_iptv_answer_t *answer)
{
    OpenAPI_iptv_config_data_t *data = data_of(text);

    if (!data) {
        memset(answer, 0, sizeof(*answer));
        return 0;
    }
    udr_iptv_config_put(id, data, answer);
    OpenAPI_iptv_config_data_free(data);
    return answer->status;
}

static int patch(const char *id, const char *text, udr_iptv_answer_t *answer)
{
    OpenAPI_iptv_config_data_patch_t *p = patch_of(text);

    if (!p) {
        memset(answer, 0, sizeof(*answer));
        return 0;
    }
    udr_iptv_config_patch(id, p, answer);
    OpenAPI_iptv_config_data_patch_free(p);
    return answer->status;
}

static int get(const char *config_ids, const char *dnns, const char *snssais, const char *supis,
        const char *inter_group_ids, udr_iptv_answer_t *answer)
{
    udr_iptv_query_t query;

    memset(&query, 0, sizeof(query));
    query.config_ids = config_ids;
    query.dnns = dnns;
    query.snssais = snssais;
    query.supis = supis;
    query.inter_group_ids = inter_group_ids;
    query.res_uri_base = RES_URI_BASE;
    udr_iptv_config_query(&query, answer);
    return answer->status;
}

static int count_ctrls(const OpenAPI_iptv_config_data_t *data)
{
    return data && data->multi_acc_ctrls ? data->multi_acc_ctrls->count : 0;
}

static OpenAPI_multicast_access_control_t *ctrl_of(const OpenAPI_iptv_config_data_t *data, const char *key)
{
    OpenAPI_lnode_t *node;

    if (!data || !data->multi_acc_ctrls) return NULL;
    OpenAPI_list_for_each(data->multi_acc_ctrls, node) {
        OpenAPI_map_t *pair = node->data;

        if (pair && pair->key && !strcmp(pair->key, key)) return pair->value;
    }
    return NULL;
}

static OpenAPI_iptv_config_data_t *listed(const udr_iptv_answer_t *answer, const char *res_uri)
{
    OpenAPI_lnode_t *node;

    if (!answer->list) return NULL;
    OpenAPI_list_for_each(answer->list, node) {
        OpenAPI_iptv_config_data_t *data = node->data;

        if (data && data->res_uri && !strcmp(data->res_uri, res_uri)) return data;
    }
    return NULL;
}

/*
 * TS 29.519 V19.9.0 clause 6.4.2.9: “Identifies a list of multicast address access control information. Any string value can be used as a key of the map.” (case 0d802e197325)
 * TS 29.519 V19.9.0 clause 6.2.12.3.1: “The resource has been successfully created and a response body is returned containing a representation of the resource.” (case 0d802e197325)
 * TS 29.519 V19.9.0 clause 6.2.12.3.1: “The resource has been successfully updated and a response body is returned containing a representation of the resource.” (case 0d802e197325)
 * The UDR holds the IPTV configuration of an Individual IPTV Configuration resource with the map of its multicast address
 * access control entries under the keys of the operator: a PUT creates it (201) or replaces all its properties (200), and
 * the answer has the data as stored.
 */
static void test_0d802e197325_a_put_stores_the_iptv_configuration(void)
{
    udr_iptv_answer_t answer;

    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, put("iptv-1",
                CONFIG("\"supi\":\"imsi-001010000000001\"", "\"dnn\":\"iptv\",",
                    "\"channel 1\":" MAC_V4("232.1.1.1") ",\"2\":" MAC_V4_NO("232.1.1.2")), &answer));
    CHECK(answer.created);
    CHECK(answer.data != NULL);
    if (answer.data) {
        CHECK_STR("iptv-app", answer.data->af_app_id);
        CHECK_STR("imsi-001010000000001", answer.data->supi);
        CHECK_STR("iptv", answer.data->dnn);
        CHECK_INT(2, count_ctrls(answer.data));
        CHECK(ctrl_of(answer.data, "channel 1") != NULL);
        CHECK(ctrl_of(answer.data, "channel 1") &&
                ctrl_of(answer.data, "channel 1")->acc_status == OpenAPI_access_right_status_FULLY_ALLOWED);
        CHECK(ctrl_of(answer.data, "2") && ctrl_of(answer.data, "2")->acc_status == OpenAPI_access_right_status_NO_ALLOWED);
        /* the URI of the resource is in the answer to a GET only */
        CHECK(answer.data->res_uri == NULL);
    }
    udr_iptv_answer_clear(&answer);

    /* the same identifier again replaces all the properties */
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, put("iptv-1",
                CONFIG("\"interGroupId\":\"group-a\"", "", "\"only\":" MAC_V4("232.9.9.9")), &answer));
    CHECK(!answer.created);
    CHECK(answer.data && answer.data->supi == NULL && answer.data->dnn == NULL);
    CHECK(answer.data && !strcmp(answer.data->inter_group_id, "group-a"));
    CHECK_INT(1, count_ctrls(answer.data));
    CHECK(ctrl_of(answer.data, "channel 1") == NULL && ctrl_of(answer.data, "only") != NULL);
    udr_iptv_answer_clear(&answer);
}

/*
 * TS 29.519 V19.9.0 clause 6.4.2.9: “Either "supi" or "interGroupId" shall be included.” (case 0d802e197325)
 * TS 29.519 V19.9.0 clause 6.4.2.9: “Identifies a list of multicast address access control information.” (case 0d802e197325)
 * TS 29.519 V19.9.0 clause 6.2.12.2: “To enable the value to be used as part of a URI, the string shall only contain allowed characters according to the "lower-with-hyphen" naming convention defined in clause 5.1.3 of 3GPP TS 29.501 [5].” (case 0d802e197325)
 * What is not an IPTV configuration is refused with a 400 and nothing is stored: neither a SUPI nor a group, both of them,
 * no multicast address access control, and an identifier that cannot be used in a URI.
 */
static void test_0d802e197325_an_iptv_configuration_that_is_not_one_is_refused(void)
{
    udr_iptv_answer_t answer;

    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, put("bad-1", CONFIG("\"dnn\":\"iptv\"", "", "\"1\":" MAC_V4("232.1.1.1")),
                &answer));
    CHECK_STR("MANDATORY_IE_MISSING", answer.cause);
    udr_iptv_answer_clear(&answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, put("bad-2",
                CONFIG("\"supi\":\"imsi-001010000000001\",\"interGroupId\":\"group-a\"", "", "\"1\":" MAC_V4("232.1.1.1")),
                &answer));
    CHECK_STR("MANDATORY_IE_INCORRECT", answer.cause);
    udr_iptv_answer_clear(&answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, put("bad-3", CONFIG("\"supi\":\"imsi-001010000000001\"", "", ""), &answer));
    udr_iptv_answer_clear(&answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, put("Bad_4", CONFIG("\"supi\":\"imsi-001010000000001\"", "",
                    "\"1\":" MAC_V4("232.1.1.1")), &answer));
    udr_iptv_answer_clear(&answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, put("bad--5", CONFIG("\"supi\":\"imsi-001010000000001\"", "",
                    "\"1\":" MAC_V4("232.1.1.1")), &answer));
    udr_iptv_answer_clear(&answer);

    /* none of them was stored */
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, patch("bad-1", "{\"multiAccCtrls\":{\"1\":" MAC_V4("232.1.1.1") "}}", &answer));
    udr_iptv_answer_clear(&answer);
}

/*
 * TS 29.519 V19.9.0 clause 6.2.11.3.1: “The UDR shall return only Individual IPTV Configuration resource(s) that match one of the provided DNN(s).” (case 0d802e197325)
 * TS 29.519 V19.9.0 clause 6.2.11.3.1: “The UDR shall return only Individual IPTV Configuration resource(s) that match one of the provided SUPI(s).” (case 0d802e197325)
 * TS 29.519 V19.9.0 clause 6.2.11.3.1: “The UDR shall return an Individual IPTV Configuration resource for each matched configurationId.” (case 0d802e197325)
 * TS 29.519 V19.9.0 clause 6.4.2.9: “It shall only be included in the HTTP GET response.” (case 0d802e197325)
 * The GET of the IPTV Configurations answers the configurations that match the query, each with the URI of its resource and
 * the multicast address access control that it holds.
 */
static void test_0d802e197325_a_get_answers_the_configurations_that_match(void)
{
    udr_iptv_answer_t answer;

    udr_iptv_config_final();
    udr_iptv_config_init();
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, put("iptv-a", CONFIG("\"supi\":\"imsi-001010000000001\"",
                    "\"dnn\":\"iptv\",\"snssai\":{\"sst\":1,\"sd\":\"000001\"},", "\"1\":" MAC_V4("232.1.1.1")), &answer));
    udr_iptv_answer_clear(&answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, put("iptv-b", CONFIG("\"supi\":\"imsi-001010000000002\"",
                    "\"dnn\":\"other\",\"snssai\":{\"sst\":2},", "\"1\":" MAC_V4("232.2.2.2")), &answer));
    udr_iptv_answer_clear(&answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, put("iptv-c", CONFIG("\"interGroupId\":\"group-a\"", "\"dnn\":\"iptv\",",
                    "\"1\":" MAC_V4("232.3.3.3") ",\"2\":" MAC_V4("232.3.3.4")), &answer));
    udr_iptv_answer_clear(&answer);

    /* by configurationId, with the URI of each resource and without anything of the others */
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, get("iptv-a,iptv-c", NULL, NULL, NULL, NULL, &answer));
    CHECK(answer.list && answer.list->count == 2);
    CHECK(listed(&answer, RES_URI_BASE "/iptv-a") != NULL && listed(&answer, RES_URI_BASE "/iptv-c") != NULL);
    CHECK(listed(&answer, RES_URI_BASE "/iptv-c") && count_ctrls(listed(&answer, RES_URI_BASE "/iptv-c")) == 2);
    udr_iptv_answer_clear(&answer);

    /* by DNN: one of the DNNs; a resource without the attribute does not match */
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, get(NULL, "iptv", NULL, NULL, NULL, &answer));
    CHECK(answer.list && answer.list->count == 2);
    CHECK(listed(&answer, RES_URI_BASE "/iptv-b") == NULL);
    udr_iptv_answer_clear(&answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, get(NULL, "iptv,other", NULL, NULL, NULL, &answer));
    CHECK(answer.list && answer.list->count == 3);
    udr_iptv_answer_clear(&answer);

    /* by slice (the query value is a JSON array of Snssai), by SUPI, by group */
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, get(NULL, NULL, "[{\"sst\":1,\"sd\":\"000001\"}]", NULL, NULL, &answer));
    CHECK(answer.list && answer.list->count == 1 && listed(&answer, RES_URI_BASE "/iptv-a"));
    udr_iptv_answer_clear(&answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, get(NULL, NULL, "[{\"sst\":1},{\"sst\":2}]", NULL, NULL, &answer));
    CHECK(answer.list && answer.list->count == 1 && listed(&answer, RES_URI_BASE "/iptv-b"));
    udr_iptv_answer_clear(&answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, get(NULL, NULL, NULL, "imsi-001010000000002", NULL, &answer));
    CHECK(answer.list && answer.list->count == 1 && listed(&answer, RES_URI_BASE "/iptv-b"));
    udr_iptv_answer_clear(&answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, get(NULL, NULL, NULL, NULL, "group-a,group-z", &answer));
    CHECK(answer.list && answer.list->count == 1 && listed(&answer, RES_URI_BASE "/iptv-c"));
    udr_iptv_answer_clear(&answer);

    /* all the parameters of a query must match: the DNN and the SUPI of the same resource, not of two */
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, get(NULL, "iptv", NULL, "imsi-001010000000002", NULL, &answer));
    CHECK(answer.list && answer.list->count == 0);
    udr_iptv_answer_clear(&answer);

    /* a configuration that does not exist is not an error: the array is empty */
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, get("iptv-z", NULL, NULL, NULL, NULL, &answer));
    CHECK(answer.list && answer.list->count == 0);
    udr_iptv_answer_clear(&answer);
}

/*
 * TS 29.519 V19.9.0 clause 6.2.11.3.1: “NOTE: At least one of the above attributes shall be provided.” (case 0d802e197325)
 * TS 29.519 V19.9.0 clause 6.2.11.3.1: “NOTE: The "inter-group-ids" and the "supis" query parameters represent mutually exclusive resource properties, i.e., if both query parameters are simultaneously present in the same request, the search will not match any resource.” (case 0d802e197325)
 * A query with no parameter is refused with a 400; a query for SUPIs and groups at once matches nothing.
 */
static void test_0d802e197325_a_get_needs_a_parameter_and_supis_and_groups_exclude_each_other(void)
{
    udr_iptv_answer_t answer;

    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, get(NULL, NULL, NULL, NULL, NULL, &answer));
    CHECK(answer.list == NULL);
    udr_iptv_answer_clear(&answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, get(NULL, NULL, "not json", NULL, NULL, &answer));
    udr_iptv_answer_clear(&answer);

    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, get(NULL, NULL, NULL, "imsi-001010000000001", "group-a", &answer));
    CHECK(answer.list && answer.list->count == 0);
    udr_iptv_answer_clear(&answer);
}

/*
 * TS 29.519 V19.9.0 clause 6.2.12.3.3: “The IPTV configuration related data to be updated in the UDR.” (case 0d802e197325)
 * TS 29.519 V19.9.0 clause 6.2.12.3.3: “The resource has been successfully updated.” (case 0d802e197325)
 * TS 29.522 V19.7.0 clause 5.9.2.3.4: “Identifies a list of multicast address access control information. Any string value can be used as a key of the map.” (case 0d802e197325)
 * The PATCH changes the entries of the map that it names: one that has a value is put (a new one or a new value for the
 * key), one that is null is removed, and the other entries stay; the answer has the data as stored.
 */
static void test_0d802e197325_a_patch_changes_the_entries_that_it_names(void)
{
    udr_iptv_answer_t answer;

    udr_iptv_config_final();
    udr_iptv_config_init();
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, put("iptv-p", CONFIG("\"supi\":\"imsi-001010000000001\"", "",
                    "\"1\":" MAC_V4("232.1.1.1") ",\"2\":" MAC_V4("232.1.1.2")), &answer));
    udr_iptv_answer_clear(&answer);

    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, patch("iptv-p",
                "{\"multiAccCtrls\":{\"2\":" MAC_V4_NO("232.1.1.2") ",\"3\":" MAC_V4("232.1.1.3") ",\"1\":null}}", &answer));
    CHECK_INT(2, count_ctrls(answer.data));
    CHECK(ctrl_of(answer.data, "1") == NULL);
    CHECK(ctrl_of(answer.data, "2") && ctrl_of(answer.data, "2")->acc_status == OpenAPI_access_right_status_NO_ALLOWED);
    CHECK(ctrl_of(answer.data, "3") != NULL);
    CHECK_STR("imsi-001010000000001", answer.data ? answer.data->supi : NULL);
    CHECK_STR("iptv-app", answer.data ? answer.data->af_app_id : NULL);
    udr_iptv_answer_clear(&answer);

    /* what is held is what the answer said */
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, get("iptv-p", NULL, NULL, NULL, NULL, &answer));
    CHECK(answer.list && answer.list->count == 1);
    CHECK(listed(&answer, RES_URI_BASE "/iptv-p") && count_ctrls(listed(&answer, RES_URI_BASE "/iptv-p")) == 2);
    udr_iptv_answer_clear(&answer);

    /* the map keeps one entry at least: a PATCH that would empty it changes nothing */
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, patch("iptv-p", "{\"multiAccCtrls\":{\"2\":null,\"3\":null}}", &answer));
    udr_iptv_answer_clear(&answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, get("iptv-p", NULL, NULL, NULL, NULL, &answer));
    CHECK(listed(&answer, RES_URI_BASE "/iptv-p") && count_ctrls(listed(&answer, RES_URI_BASE "/iptv-p")) == 2);
    udr_iptv_answer_clear(&answer);

    /* a resource that is not there */
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, patch("iptv-none", "{\"multiAccCtrls\":{\"1\":" MAC_V4("232.1.1.1") "}}", &answer));
    udr_iptv_answer_clear(&answer);
}

/*
 * TS 29.519 V19.9.0 clause 6.2.12.3.2: “The resource was deleted successfully.” (case 0d802e197325)
 * The DELETE removes the Individual IPTV Configuration resource (204); one that is not there is a 404.
 */
static void test_0d802e197325_a_delete_removes_the_iptv_configuration(void)
{
    udr_iptv_answer_t answer;

    udr_iptv_config_final();
    udr_iptv_config_init();
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, put("iptv-d", CONFIG("\"supi\":\"imsi-001010000000001\"", "",
                    "\"1\":" MAC_V4("232.1.1.1")), &answer));
    udr_iptv_answer_clear(&answer);

    udr_iptv_config_delete("iptv-d", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NO_CONTENT, answer.status);
    udr_iptv_answer_clear(&answer);
    udr_iptv_config_delete("iptv-d", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, answer.status);
    udr_iptv_answer_clear(&answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, get("iptv-d", NULL, NULL, NULL, NULL, &answer));
    CHECK(answer.list && answer.list->count == 0);
    udr_iptv_answer_clear(&answer);
}

/*
 * TS 29.519 V19.9.0 clause 6.2.12.3.1: “The IPTV configuration data to be stored in the UDR.” (case 0d802e197325)
 * TS 29.519 V19.9.0 clause 6.2.12.3.1: “Contains the URI of the newly created resource, according to the structure: {apiRoot}/nudr-dr/<apiVersion>/application-data/iptvConfigData/{configurationId}” (case 0d802e197325)
 * TS 29.519 V19.9.0 clause 6.2.11.3.1: “Each element identifies a configurationId, i.e. an Individual IPTV Configuration resource.” (case 0d802e197325)
 * The resources on the wire: PUT, PATCH and DELETE on application-data/iptvConfigData/{configurationId} with the
 * IptvConfigData or the IptvConfigDataPatch as body, and GET on application-data/iptvConfigData with the query parameters
 * config-ids, dnns, snssais, supis and inter-group-ids, whose answer is an array of IptvConfigData.
 */
static void test_0d802e197325_the_resources_are_on_the_wire(void)
{
    ogs_sbi_message_t message, parsed;
    ogs_sbi_request_t *request;
    ogs_sbi_response_t *response;
    OpenAPI_iptv_config_data_t *data;
    OpenAPI_iptv_config_data_patch_t *patch_data;
    udr_iptv_answer_t answer;

    ogs_local_conf()->time.message.duration = ogs_time_from_sec(10);

    /* PUT {apiRoot}/nudr-dr/v1/application-data/iptvConfigData/iptv-w */
    data = data_of(CONFIG("\"supi\":\"imsi-001010000000001\"", "", "\"1\":" MAC_V4("232.1.1.1")));
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_PUT;
    message.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_nudr_dr);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_APPLICATION_DATA;
    message.h.resource.component[1] = (char *)OGS_SBI_RESOURCE_NAME_IPTV_CONFIG_DATA;
    message.h.resource.component[2] = (char *)"iptv-w";
    message.IptvConfigData = data;
    request = ogs_sbi_build_request(&message);
    CHECK(request != NULL);
    OpenAPI_iptv_config_data_free(data);
    if (!request) return;
    CHECK(request->http.content && strstr(request->http.content, "\"multiAccCtrls\""));
    ogs_sbi_header_free(&request->h);
    memset(&request->h, 0, sizeof(request->h));
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_PUT);
    request->h.uri = ogs_strdup("/nudr-dr/v1/application-data/iptvConfigData/iptv-w");
    CHECK_INT(OGS_OK, ogs_sbi_parse_request(&parsed, request));
    CHECK_STR("application-data", parsed.h.resource.component[0]);
    CHECK_STR("iptvConfigData", parsed.h.resource.component[1]);
    CHECK_STR("iptv-w", parsed.h.resource.component[2]);
    CHECK(parsed.IptvConfigData != NULL && parsed.IptvConfigDataPatch == NULL);
    if (parsed.IptvConfigData) {
        udr_iptv_config_put(parsed.h.resource.component[2], parsed.IptvConfigData, &answer);
        CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);

        /* the 201 and its reading by the consumer */
        ogs_sbi_message_free(&parsed);
        memset(&message, 0, sizeof(message));
        message.IptvConfigData = answer.data;
        response = ogs_sbi_build_response(&message, OGS_SBI_HTTP_STATUS_CREATED);
        CHECK(response != NULL);
        if (response) {
            response->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_PUT);
            response->h.uri = ogs_strdup("http://udr.example/nudr-dr/v1/application-data/iptvConfigData/iptv-w");
            CHECK_INT(OGS_OK, ogs_sbi_parse_response(&parsed, response));
            CHECK(parsed.IptvConfigData != NULL);
            CHECK_INT(1, count_ctrls(parsed.IptvConfigData));
            ogs_sbi_response_free(response);
        }
        udr_iptv_answer_clear(&answer);
    }
    ogs_sbi_message_free(&parsed);
    ogs_sbi_request_free(request);

    /* PATCH with the merge patch as body */
    patch_data = patch_of("{\"multiAccCtrls\":{\"1\":null,\"2\":" MAC_V4("232.5.5.5") "}}");
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_PATCH;
    message.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_nudr_dr);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_APPLICATION_DATA;
    message.h.resource.component[1] = (char *)OGS_SBI_RESOURCE_NAME_IPTV_CONFIG_DATA;
    message.h.resource.component[2] = (char *)"iptv-w";
    message.IptvConfigDataPatch = patch_data;
    message.http.content_type = (char *)"application/merge-patch+json";
    request = ogs_sbi_build_request(&message);
    CHECK(request != NULL);
    OpenAPI_iptv_config_data_patch_free(patch_data);
    if (!request) return;
    CHECK(request->http.content && strstr(request->http.content, "\"1\":null"));
    ogs_sbi_header_free(&request->h);
    memset(&request->h, 0, sizeof(request->h));
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_PATCH);
    request->h.uri = ogs_strdup("/nudr-dr/v1/application-data/iptvConfigData/iptv-w");
    CHECK_INT(OGS_OK, ogs_sbi_parse_request(&parsed, request));
    CHECK(parsed.IptvConfigDataPatch != NULL && parsed.IptvConfigData == NULL);
    if (parsed.IptvConfigDataPatch) {
        udr_iptv_config_patch(parsed.h.resource.component[2], parsed.IptvConfigDataPatch, &answer);
        CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
        CHECK(answer.data && ctrl_of(answer.data, "1") == NULL && ctrl_of(answer.data, "2") != NULL);
        udr_iptv_answer_clear(&answer);
    }
    ogs_sbi_message_free(&parsed);
    ogs_sbi_request_free(request);

    /* GET with the query parameters */
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_GET;
    message.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_nudr_dr);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_APPLICATION_DATA;
    message.h.resource.component[1] = (char *)OGS_SBI_RESOURCE_NAME_IPTV_CONFIG_DATA;
    message.param.config_ids = (char *)"iptv-w,iptv-x";
    message.param.dnns = (char *)"iptv";
    message.param.snssais = (char *)"[{\"sst\":1}]";
    message.param.supis = (char *)"imsi-001010000000001";
    message.param.inter_group_ids = (char *)"group-a";
    message.param.supp_feat = (char *)"3";
    request = ogs_sbi_build_request(&message);
    CHECK(request != NULL);
    if (!request) return;
    ogs_sbi_header_free(&request->h);
    memset(&request->h, 0, sizeof(request->h));
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_GET);
    request->h.uri = ogs_strdup("/nudr-dr/v1/application-data/iptvConfigData");
    CHECK_INT(OGS_OK, ogs_sbi_parse_request(&parsed, request));
    CHECK_STR("iptvConfigData", parsed.h.resource.component[1]);
    CHECK(parsed.h.resource.component[2] == NULL);
    CHECK_STR("iptv-w,iptv-x", parsed.param.config_ids);
    CHECK_STR("iptv", parsed.param.dnns);
    CHECK_STR("[{\"sst\":1}]", parsed.param.snssais);
    CHECK_STR("imsi-001010000000001", parsed.param.supis);
    CHECK_STR("group-a", parsed.param.inter_group_ids);
    CHECK_STR("3", parsed.param.supp_feat);
    ogs_sbi_message_free(&parsed);
    ogs_sbi_request_free(request);

    /* the answer is an array, read back by the consumer */
    {
        udr_iptv_query_t query;

        memset(&query, 0, sizeof(query));
        query.config_ids = "iptv-w";
        query.res_uri_base = RES_URI_BASE;
        udr_iptv_config_query(&query, &answer);
        CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
        memset(&message, 0, sizeof(message));
        message.IptvConfigDataList = answer.list;
        response = ogs_sbi_build_response(&message, OGS_SBI_HTTP_STATUS_OK);
        CHECK(response != NULL);
        if (response) {
            CHECK(response->http.content && response->http.content[0] == '[');
            response->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_GET);
            response->h.uri = ogs_strdup("http://udr.example/nudr-dr/v1/application-data/iptvConfigData");
            CHECK_INT(OGS_OK, ogs_sbi_parse_response(&parsed, response));
            CHECK(parsed.IptvConfigDataList != NULL && parsed.IptvConfigDataList->count == 1);
            ogs_sbi_message_free(&parsed);
            ogs_sbi_response_free(response);
        }
        udr_iptv_answer_clear(&answer);
    }
}

int main(void)
{
    char dir[] = "/tmp/udr-iptv-config-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "udr-iptv-config", "-c", path, NULL };

    if (!mkdtemp(dir)) return 2;
    snprintf(path, sizeof(path), "%s/udr.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return 2;
    fputs("logger:\n  level: error\nudr:\n  sbi:\n    server:\n      - address: 127.0.0.20\n        port: 7777\n", fp);
    fclose(fp);
    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot initialise the application\n");
        return 2;
    }
    unlink(path);
    rmdir(dir);

    udr_context_init();
    if (udr_context_parse_config() != OGS_OK) {
        fprintf(stderr, "FAIL: the UDR configuration is not accepted\n");
        return 2;
    }
    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_ERROR);
    ogs_sbi_message_init(32, 32);

    test_0d802e197325_a_put_stores_the_iptv_configuration();
    test_0d802e197325_an_iptv_configuration_that_is_not_one_is_refused();
    test_0d802e197325_a_get_answers_the_configurations_that_match();
    test_0d802e197325_a_get_needs_a_parameter_and_supis_and_groups_exclude_each_other();
    test_0d802e197325_a_patch_changes_the_entries_that_it_names();
    test_0d802e197325_a_delete_removes_the_iptv_configuration();
    test_0d802e197325_the_resources_are_on_the_wire();

    ogs_sbi_message_final();
    udr_context_final();
    printf("udr-iptv-config: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
