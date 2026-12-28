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

/* The 3gpp-Sbi-NF-Peer-Info header field of the requests and responses of an SMF with its MB-SMF, and of an SCP and a SEPP */

#include <unistd.h>

#include "ogs-app.h"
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

#define IS(expected) check(__LINE__, expected)

#define SMF_ID "1cb58eca-4e84-41ed-aa10-9f892634b770"
#define MB_SMF_ID "2cb58eca-4e84-41ed-aa10-9f892634b770"
#define PCF_ID "3cb58eca-4e84-41ed-aa10-9f892634b770"
#define AMF_ID "4cb58eca-4e84-41ed-aa10-9f892634b770"
#define ANOTHER_ID "5cb58eca-4e84-41ed-aa10-9f892634b770"
#define PCF "http://127.0.0.2:7777"
#define PEER_INFO OGS_SBI_CUSTOM_NF_PEER_INFO

static char last[512];

static void check(int line, const char *expected)
{
    checks++;
    if (strcmp(last, expected)) {
        failures++;
        fprintf(stderr, "FAIL %s:%d: [%s] is not [%s]\n", __FILE__, line, last, expected);
    }
}

static void keep(ogs_hash_t *headers)
{
    const char *value = ogs_sbi_header_find(headers, PEER_INFO);

    snprintf(last, sizeof(last), "%s", value ? value : "none");
}

static ogs_sbi_request_t *request_to(const char *uri, const char *name, const char *value)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();

    ogs_assert(request);
    request->h.method = ogs_strdup("POST");
    request->h.uri = ogs_strdup(uri);
    if (name)
        ogs_sbi_header_set(request->http.headers, name, value);
    return request;
}

/* === Requests === */

static void ask(const char *root, const char *uri, const char *name, const char *value)
{
    ogs_sbi_request_t *request = request_to(uri, name, value);

    ogs_sbi_peer_info_add(ogs_sbi_client_from_uri(root), request);
    keep(request->http.headers);
    ogs_sbi_request_free(request);
}

static ogs_sbi_nf_instance_t *add_nf(const char *id, OpenAPI_nf_type_e nf_type, OpenAPI_service_name_e name, const char *root)
{
    ogs_sbi_nf_instance_t *nf_instance = ogs_sbi_nf_instance_add();
    ogs_sbi_nf_service_t *nf_service = NULL;

    ogs_sbi_nf_instance_set_id(nf_instance, (char *)id);
    ogs_sbi_nf_instance_set_type(nf_instance, nf_type);
    nf_service = ogs_sbi_nf_service_add(nf_instance, (char *)"1", name, OpenAPI_uri_scheme_http);
    OGS_SBI_SETUP_CLIENT(nf_service, ogs_sbi_client_from_uri(root));
    return nf_instance;
}

/* TS 29.500 V19.7.1 clause 5.2.3.2.21: “The header shall contain the source peer information, and should contain the destination peer information if
 * available.” */
static void test_requests(void)
{
    ogs_sbi_nf_instance_t *another = NULL;
    ogs_sbi_request_t *request = NULL;

    ask(PCF, PCF "/npcf-smpolicycontrol/v1/sm-policies", NULL, NULL);
    IS("srcinst=" SMF_ID "; dstinst=" PCF_ID);
    ask("http://127.0.0.3:80", "http://127.0.0.3:80/a", NULL, NULL);
    IS("srcinst=" SMF_ID);
    ask("http://nrf.example:80", "http://nrf.example:80/nnrf-disc/v1/nf-instances", NULL, NULL);
    IS("srcinst=" SMF_ID "; dstfqdn=nrf.example");

    /* The MB-SMF, for its services, its profile, and when it says so */
    ask(PCF, PCF "/npcf-mbspolicycontrol/v1/mbs-policies", NULL, NULL);
    IS("srcinst=" MB_SMF_ID);
    ask("http://nrf.example:80", "http://nrf.example:80/nnrf-nfm/v1/nf-instances/" MB_SMF_ID, NULL, NULL);
    IS("srcinst=" MB_SMF_ID "; dstfqdn=nrf.example");
    request = request_to("http://127.0.0.3:80/a", NULL, NULL);
    ogs_sbi_peer_info_set_source(request, ogs_sbi_self()->collocated_instance);
    ogs_sbi_peer_info_add(ogs_sbi_client_from_uri("http://127.0.0.3:80"), request);
    keep(request->http.headers);
    IS("srcinst=" MB_SMF_ID);

    /* Sent again to another NF */
    ogs_free(request->h.uri);
    request->h.uri = ogs_strdup(PCF "/npcf-smpolicycontrol/v1/sm-policies");
    ogs_sbi_peer_info_add(ogs_sbi_client_from_uri(PCF), request);
    keep(request->http.headers);
    IS("srcinst=" MB_SMF_ID "; dstinst=" PCF_ID);
    ogs_sbi_request_free(request);

    /* Two NFs with the same address: the service tells which one it is */
    another = add_nf(ANOTHER_ID, OpenAPI_nf_type_BSF, OpenAPI_service_name_nbsf_management, PCF);
    ask(PCF, PCF "/npcf-smpolicycontrol/v1/sm-policies", NULL, NULL);
    IS("srcinst=" SMF_ID "; dstinst=" PCF_ID);
    ask(PCF, PCF "/nbsf-management/v1/pcfBindings", NULL, NULL);
    IS("srcinst=" SMF_ID "; dstinst=" ANOTHER_ID);
    ask(PCF, PCF "/notify", NULL, NULL);
    IS("srcinst=" SMF_ID);
    ogs_sbi_nf_instance_remove(another);
    ask(PCF, PCF "/notify", NULL, NULL);
    IS("srcinst=" SMF_ID "; dstinst=" PCF_ID);

    /* Through the SCP */
    ogs_assert(ogs_sbi_self()->scp_instance);
    OGS_SBI_SETUP_CLIENT(ogs_sbi_self()->scp_instance, ogs_sbi_client_from_uri("http://scp.example:80"));
    ask("http://scp.example:80", "http://scp.example:80/npcf-smpolicycontrol/v1/sm-policies", NULL, NULL);
    IS("srcinst=" SMF_ID "; dstscp=SCP-scp.example");
    ask("http://scp.example:80", "http://scp.example:80/npcf-smpolicycontrol/v1/sm-policies", OGS_SBI_CUSTOM_TARGET_APIROOT, PCF);
    IS("srcinst=" SMF_ID "; dstinst=" PCF_ID "; dstscp=SCP-scp.example");
    ask("http://scp.example:80", "http://scp.example:80/npcf-smpolicycontrol/v1/sm-policies",
            OGS_SBI_CUSTOM_DISCOVERY_TARGET_NF_INSTANCE_ID, ANOTHER_ID);
    IS("srcinst=" SMF_ID "; dstinst=" ANOTHER_ID "; dstscp=SCP-scp.example");

    /* An AF that is not of the operator */
    ogs_sbi_client_from_uri("http://af.example:80")->is_untrusted = true;
    ask("http://af.example:80", "http://af.example:80/notify", NULL, NULL);
    IS("none");
}

/* === Responses === */

static bool fake_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    keep(response->http.headers);
    ogs_sbi_response_free(response);
    return true;
}

static ogs_sbi_server_actions_t fake_actions = { .send_response = fake_send_response };
static ogs_sbi_server_t fake_server = { .scheme = OpenAPI_uri_scheme_http, .actions = &fake_actions };

/* relayed: the peer information of the response of another NF, "" if it has none; NULL if the response is of this NF */
static void answer(const char *uri, const char *peer_info, const char *relayed)
{
    ogs_sbi_request_t *request = request_to(uri, peer_info ? PEER_INFO : NULL, peer_info);
    ogs_sbi_stream_common_t stream = { .id = 1000, .server = &fake_server, .request = request };
    ogs_sbi_response_t *response = ogs_sbi_response_new();

    response->status = relayed ? OGS_SBI_HTTP_STATUS_NOT_FOUND : OGS_SBI_HTTP_STATUS_OK;
    if (relayed && *relayed)
        ogs_sbi_header_set(response->http.headers, PEER_INFO, relayed);
    if (relayed)
        ogs_sbi_peer_info_relay_response((ogs_sbi_stream_t *)&stream, response);
    CHECK(ogs_sbi_server_send_response((ogs_sbi_stream_t *)&stream, response));
    ogs_sbi_request_free(request);
}

static void test_responses(void)
{
    answer("/nsmf-pdusession/v1/sm-contexts", "srcinst=" AMF_ID "; dstinst=" SMF_ID, NULL);
    IS("srcinst=" SMF_ID "; dstinst=" AMF_ID);
    answer("/nsmf-pdusession/v1/sm-contexts", NULL, NULL);
    IS("srcinst=" SMF_ID);
    answer("/nmbsmf-tmgi/v1/tmgi", NULL, NULL);
    IS("srcinst=" MB_SMF_ID);
    /* It is the one that the request says, if it is here */
    answer("/a", "srcinst=" AMF_ID ";dstinst=" MB_SMF_ID, NULL);
    IS("srcinst=" MB_SMF_ID "; dstinst=" AMF_ID);
    answer("/nsmf-pdusession/v1/sm-contexts", "srcinst=" AMF_ID "; dstinst=" ANOTHER_ID "; dstservinst=1", NULL);
    IS("srcinst=" SMF_ID "; dstinst=" AMF_ID);
    /* As the second example of the clause is written */
    answer("/nsmf-pdusession/v1/sm-contexts", "srcinst=" AMF_ID "; srcservinst=a; srcscp=SCP-scp.example; dstfqdn= smf.example", NULL);
    IS("srcinst=" SMF_ID "; srcfqdn=smf.example; dstinst=" AMF_ID "; dstservinst=a; dstscp=SCP-scp.example");
    answer("/nsmf-pdusession/v1/sm-contexts", "srcinst; ;=; x=y;", NULL);
    IS("srcinst=" SMF_ID);

    fake_server.interface = (char *)OGS_SBI_INTERFACE_NAME_NORTHBOUND;
    answer("/a", NULL, NULL);
    IS("none");
    fake_server.interface = NULL;
}

/* === SCP and SEPP === */

static void relay(const char *peer_info, const char *next_hop, const char *producer_id)
{
    ogs_sbi_request_t *request = request_to(PCF "/npcf-smpolicycontrol/v1/sm-policies", peer_info ? PEER_INFO : NULL, peer_info);

    ogs_sbi_peer_info_relay_request(ogs_sbi_client_from_uri(next_hop), producer_id, request);
    ogs_sbi_peer_info_add(ogs_sbi_client_from_uri(next_hop), request);
    keep(request->http.headers);
    ogs_sbi_request_free(request);
}

static void test_proxies(void)
{
    ogs_sbi_nf_instance_t *self = ogs_sbi_self()->nf_instance;
    ogs_sbi_nf_instance_t scp = { .id = (char *)ANOTHER_ID, .nf_type = OpenAPI_nf_type_SCP, .fqdn = (char *)"this.example" };

    ogs_sbi_self()->nf_instance = &scp;
    relay("srcinst=" AMF_ID "; srcscp=SCP-before.example; dstinst=" SMF_ID "; dstservinst=a; dstscp=SCP-this.example", PCF, PCF_ID);
    IS("srcinst=" AMF_ID "; srcscp=SCP-this.example; dstinst=" PCF_ID);
    relay("srcinst=" AMF_ID "; dstinst=" PCF_ID "; dstservinst=a", "http://scp.example:80", PCF_ID);
    IS("srcinst=" AMF_ID "; srcscp=SCP-this.example; dstinst=" PCF_ID "; dstservinst=a; dstscp=SCP-scp.example");
    relay(NULL, PCF, PCF_ID);
    IS("none");
    /* A request of its own */
    ask(PCF, PCF "/npcf-smpolicycontrol/v1/sm-policies", NULL, NULL);
    IS("srcinst=" ANOTHER_ID "; srcscp=SCP-this.example; dstinst=" PCF_ID);

    answer("/a", "srcinst=" AMF_ID "; srcscp=SCP-before.example", "srcinst=" PCF_ID "; dstinst=" AMF_ID "; dstscp=SCP-this.example");
    IS("srcinst=" PCF_ID "; srcscp=SCP-this.example; dstinst=" AMF_ID "; dstscp=SCP-before.example");
    answer("/a", "srcinst=" AMF_ID, "");
    IS("none");
    /* TS 29.500 V19.7.1 clause 6.13.3.2: “the SCP and SEPP should insert the header in the response with source peer info containing the information
     * of the SCP or SEPP” */
    answer("/a", "srcinst=" AMF_ID "; dstinst=" PCF_ID, NULL);
    IS("srcinst=" ANOTHER_ID "; srcscp=SCP-this.example; dstinst=" AMF_ID);

    scp.nf_type = OpenAPI_nf_type_SEPP;
    relay("srcinst=" AMF_ID "; srcscp=SCP-before.example; dstinst=" PCF_ID, "http://scp.example:80", NULL);
    IS("srcinst=" AMF_ID "; srcsepp=SEPP-this.example; dstinst=" PCF_ID "; dstscp=SCP-scp.example");
    ogs_sbi_self()->nf_instance = self;
}

int main(void)
{
    static char file[] = "/tmp/open5gs-test-XXXXXX";
    const char *argv[] = { "sbi-peer-info", "-c", file, NULL };
    FILE *fp = fdopen(mkstemp(file), "w");

    ogs_assert(fp);
    fprintf(fp, "logger:\n  level: fatal\nsmf:\n  sbi:\n    server:\n      - address: 127.0.0.1\n        port: 18121\n"
            "    client:\n      nrf:\n        - uri: http://127.0.0.10:7777\n");
    fclose(fp);
    ogs_assert(ogs_app_initialize(NULL, NULL, argv) == OGS_OK);
    unlink(file);
    ogs_assert(ogs_app_parse_local_conf("smf") == OGS_OK);
    ogs_sbi_context_init(OpenAPI_nf_type_SMF);
    ogs_assert(ogs_sbi_context_parse_config("smf", "nrf", "scp") == OGS_OK);
    ogs_sbi_nf_instance_set_id(ogs_sbi_self()->nf_instance, (char *)SMF_ID);
    ogs_sbi_self()->collocated_instance = ogs_sbi_nf_instance_add();
    ogs_sbi_nf_instance_set_id(ogs_sbi_self()->collocated_instance, (char *)MB_SMF_ID);
    ogs_sbi_nf_instance_set_type(ogs_sbi_self()->collocated_instance, OpenAPI_nf_type_MB_SMF);
    add_nf(PCF_ID, OpenAPI_nf_type_PCF, OpenAPI_service_name_npcf_smpolicycontrol, PCF);

    test_requests();
    test_responses();
    test_proxies();

    ogs_sbi_context_final();
    ogs_app_terminate();

    printf("%s: %d checks, %d failures\n", failures ? "FAILED" : "OK", checks, failures);
    return failures ? 1 : 0;
}
