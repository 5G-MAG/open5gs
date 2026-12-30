/*
 * Unit test of the error answers of the SBI server of the library (lib/sbi/server.c), which every NF uses: an error that names the IE
 * or the query parameter at fault carries it in the invalidParams of the ProblemDetails.
 * Self-contained (its own main): it runs on its own with `meson test sbi-server-error`.
 *
 * The case ids are those of the board (ProjectTrackers board 84, function NEF, task #470, and function MB-SMF, task #868).
 */

#include <unistd.h>
#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

/* The stream an error is answered on: the server only records what it was given to send */
static struct {
    ogs_sbi_stream_common_t common;
} test_stream;
static ogs_sbi_server_t test_server;
static ogs_sbi_server_actions_t test_actions;
static int answer_status;
static char *answer_type, *answer_body;

static bool test_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    const char *type = ogs_sbi_header_get(response->http.headers, OGS_SBI_CONTENT_TYPE);

    answer_status = response->status;
    answer_type = type ? ogs_strdup(type) : NULL;
    answer_body = response->http.content ? ogs_strdup(response->http.content) : NULL;
    ogs_sbi_response_free(response);

    return true;
}

static void answer_reset(void)
{
    if (answer_type)
        ogs_free(answer_type);
    if (answer_body)
        ogs_free(answer_body);
    answer_type = answer_body = NULL;
    answer_status = 0;

    memset(&test_actions, 0, sizeof(test_actions));
    test_actions.send_response = test_send_response;
    memset(&test_server, 0, sizeof(test_server));
    test_server.actions = &test_actions;
    memset(&test_stream, 0, sizeof(test_stream));
    test_stream.common.server = &test_server;
}

/* The answer as a JSON document, NULL if there was none */
static cJSON *answer_json(void)
{
    return answer_body ? cJSON_Parse(answer_body) : NULL;
}

/* Whether the document \p want is what the ProblemDetails of the answer holds in the members \p want names */
static bool answer_has(const char *want)
{
    cJSON *got = answer_json(), *expected = cJSON_Parse(want), *member = NULL;
    bool same = got && expected;

    cJSON_ArrayForEach(member, expected) {
        cJSON *item = cJSON_GetObjectItemCaseSensitive(got, member->string);

        same = same && item && cJSON_Compare(item, member, true);
    }
    cJSON_Delete(got);
    cJSON_Delete(expected);

    return same;
}

/*
 * Cases 06fc8968b79c and ec1645ba2297 (NEF, MBSSession and MBSGroupMsgDelivery APIs) and c589b1b78d9e (MB-SMF): the NF answers with
 * the errors that table 5.2.7.2-1 of TS 29.500 lists, and those of its notes ask for the IE or the query parameter at fault in
 * invalidParams, which the library has to be able to put there. The name is encoded as TS 29.571 says.
 * TS 29.500 V19.7.1 clause 5.2.7.2: “NOTE 1: "invalidParams" attribute shall be included in the "ProblemDetails" data structure indicating unsupported, missing or incorrect IE(s) or query parameter(s) or 3gpp-Sbi-Discovery-* header(s).”
 * TS 29.571 V19.8.0 Table 5.2.4.6-1: “If the invalid parameter is an attribute in a JSON body, this IE shall contain the attribute's name and shall be encoded as a JSON Pointer.”
 * TS 29.571 V19.8.0 Table 5.2.4.6-1: “If the invalid parameter is a query parameter, this IE shall be formatted as the concatenation of the string "query: " plus the name of such query parameter.”
 */
static void test_error_names_the_invalid_param_06fc8968b79c(void)
{
    ogs_sbi_message_t message;

    /* an attribute of the body that is missing */
    answer_reset();
    CHECK(ogs_sbi_server_send_invalid_param((ogs_sbi_stream_t *)&test_stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, NULL,
            "Mandatory attribute missing", "serviceType", "MANDATORY_IE_MISSING", "/mbsSession/serviceType",
            "The attribute is mandatory"));
    CHECK(answer_status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(answer_type && !strcmp(answer_type, "application/problem+json"));
    CHECK(answer_has("{\"status\":400,\"title\":\"Mandatory attribute missing\",\"detail\":\"serviceType\","
            "\"cause\":\"MANDATORY_IE_MISSING\","
            "\"invalidParams\":[{\"param\":\"/mbsSession/serviceType\",\"reason\":\"The attribute is mandatory\"}]}"));

    /* a query parameter, and no reason: reason is optional */
    answer_reset();
    CHECK(ogs_sbi_server_send_invalid_param((ogs_sbi_stream_t *)&test_stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, NULL,
            "Unsupported query parameter", NULL, "INVALID_QUERY_PARAM", "query: filter", NULL));
    CHECK(answer_has("{\"status\":400,\"cause\":\"INVALID_QUERY_PARAM\",\"invalidParams\":[{\"param\":\"query: filter\"}]}"));
    {
        cJSON *doc = answer_json(), *params = cJSON_GetObjectItemCaseSensitive(doc, "invalidParams");

        CHECK(cJSON_GetArraySize(params) == 1 && !cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(params, 0), "reason"));
        CHECK(!cJSON_GetObjectItemCaseSensitive(doc, "detail"));
        cJSON_Delete(doc);
    }

    /* the type and the instance of the problem name the API and the resource, as in the other errors of the library */
    memset(&message, 0, sizeof(message));
    message.h.service.name = (char *)"3gpp-mbs-session";
    message.h.api.version = (char *)"v1";
    message.h.resource.component[0] = (char *)"mbs-sessions";
    answer_reset();
    CHECK(ogs_sbi_server_send_invalid_param((ogs_sbi_stream_t *)&test_stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, &message,
            "Invalid", NULL, "MANDATORY_IE_INCORRECT", "", NULL));
    CHECK(answer_has("{\"type\":\"/3gpp-mbs-session/v1\",\"instance\":\"/mbs-sessions\","
            "\"invalidParams\":[{\"param\":\"\"}]}"));

    /* the error without a parameter has no invalidParams */
    answer_reset();
    CHECK(ogs_sbi_server_send_error((ogs_sbi_stream_t *)&test_stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, NULL, "Not found", "x",
            "RESOURCE_URI_STRUCTURE_NOT_FOUND"));
    CHECK(answer_status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK(answer_has("{\"status\":404,\"cause\":\"RESOURCE_URI_STRUCTURE_NOT_FOUND\"}"));
    {
        cJSON *doc = answer_json();

        CHECK(!cJSON_GetObjectItemCaseSensitive(doc, "invalidParams"));
        cJSON_Delete(doc);
    }
    answer_reset();
}

/*
 * A request of \p method to \p service with the query parameters \p params (names, NULL at the end): whether the NF refuses it, and
 * what it answers.
 */
static bool refuses(const char *service, const char *method, const char **params)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    ogs_sbi_message_t message;
    bool refused;
    int i;

    memset(&message, 0, sizeof(message));
    message.h.service.name = (char *)service;
    message.h.method = (char *)method;
    for (i = 0; params && params[i]; i++)
        ogs_sbi_header_set(request->http.params, params[i], "1");

    answer_reset();
    refused = ogs_sbi_server_refuse_query_params((ogs_sbi_stream_t *)&test_stream, &message, request);
    ogs_sbi_request_free(request);
    return refused;
}

/*
 * The methods that change something in the MBS services refuse the query parameters that the API does not have, and name them in
 * invalidParams (a GET ignores them).
 * TS 29.500 V19.7.1 clause 5.2.9: “reject the request with a 400 Bad Request including a ProblemDetails IE with:”
 *
 * TS 29.500 V19.7.1 clause 5.2.9: “the cause attribute set to INVALID_QUERY_PARAM;”
 *
 * TS 29.500 V19.7.1 clause 5.2.9: “the invalidParams attribute indicating the unsupported query parameters;”
 */
static void test_the_unknown_query_parameters_of_the_mbs_services_are_refused(void)
{
    const char *one[] = { "a", NULL }, *two[] = { "a", "b", NULL }, *tmgi_list[] = { "tmgi-list", NULL };

    CHECK(refuses("namf-mbs-bc", OGS_SBI_HTTP_METHOD_DELETE, one));
    CHECK(answer_status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(answer_has("{\"status\":400,\"cause\":\"INVALID_QUERY_PARAM\",\"invalidParams\":[{\"param\":\"query: a\"}]}"));

    CHECK(refuses("npcf-mbspolicycontrol", OGS_SBI_HTTP_METHOD_POST, two));
    {
        cJSON *doc = answer_json(), *params = cJSON_GetObjectItemCaseSensitive(doc, "invalidParams");

        CHECK(answer_status == OGS_SBI_HTTP_STATUS_BAD_REQUEST && cJSON_GetArraySize(params) == 2);
        cJSON_Delete(doc);
    }
    CHECK(refuses("namf-mbs-comm", OGS_SBI_HTTP_METHOD_POST, one));
    CHECK(refuses("npcf-mbspolicyauth", OGS_SBI_HTTP_METHOD_PATCH, one));

    /* a GET ignores them, and a request without them is not refused */
    CHECK(!refuses("namf-mbs-bc", OGS_SBI_HTTP_METHOD_GET, one) && answer_status == 0);
    CHECK(!refuses("namf-mbs-bc", OGS_SBI_HTTP_METHOD_DELETE, NULL) && answer_status == 0);

    /* the only one that a method of the MBS services has: tmgi-list, in the deallocation of a TMGI */
    CHECK(!refuses("nmbsmf-tmgi", OGS_SBI_HTTP_METHOD_DELETE, tmgi_list) && answer_status == 0);
    CHECK(refuses("nmbsmf-tmgi", OGS_SBI_HTTP_METHOD_POST, tmgi_list));
    CHECK(refuses("nmbsmf-mbssession", OGS_SBI_HTTP_METHOD_DELETE, tmgi_list));

    /* the APIs that are not of MBS are left as they are */
    CHECK(!refuses("nsmf-pdusession", OGS_SBI_HTTP_METHOD_POST, one) && answer_status == 0);
    CHECK(!refuses("nudm-sdm", OGS_SBI_HTTP_METHOD_PATCH, one) && answer_status == 0);
}

int main(void)
{
    char dir[] = "/tmp/sbi-server-error-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "sbi-server-error", "-c", path, NULL };

    if (!mkdtemp(dir)) return 2;
    snprintf(path, sizeof(path), "%s/nf.yaml", dir);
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

    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_ERROR);
    ogs_sbi_message_init(32, 32);

    test_error_names_the_invalid_param_06fc8968b79c();
    test_the_unknown_query_parameters_of_the_mbs_services_are_refused();

    ogs_sbi_message_final();
    printf("sbi-server-error: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
