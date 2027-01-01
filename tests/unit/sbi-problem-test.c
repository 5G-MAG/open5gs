/*
 * 5G-MAG Reference Tools
 *
 * This file is part of Open5GS.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */


/* The error responses that the library writes */

#include "ogs-sbi.h"

static int failures = 0;
static int checks = 0;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

static cJSON *body = NULL;
static char originator[64];

static bool fake_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    const char *value = ogs_sbi_header_find(response->http.headers, OGS_SBI_SERVER);

    snprintf(originator, sizeof(originator), "%s", value ? value : "");
    cJSON_Delete(body);
    body = cJSON_Parse(response->http.content);
    CHECK(body && ogs_sbi_json_get(body, "status")->valueint == response->status);
    ogs_sbi_response_free(response);
    return true;
}

static ogs_sbi_server_actions_t fake_actions = { .send_response = fake_send_response };
static ogs_sbi_server_t fake_server = { .scheme = OpenAPI_uri_scheme_http, .actions = &fake_actions };
static ogs_sbi_stream_common_t fake_stream = { .id = 1000, .server = &fake_server };

/* The invalidParams of the error, as "a b "; "none" if there are not */
static const char *params(const char *cause, const char *detail)
{
    static char text[256];
    const cJSON *list = NULL, *item = NULL;

    CHECK(ogs_sbi_server_send_error((ogs_sbi_stream_t *)&fake_stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, NULL, "Bad Request", detail, cause));
    list = ogs_sbi_json_get(body, "invalidParams");
    if (!list)
        return "none";
    text[0] = 0;
    cJSON_ArrayForEach(item, list)
        snprintf(text + strlen(text), sizeof(text) - strlen(text), "%s ", ogs_sbi_json_get_string(item, "param"));
    return text;
}

/* TS 29.500 V19.7.1 clause 6.10.8.2: the NF that the error comes from, which is not this one if there is a Via */
static void test_originator(void)
{
    ogs_sbi_nf_instance_t nf_instance = { .id = (char *)"1cb58eca", .nf_type = OpenAPI_nf_type_AMF };
    ogs_sbi_response_t *response = ogs_sbi_response_new();

    ogs_sbi_self()->nf_instance = &nf_instance;
    CHECK(ogs_sbi_server_send_error((ogs_sbi_stream_t *)&fake_stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, NULL, "Not Found", NULL, NULL));
    CHECK(!strcmp(originator, "AMF-1cb58eca"));
    nf_instance.fqdn = (char *)"scp.example";
    CHECK(ogs_sbi_server_send_error((ogs_sbi_stream_t *)&fake_stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, NULL, "Not Found", NULL, NULL));
    CHECK(!strcmp(originator, "AMF-1cb58eca"));
    nf_instance.nf_type = OpenAPI_nf_type_SCP;
    CHECK(ogs_sbi_server_send_error((ogs_sbi_stream_t *)&fake_stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, NULL, "Not Found", NULL, NULL));
    CHECK(!strcmp(originator, "SCP-scp.example"));

    response->status = OGS_SBI_HTTP_STATUS_NOT_FOUND;
    response->http.content = ogs_strdup("{\"status\":404}");
    ogs_sbi_header_set(response->http.headers, OGS_SBI_VIA, "2.0 SCP-other");
    CHECK(ogs_sbi_server_send_response((ogs_sbi_stream_t *)&fake_stream, response) && !originator[0]);
    ogs_sbi_self()->nf_instance = NULL;
}

int main(void)
{
    ogs_pkbuf_config_t config;

    ogs_core_initialize();
    ogs_pkbuf_default_init(&config);
    ogs_pkbuf_default_create(&config);
    ogs_sbi_message_init(8, 8);
    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_FATAL);

    test_originator();

    /*
     * TS 29.571 V19.8.0 Table 5.2.4.6-1: “If the invalid parameter is an attribute in a JSON body, this IE shall contain the attribute's name and shall be encoded as a JSON Pointer.”
     *
     * TS 29.571 V19.8.0 Table 5.2.4.6-1: “If the invalid parameter is a query parameter, this IE shall be formatted as the concatenation of the string "query: " plus the name of such query parameter.”
     *
     */

    CHECK(!strcmp(params("MANDATORY_IE_MISSING", "No [mbsSession.serviceType] nor [mbsSessionId]"), "/mbsSession/serviceType /mbsSessionId "));
    CHECK(!strcmp(params("OPTIONAL_IE_INCORRECT", "[expiryTime] is not a date-time"), "/expiryTime "));
    CHECK(!strcmp(params("MANDATORY_QUERY_PARAM_MISSING", "No [mbs-session-id]"), "query: mbs-session-id "));
    CHECK(!strcmp(params("MANDATORY_IE_INCORRECT", "No [a b], [] or ["), "none"));
    CHECK(!strcmp(params("MANDATORY_IE_MISSING", NULL), "none"));
    /* Only for the causes that need them */
    CHECK(!strcmp(params("SYSTEM_FAILURE", "[mbsSessionId]"), "none") && !strcmp(params(NULL, "[mbsSessionId]"), "none"));

    cJSON_Delete(body);
    ogs_sbi_message_final();
    ogs_pkbuf_default_destroy();
    ogs_core_terminate();

    printf("%s: %d checks, %d failures\n", failures ? "FAILED" : "OK", checks, failures);
    return failures ? 1 : 0;
}
