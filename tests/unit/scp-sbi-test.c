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


/*
 * The SCP between an NF service consumer and a producer, with the NRF: the access token that it asks for, and which errors are its own. The NRF
 * and the producer are HTTP servers of this process.
 */

#include <unistd.h>

#include "context.h"
#include "sbi-path.h"
#include "access-token.h"

#include "sbi-keys.h"

static int failures = 0;
static int checks = 0;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

#define SCP_PORT 18090
#define NRF_PORT 18091
#define PRODUCER_PORT 18092
#define SMF_ID "1cb58eca-4e84-41ed-aa10-9f892634b770"
#define AMF_ID "2cb58eca-4e84-41ed-aa10-9f892634b770"

/* === NRF and producer === */

static struct {
    int num_of_token, num_of_discovery;
    char form[512];
    char assertion[64], discovery_assertion[64];
    char user_agent[32];
    char peer_info[128];            /* Of the discovery */
    int token_status;               /* What they answer */
    const char *token_body;
    int discovery_status;
    const char *discovery_body;     /* NULL: the producer */
    char other_params[256];         /* "a", "preferred-locality" and "limit" of the query */
    char nf_set[128], instance[64]; /* "target-nf-set-id", "|" and "target-nf-service-set-id"; and "target-nf-instance-id" */
} nrf;

static struct {
    int num;
    char authorization[64];
    char via[128];
    char user_agent[32];
    char peer_info[256];
    char routing_binding[128];
    const char *location;           /* In the answer */
    int status;
} producer;

static void get_header(char *value, size_t size, const ogs_sbi_request_t *request, const char *name)
{
    const char *header = ogs_sbi_header_find(request->http.headers, name);

    snprintf(value, size, "%s", header ? header : "");
}
#define GET_HEADER(value, request, name) get_header(value, sizeof(value), request, name)

static const char *peer_info_of_answer;

static void answer(ogs_sbi_stream_t *stream, int status, const char *type, const char *body, const char *name, const char *value)
{
    ogs_sbi_response_t *response = ogs_sbi_response_new();

    response->status = status;
    if (body) {
        response->http.content = ogs_strdup(body);
        response->http.content_length = strlen(body);
        ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, type);
    }
    if (name)
        ogs_sbi_header_set(response->http.headers, name, value);
    if (peer_info_of_answer)
        ogs_sbi_header_set(response->http.headers, OGS_SBI_CUSTOM_NF_PEER_INFO, peer_info_of_answer);
    /* Not ogs_sbi_server_send_response(), which would say that this process, the SCP, is where the error comes from */
    ogs_assert(ogs_sbi_server_from_stream(stream)->actions->send_response(stream, response));
}

static const char *param_of(const ogs_sbi_request_t *request, const char *name)
{
    const char *value = ogs_sbi_header_find(request->http.params, name);

    return value ? value : "";
}

static int nrf_cb(ogs_sbi_request_t *request, void *data)
{
    ogs_sbi_stream_t *stream = ogs_sbi_stream_find_by_id(OGS_POINTER_TO_UINT(data));

    if (!strcmp(request->h.uri, "/oauth2/token")) {
        nrf.num_of_token++;
        snprintf(nrf.form, sizeof(nrf.form), "%s", request->http.content);
        GET_HEADER(nrf.assertion, request, OGS_SBI_CUSTOM_CLIENT_CREDENTIALS);
        GET_HEADER(nrf.user_agent, request, OGS_SBI_USER_AGENT);
        answer(stream, nrf.token_status, OGS_SBI_CONTENT_JSON_TYPE, nrf.token_body, NULL, NULL);
    } else if (!strncmp(request->h.uri, "/nnrf-disc/v1/nf-instances", strlen("/nnrf-disc/v1/nf-instances"))) {
        char *body = nrf.discovery_body ? ogs_strdup(nrf.discovery_body) : ogs_msprintf(
                "{\"validityPeriod\":30,\"nfInstances\":[{\"nfInstanceId\":\"%s\",\"nfType\":\"SMF\",\"nfStatus\":\"REGISTERED\","
                "\"ipv4Addresses\":[\"127.0.0.1\"],\"nfServices\":[{\"serviceInstanceId\":\"1\",\"serviceName\":\"nsmf-pdusession\","
                "\"versions\":[{\"apiVersionInUri\":\"v1\",\"apiFullVersion\":\"1.0.0\"}],\"scheme\":\"http\","
                "\"nfServiceStatus\":\"REGISTERED\",\"ipEndPoints\":[{\"ipv4Address\":\"127.0.0.1\",\"port\":%d}]}]}]}", SMF_ID, PRODUCER_PORT);

        nrf.num_of_discovery++;
        GET_HEADER(nrf.peer_info, request, OGS_SBI_CUSTOM_NF_PEER_INFO);
        GET_HEADER(nrf.discovery_assertion, request, OGS_SBI_CUSTOM_CLIENT_CREDENTIALS);
        snprintf(nrf.other_params, sizeof(nrf.other_params), "%s|%s|%s", param_of(request, "a"),
                param_of(request, OGS_SBI_PARAM_PREFERRED_LOCALITY), param_of(request, OGS_SBI_PARAM_LIMIT));
        snprintf(nrf.nf_set, sizeof(nrf.nf_set), "%s|%s", param_of(request, "target-nf-set-id"), param_of(request, "target-nf-service-set-id"));
        snprintf(nrf.instance, sizeof(nrf.instance), "%s", param_of(request, "target-nf-instance-id"));
        answer(stream, nrf.discovery_status, nrf.discovery_status == 200 ? OGS_SBI_CONTENT_JSON_TYPE : OGS_SBI_CONTENT_PROBLEM_TYPE, body, NULL, NULL);
        ogs_free(body);
    } else
        answer(stream, 404, NULL, NULL, NULL, NULL);
    return OGS_OK;
}

static int producer_cb(ogs_sbi_request_t *request, void *data)
{
    ogs_sbi_stream_t *stream = ogs_sbi_stream_find_by_id(OGS_POINTER_TO_UINT(data));

    producer.num++;
    GET_HEADER(producer.authorization, request, OGS_SBI_AUTHORIZATION);
    GET_HEADER(producer.via, request, OGS_SBI_VIA);
    GET_HEADER(producer.peer_info, request, OGS_SBI_CUSTOM_NF_PEER_INFO);
    GET_HEADER(producer.user_agent, request, OGS_SBI_USER_AGENT);
    GET_HEADER(producer.routing_binding, request, OGS_SBI_CUSTOM_ROUTING_BINDING);
    if (producer.status == 401)
        answer(stream, 401, NULL, NULL, OGS_SBI_WWW_AUTHENTICATE, "Bearer realm=\"a\"");
    else
        answer(stream, producer.status, OGS_SBI_CONTENT_JSON_TYPE, "{\"a\":1}",
                producer.location ? OGS_SBI_LOCATION : OGS_SBI_CUSTOM_PRODUCER_ID, producer.location ? producer.location : "a");
    return OGS_OK;
}

/* === Consumer === */

static struct {
    bool done;
    int status;
    char cause[64];
    char param[64];
    char error[64];
    char server[64];
    char via[64];
    char token[64];
    char producer_id[64];
    char target_apiroot[64];
    char peer_info[256];
} received;

static int consumer_cb(int status, ogs_sbi_response_t *response, void *data)
{
    received.done = true;
    received.status = status == OGS_OK ? response->status : status;
    if (response) {
        cJSON *body = response->http.content ? cJSON_Parse(response->http.content) : NULL;
        const cJSON *params = ogs_sbi_json_get(body, "invalidParams");
        const struct {
            char *value;
            size_t size;
            const char *text;
        } item[] = {
#define ITEM(name, value) { received.name, sizeof(received.name), value }
            ITEM(cause, ogs_sbi_json_get_string(body, "cause")), ITEM(param, ogs_sbi_json_get_string(params ? params->child : NULL, "param")),
            ITEM(error, ogs_sbi_json_get_string(ogs_sbi_json_get(body, "accessTokenError"), "error")),
            ITEM(server, ogs_sbi_header_get(response->http.headers, OGS_SBI_SERVER)),
            ITEM(via, ogs_sbi_header_get(response->http.headers, OGS_SBI_VIA)),
            ITEM(token, ogs_sbi_header_get(response->http.headers, OGS_SBI_CUSTOM_ACCESS_TOKEN)),
            ITEM(producer_id, ogs_sbi_header_get(response->http.headers, OGS_SBI_CUSTOM_PRODUCER_ID)),
            ITEM(target_apiroot, ogs_sbi_header_get(response->http.headers, OGS_SBI_CUSTOM_TARGET_APIROOT)),
            ITEM(peer_info, ogs_sbi_header_get(response->http.headers, OGS_SBI_CUSTOM_NF_PEER_INFO)),
        };
        int i;

        for (i = 0; i < OGS_ARRAY_SIZE(item); i++)
            snprintf(item[i].value, item[i].size, "%s", item[i].text ? item[i].text : "");
        cJSON_Delete(body);
        ogs_sbi_response_free(response);
    }
    return OGS_OK;
}

static ogs_sbi_client_t *scp_client;

/* The status of the response to a request with delegated discovery and these header fields, as name and value, up to NULL */
static int ask(const char *header, ...)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    ogs_time_t end = ogs_get_monotonic_time() + ogs_time_from_sec(5);
    ogs_event_t *e = NULL;
    va_list ap;

    request->h.method = ogs_strdup("POST");
    request->h.uri = ogs_msprintf("http://127.0.0.1:%d/nsmf-pdusession/v1/sm-contexts", SCP_PORT);
    request->http.content = ogs_strdup("{}");
    request->http.content_length = 2;
    ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    ogs_sbi_header_set(request->http.headers, OGS_SBI_USER_AGENT, "AMF-amf1");
    ogs_sbi_header_set(request->http.headers, OGS_SBI_CUSTOM_DISCOVERY_TARGET_NF_TYPE, "SMF");
    ogs_sbi_header_set(request->http.headers, OGS_SBI_CUSTOM_DISCOVERY_SERVICE_NAMES, "nsmf-pdusession");
    va_start(ap, header);
    for (; header; header = va_arg(ap, const char *))
        ogs_sbi_header_set(request->http.headers, header, va_arg(ap, const char *));
    va_end(ap);

    memset(&received, 0, sizeof(received));
    memset(&producer.num, 0, sizeof(producer.num));
    nrf.num_of_token = nrf.num_of_discovery = 0;
    CHECK(ogs_sbi_client_send_request(scp_client, consumer_cb, request, NULL));
    ogs_sbi_request_free(request);
    while (!received.done && ogs_get_monotonic_time() < end) {
        ogs_pollset_poll(ogs_app()->pollset, ogs_time_from_msec(5));
        ogs_timer_mgr_expire(ogs_app()->timer_mgr);
        while (ogs_queue_trypop(ogs_app()->queue, (void **)&e) == OGS_OK) {
            if (e->id == OGS_EVENT_SBI_CLIENT)
                ogs_sbi_response_free(e->sbi.response);
            ogs_event_free(e);
        }
    }
    CHECK(received.done);
    return received.status;
}

#define REQUESTER OGS_SBI_CUSTOM_DISCOVERY_REQUESTER_NF_INSTANCE_ID, AMF_ID
#define SCOPE OGS_SBI_CUSTOM_ACCESS_SCOPE, "nsmf-pdusession"
#define TOKEN_BODY "{\"access_token\":\"a.b.c\",\"token_type\":\"Bearer\",\"expires_in\":100}"

static void clear(void)
{
    nrf.token_status = nrf.discovery_status = producer.status = 200;
    nrf.token_body = TOKEN_BODY;
    nrf.discovery_body = NULL;
}

static void test_access_token(void)
{
    clear();
    CHECK(ask(REQUESTER, SCOPE, OGS_SBI_CUSTOM_CLIENT_CREDENTIALS, "x.y.z", NULL) == 200);
    CHECK(nrf.num_of_token == 1 && producer.num == 1);
    CHECK(!strcmp(nrf.form, "grant_type=client_credentials&nfInstanceId=" AMF_ID "&nfType=AMF&targetNfType=SMF&scope=nsmf-pdusession"));
    CHECK(!strcmp(nrf.discovery_assertion, "x.y.z"));
    CHECK(!strcmp(nrf.assertion, "x.y.z") && !strcmp(nrf.user_agent, "SCP"));
    CHECK(!strcmp(producer.authorization, "Bearer a.b.c") && !strcmp(received.token, "Bearer a.b.c"));
    CHECK(!strcmp(received.producer_id, SMF_ID) && !strcmp(producer.user_agent, "AMF-amf1"));
    CHECK(!strcmp(producer.via, "2.0 SCP-scp.example"));

    /* The one of the consumer is enough */
    CHECK(ask(REQUESTER, SCOPE, OGS_SBI_AUTHORIZATION, "Bearer d.e.f", NULL) == 200);
    CHECK(nrf.num_of_token == 0 && !strcmp(producer.authorization, "Bearer d.e.f") && !received.token[0]);

    /* What the SCP does not know, or the NRF does not give */
    CHECK(ask(SCOPE, NULL) == 400);
    CHECK(!strcmp(received.cause, "MISSING_ACCESS_TOKEN_INFO") && !strcmp(received.param, "3gpp-Sbi-Discovery-requester-nf-instance-id"));
    CHECK(!strcmp(received.server, "SCP-scp.example") && !received.via[0] && producer.num == 0 && nrf.num_of_token == 0);
    nrf.token_status = 403;
    nrf.token_body = "{\"cause\":\"MISSING_PARAMETER\",\"invalidParams\":[{\"param\":\"requesterSnssaiList\"}]}";
    CHECK(ask(REQUESTER, SCOPE, NULL) == 400);
    CHECK(!strcmp(received.cause, "MISSING_ACCESS_TOKEN_INFO") && !strcmp(received.param, "requesterSnssaiList") && producer.num == 0);
    nrf.token_status = 400;
    nrf.token_body = "{\"error\":\"unauthorized_client\"}";
    CHECK(ask(REQUESTER, SCOPE, NULL) == 403);
    CHECK(!strcmp(received.cause, "ACCESS_TOKEN_DENIED") && !strcmp(received.error, "unauthorized_client") && producer.num == 0);
    nrf.token_status = 200;
    nrf.token_body = "{\"access_token\":\"a.b.c\",\"token_type\":\"Bearer\",\"expires_in\":100,\"scope\":\"nsmf-nic\"}";
    CHECK(ask(REQUESTER, SCOPE, NULL) == 403 && !strcmp(received.cause, "ACCESS_TOKEN_DENIED") && producer.num == 0);

    /* The producer rejects it */
    clear();
    producer.status = 401;
    CHECK(ask(REQUESTER, SCOPE, NULL) == 401);
    CHECK(!strcmp(received.via, "2.0 SCP-scp.example") && !strstr(received.server, "SCP-") && !received.token[0]);

    /* Without the configuration, nothing is added */
    clear();
    ogs_sbi_oauth2_config()->enabled = false;
    CHECK(ask(NULL) == 200 && nrf.num_of_token == 0 && !producer.authorization[0] && !received.token[0]);
}

/* A discovery that returns only this SMF, at the producer */
#define ANOTHER_SMF_ID "3cb58eca-4e84-41ed-aa10-9f892634b770"
#define ANOTHER_SMF "{\"validityPeriod\":30,\"nfInstances\":[{\"nfInstanceId\":\"" ANOTHER_SMF_ID "\",\"nfType\":\"SMF\"," \
    "\"nfStatus\":\"REGISTERED\",\"priority\":9,\"ipv4Addresses\":[\"127.0.0.1\"],\"nfServices\":[{\"serviceInstanceId\":\"1\"," \
    "\"serviceName\":\"nsmf-pdusession\",\"versions\":[{\"apiVersionInUri\":\"v1\",\"apiFullVersion\":\"1.0.0\"}],\"scheme\":\"http\"," \
    "\"nfServiceStatus\":\"REGISTERED\",\"ipEndPoints\":[{\"ipv4Address\":\"127.0.0.1\",\"port\":18092}]}]}]}"

static void test_discovery_parameters(void)
{
    clear();
    CHECK(ask(OGS_SBI_CUSTOM_DISCOVERY_COMMON "preferred-locality", "north", OGS_SBI_CUSTOM_DISCOVERY_COMMON "limit", "1", NULL) == 200);
    CHECK(!strcmp(nrf.other_params, "|north|") && !strcmp(received.producer_id, SMF_ID));
    CHECK(ask(OGS_SBI_CUSTOM_DISCOVERY_COMMON "supported-features", "xyz", NULL) == 400 && producer.num == 0);

    /* The other SMF, that the SCP knows, would be before by its priority, but the NRF does not return it for "a" */
    nrf.discovery_body = ANOTHER_SMF;
    CHECK(ask(OGS_SBI_CUSTOM_DISCOVERY_COMMON "a", "b%2Cc", NULL) == 200);
    CHECK(!strcmp(nrf.other_params, "b,c||") && !strcmp(received.producer_id, ANOTHER_SMF_ID));
    nrf.discovery_body = NULL;
    CHECK(ask(NULL) == 200 && !strcmp(nrf.other_params, "||") && !strcmp(received.producer_id, SMF_ID));
    ogs_sbi_nf_instance_remove(ogs_sbi_nf_instance_find((char *)ANOTHER_SMF_ID));
}

#define PEER_INFO OGS_SBI_CUSTOM_NF_PEER_INFO, "srcinst=" AMF_ID "; srcscp=SCP-before.example"

/* TS 29.500 V19.7.1 clause 6.13.3.2: “the SCP should forward this header and may update the destination peer info if the receiver NF is (re)selected” */
static void test_peer_info(void)
{
    char *own = ogs_msprintf("srcinst=%s; srcscp=SCP-scp.example", ogs_sbi_self()->nf_instance->id), *text = NULL;

    clear();
    peer_info_of_answer = "srcinst=" SMF_ID "; srcscp=SCP-after.example; dstinst=" AMF_ID "; dstscp=SCP-scp.example";
    CHECK(ask(PEER_INFO, NULL) == 200);
    CHECK(!strcmp(producer.peer_info, "srcinst=" AMF_ID "; srcscp=SCP-scp.example; dstinst=" SMF_ID));
    CHECK(!strcmp(received.peer_info, "srcinst=" SMF_ID "; srcscp=SCP-scp.example; dstinst=" AMF_ID "; dstscp=SCP-before.example"));
    CHECK(!strcmp(nrf.peer_info, own));
    /* The SCP does not add it for another NF */
    peer_info_of_answer = NULL;
    CHECK(ask(NULL) == 200 && !producer.peer_info[0] && !received.peer_info[0]);

    /* An error of the SCP */
    text = ogs_msprintf("%s; dstinst=" AMF_ID "; dstscp=SCP-before.example", own);
    CHECK(ask(PEER_INFO, OGS_SBI_CUSTOM_DISCOVERY_COMMON "supported-features", "xyz", NULL) == 400 && !strcmp(received.peer_info, text));
    ogs_free(text);
    ogs_free(own);
}

/* TS 29.500 V19.7.1 clause 6.10.4: the consumer has to know where the resource is */
static void test_target_of_the_answer(void)
{
#define PRODUCER "http://127.0.0.1:18092"
    clear();
    CHECK(ask(NULL) == 200 && !strcmp(received.target_apiroot, PRODUCER));
    CHECK(ask(OGS_SBI_CUSTOM_DISCOVERY_TARGET_NF_INSTANCE_ID, SMF_ID, NULL) == 200 && !strcmp(received.target_apiroot, PRODUCER));
    /* the consumer has chosen it */
    CHECK(ask(OGS_SBI_CUSTOM_TARGET_APIROOT, PRODUCER, NULL) == 200 && !received.target_apiroot[0]);
    producer.location = "/a";
    CHECK(ask(NULL) == 200 && !received.target_apiroot[0]);
    producer.location = NULL;
    producer.status = 404;
    CHECK(ask(NULL) == 404 && !received.target_apiroot[0]);
}

#define NF_SET "set1.smfset.5gc.mnc070.mcc999"
#define ROUTING_BINDING OGS_SBI_CUSTOM_ROUTING_BINDING, "bl=nf-set; nfset=" NF_SET

/* TS 29.500 V19.7.1 clause 6.12.1: “If an SCP receives a Routing Binding Indication within a service or notification request and decides to
 * forward that request to a next-hop SCP, it shall include the Routing Binding Indication in the forwarded request.” */
static void test_routing_binding(void)
{
    ogs_sockaddr_t *addr = NULL;

    clear();
    CHECK(ask(ROUTING_BINDING, NULL) == 200 && producer.num == 1 && !producer.routing_binding[0]);

    ogs_assert(ogs_getaddrinfo(&addr, AF_INET, "127.0.0.1", PRODUCER_PORT, 0) == OGS_OK);
    ogs_assert(ogs_sbi_self()->scp_instance && !NF_INSTANCE_CLIENT(ogs_sbi_self()->scp_instance));
    OGS_SBI_SETUP_CLIENT(ogs_sbi_self()->scp_instance, ogs_sbi_client_add(OpenAPI_uri_scheme_http, NULL, 0, addr, NULL));
    ogs_freeaddrinfo(addr);
    CHECK(ask(ROUTING_BINDING, NULL) == 200 && !strcmp(producer.routing_binding, "bl=nf-set; nfset=" NF_SET));
    ogs_sbi_client_remove(NF_INSTANCE_CLIENT(ogs_sbi_self()->scp_instance));
    ogs_sbi_self()->scp_instance->client = NULL;
}

/* TS 29.500 V19.7.1 clause 6.5.3.3: “the SCP shall reselect a new NF service producer based on the Routing Binding Indication” */
static void test_reselection(void)
{
#define SMF_OF(id, port, priority, more, more_of_service) "{\"nfInstanceId\":\"" id "\",\"nfType\":\"SMF\",\"nfStatus\":\"REGISTERED\"," \
    "\"priority\":" priority ",\"ipv4Addresses\":[\"127.0.0.1\"]" more ",\"nfServices\":[{\"serviceInstanceId\":\"1\"," \
    "\"serviceName\":\"nsmf-pdusession\",\"versions\":[{\"apiVersionInUri\":\"v1\",\"apiFullVersion\":\"1.0.0\"}],\"scheme\":\"http\"," \
    "\"nfServiceStatus\":\"REGISTERED\",\"ipEndPoints\":[{\"ipv4Address\":\"127.0.0.1\",\"port\":" port "}]" more_of_service "}]}"
#define SMFS(...) "{\"validityPeriod\":30,\"nfInstances\":[" __VA_ARGS__ "]}"
#define OF_SET ",\"nfSetIdList\":[\"" NF_SET "\"]"
#define NF_SERVICE_SET "set2.snnsmf-pdusession.nfi" SMF_ID ".5gc.mnc070.mcc999"
#define FAILED_ID "4cb58eca-4e84-41ed-aa10-9f892634b770"
#define FAILED SMF_OF(FAILED_ID, "18099", "1", OF_SET, "")
#define WITHOUT_SET SMF_OF(ANOTHER_SMF_ID, "18098", "2", ",\"nfSetIdList\":[\"set9.smfset.5gc.mnc070.mcc999\"]", "")
#define TO_FAILED OGS_SBI_CUSTOM_TARGET_APIROOT, "http://127.0.0.1:18099"

    clear();
    nrf.discovery_body = SMFS(FAILED "," WITHOUT_SET "," SMF_OF(SMF_ID, "18092", "9", OF_SET, ""));
    nrf.nf_set[0] = '\0';
    CHECK(ask(TO_FAILED, NULL) == 504 && !strcmp(received.cause, "TARGET_NF_NOT_REACHABLE") && !nrf.nf_set[0]);
    CHECK(ask(TO_FAILED, OGS_SBI_CUSTOM_ROUTING_BINDING, "bl=nf-instance;nfinst=" FAILED_ID ";  nfset=" NF_SET,
                OGS_SBI_CUSTOM_DISCOVERY_TARGET_NF_INSTANCE_ID, FAILED_ID, NULL) == 200);
    CHECK(!strcmp(nrf.nf_set, NF_SET "|") && !nrf.instance[0] && producer.num == 1 && !producer.routing_binding[0]);
    CHECK(!strcmp(received.producer_id, SMF_ID) && !strcmp(received.target_apiroot, PRODUCER));

    /* after the discovery of the SCP, which gives first the one that fails */
    CHECK(ask(OGS_SBI_CUSTOM_DISCOVERY_COMMON "target-nf-set-id", NF_SET, NULL) == 200 && !strcmp(received.producer_id, SMF_ID));

    CHECK(ask(TO_FAILED, ROUTING_BINDING, OGS_SBI_CUSTOM_RETRY_INFO, "no-retries", NULL) == 504);
    nrf.discovery_body = SMFS(FAILED "," WITHOUT_SET);
    CHECK(ask(TO_FAILED, ROUTING_BINDING, NULL) == 504 && !strcmp(received.cause, "TARGET_NF_NOT_REACHABLE"));
    /* the other one fails too */
    nrf.discovery_body = SMFS(FAILED "," SMF_OF(ANOTHER_SMF_ID, "18098", "2", OF_SET, ""));
    CHECK(ask(TO_FAILED, ROUTING_BINDING, NULL) == 504 && !strcmp(received.cause, "TARGET_NF_NOT_REACHABLE"));

    nrf.discovery_body = SMFS(FAILED "," SMF_OF(SMF_ID, "18092", "9", "", ",\"nfServiceSetIdList\":[\"" NF_SERVICE_SET "\"]"));
    CHECK(ask(TO_FAILED, OGS_SBI_CUSTOM_ROUTING_BINDING, "bl=nfservice-set; nfserviceset=" NF_SERVICE_SET, NULL) == 200);
    CHECK(!strcmp(nrf.nf_set, "|" NF_SERVICE_SET) && !strcmp(received.producer_id, SMF_ID));

    ogs_sbi_nf_instance_remove(ogs_sbi_nf_instance_find((char *)FAILED_ID));
    ogs_sbi_nf_instance_remove(ogs_sbi_nf_instance_find((char *)ANOTHER_SMF_ID));
}

static void test_errors(ogs_sbi_server_t *nrf_server, ogs_sbi_server_t *producer_server)
{
    clear();
    CHECK(ask(OGS_SBI_VIA, "2.0 SCP-other, 2.0 SCP-scp.example", NULL) == 400 && !strcmp(received.cause, "MSG_LOOP_DETECTED"));
    CHECK(ask(OGS_SBI_VIA, "2.0 SCP-scp.example.com", NULL) == 200 && !strcmp(producer.via, "2.0 SCP-scp.example.com, 2.0 SCP-scp.example"));

    nrf.discovery_status = 500;
    nrf.discovery_body = "{\"cause\":\"SYSTEM_FAILURE\"}";
    CHECK(ask(NULL) == 502 && !strcmp(received.cause, "NF_DISCOVERY_ERROR"));
    nrf.discovery_status = 403;
    nrf.discovery_body = "{\"cause\":\"MISSING_PARAMETER\"}";
    CHECK(ask(NULL) == 403 && !strcmp(received.cause, "MISSING_PARAMETER"));

    clear();
    producer_server->actions->stop(producer_server);
    ogs_sbi_server_remove(producer_server);
    CHECK(ask(NULL) == 504 && !strcmp(received.cause, "TARGET_NF_NOT_REACHABLE") && !strcmp(received.server, "SCP-scp.example"));
    ogs_sbi_nf_instance_remove(ogs_sbi_nf_instance_find((char *)SMF_ID));
    nrf.discovery_body = "{\"validityPeriod\":30,\"nfInstances\":[]}";
    CHECK(ask(NULL) == 400 && !strcmp(received.cause, "NF_DISCOVERY_FAILURE"));
    nrf_server->actions->stop(nrf_server);
    ogs_sbi_server_remove(nrf_server);
    CHECK(ask(NULL) == 504 && !strcmp(received.cause, "NRF_NOT_REACHABLE"));
}

/* === Without the stream of a client === */

static int refusal;

static bool fake_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    refusal = response->status;
    ogs_sbi_response_free(response);
    return true;
}

static ogs_sbi_server_actions_t fake_actions = { .send_response = fake_send_response };
static ogs_sbi_server_t fake_server = { .scheme = OpenAPI_uri_scheme_https, .actions = &fake_actions };
static ogs_sbi_stream_common_t fake_stream = { .id = 1000, .server = &fake_server };

/* === Profiles of the subscriptions === */

/* Whether the subscription of this NF is to the complete profiles */
static bool asks_for_complete_profile(OpenAPI_nf_type_e type)
{
    ogs_sbi_subscription_data_t *subscription_data = ogs_sbi_subscription_data_add();
    ogs_sbi_request_t *request = NULL;
    cJSON *body = NULL;
    bool is_complete;

    subscription_data->req_nf_type = type;
    subscription_data->subscr_cond.nf_type = OpenAPI_nf_type_SMF;
    request = ogs_nnrf_nfm_build_status_subscribe(subscription_data);
    ogs_assert(request);
    body = cJSON_Parse(request->http.content);
    is_complete = cJSON_IsTrue(ogs_sbi_json_get(body, "completeProfileSubscription"));
    CHECK(is_complete == !!(strtoul(ogs_sbi_json_get_string(body, "requesterFeatures"), NULL, 16) & 0x10));
    cJSON_Delete(body);
    ogs_sbi_request_free(request);
    ogs_sbi_subscription_data_remove(subscription_data);
    return is_complete;
}

/* A notification of the SMF, at the producer, with the profile in this attribute */
static void notify(const char *event, const char *attribute, const char *allowed, const char *allowed_of_service)
{
    char *text = ogs_msprintf("{\"event\":\"%s\",\"nfInstanceUri\":\"http://127.0.0.1/nnrf-nfm/v1/nf-instances/" SMF_ID "\",\"%s\":"
            "{\"nfInstanceId\":\"" SMF_ID "\",\"nfType\":\"SMF\",\"nfStatus\":\"REGISTERED\",\"ipv4Addresses\":[\"127.0.0.1\"]%s,"
            "\"nfServices\":[{\"serviceInstanceId\":\"1\",\"serviceName\":\"nsmf-pdusession\",\"versions\":[{\"apiVersionInUri\":\"v1\","
            "\"apiFullVersion\":\"1.0.0\"}],\"scheme\":\"http\",\"nfServiceStatus\":\"REGISTERED\",\"ipEndPoints\":[{\"ipv4Address\":"
            "\"127.0.0.1\",\"port\":%d}]%s}]}}", event, attribute, allowed, PRODUCER_PORT, allowed_of_service);
    cJSON *json = cJSON_Parse(text);
    ogs_sbi_message_t message;

    memset(&message, 0, sizeof(message));
    message.NotificationData = OpenAPI_notification_data_parseFromJSON(json);
    ogs_assert(message.NotificationData);
    CHECK(ogs_nnrf_nfm_handle_nf_status_notify((ogs_sbi_stream_t *)&fake_stream, &message) && refusal == 204);
    OpenAPI_notification_data_free(message.NotificationData);
    cJSON_Delete(json);
    ogs_free(text);
}

/* TS 29.510 V19.8.0 clause 5.3.2.2.1: “the SCP shall check the authorization parameters of the complete profiles to ascertain that the requesting NFs are authorized to access the related NF services” */
static void test_authorization_in_the_cache(void)
{
#define NOBODY "{\"validityPeriod\":30,\"nfInstances\":[]}"
#define TO_SMF OGS_SBI_CUSTOM_DISCOVERY_TARGET_NF_INSTANCE_ID, SMF_ID
#define AMF_AND_SCP ",\"allowedNfTypes\":[\"AMF\",\"SCP\"]"
#define PCF_AND_SCP ",\"allowedNfTypes\":[\"PCF\",\"SCP\"]"
    const struct {
        const char *attribute, *allowed, *allowed_of_service;
    } refused[] = {
        { "completeNfProfile", PCF_AND_SCP, "" }, { "completeNfProfile", "", PCF_AND_SCP },
        /* what the SCP does not check, and a profile that is not complete */
        { "completeNfProfile", AMF_AND_SCP ",\"allowedNfDomains\":[\"a.example\"]", "" },
        { "completeNfProfile", AMF_AND_SCP, ",\"allowedNssais\":[{\"sst\":1}]" }, { "nfProfile", "", "" },
    };
    int i;

    CHECK(asks_for_complete_profile(OpenAPI_nf_type_SCP) && !asks_for_complete_profile(OpenAPI_nf_type_AMF));

    for (i = 0; i < OGS_ARRAY_SIZE(refused); i++) {
        clear();
        /* The NRF does not return it to the AMF */
        nrf.discovery_body = NOBODY;
        notify(i ? "NF_PROFILE_CHANGED" : "NF_REGISTERED", refused[i].attribute, refused[i].allowed, refused[i].allowed_of_service);
        CHECK(ask(NULL) == 400 && !strcmp(received.cause, "NF_DISCOVERY_FAILURE") && nrf.num_of_discovery == 1 && producer.num == 0);
        CHECK(ask(TO_SMF, NULL) == 400 && !strcmp(received.cause, "NF_DISCOVERY_FAILURE") && nrf.num_of_discovery == 1 && producer.num == 0);
        CHECK(!strcmp(nrf.instance, SMF_ID));
    }
    /* It is not in the profile, but the NRF knows that the AMF is authorized */
    nrf.discovery_body = NULL;
    CHECK(ask(TO_SMF, NULL) == 200 && nrf.num_of_discovery == 1 && producer.num == 1);

    /* The NRF is not needed */
    nrf.discovery_body = NOBODY;
    notify("NF_PROFILE_CHANGED", "completeNfProfile", AMF_AND_SCP, AMF_AND_SCP);
    CHECK(ask(TO_SMF, NULL) == 200 && nrf.num_of_discovery == 0 && producer.num == 1 && !strcmp(received.producer_id, SMF_ID));
    /* not after a discovery either, which does not have the authorization attributes */
    nrf.discovery_body = NULL;
    CHECK(ask(NULL) == 200 && nrf.num_of_discovery == 1);
    CHECK(ask(TO_SMF, NULL) == 200 && nrf.num_of_discovery == 0);
    CHECK(ask(TO_SMF, OGS_SBI_USER_AGENT, "NEF", NULL) == 400 && nrf.num_of_discovery == 1 && producer.num == 0);
}

/* === Certificate of the consumer === */

/* The SCP goes on with a request of the NF of the certificate, NULL without TLS, with this header field or content */
static bool relayed(X509 *cert, const char *uri, const char *name, const char *value, const char *content)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    bool rc;

    request->h.method = ogs_strdup("POST");
    request->h.uri = ogs_strdup(uri);
    if (name)
        ogs_sbi_header_set(request->http.headers, name, value);
    if (content) {
        request->http.content = ogs_strdup(content);
        request->http.content_length = strlen(content);
    }
    if (cert) {
        X509_up_ref(cert);
        request->peer_cert = cert;
    }
    refusal = 0;
    rc = scp_access_token_check_consumer(request, (ogs_sbi_stream_t *)&fake_stream);
    CHECK(refusal == (rc ? 0 : 403));
    ogs_sbi_request_free(request);
    return rc;
}

/* "Bearer" and a token with this subject, of a key that the SCP does not know */
static char *token_of(EVP_PKEY *pkey, const char *sub)
{
    ogs_sbi_jwt_key_t *key = NULL;
    cJSON *claims = cJSON_CreateObject();
    char *token = NULL, *authorization = NULL;

    EVP_PKEY_free(key_write("nrf", pkey));
    key = ogs_sbi_jwt_key_load_private(key_path("nrf.key"), NULL);
    ogs_assert(key);
    cJSON_AddStringToObject(claims, "sub", sub);
    token = ogs_sbi_jwt_sign(key, NULL, claims);
    ogs_assert(token);
    authorization = ogs_msprintf("Bearer %s", token);
    ogs_free(token);
    cJSON_Delete(claims);
    ogs_sbi_jwt_key_free(key);
    return authorization;
}

/* What the producer and the NRF cannot see behind the SCP: an NF that says that it is another one */
static void test_certificate_of_the_consumer(void)
{
#define URI "/nsmf-pdusession/v1/sm-contexts"
#define TOKEN_FORM(id) "grant_type=client_credentials&nfInstanceId=" id "&nfType=AMF&scope=nsmf-pdusession"
    EVP_PKEY *key = NULL;
    X509 *amf = NULL, *next_scp = NULL, *no_id = NULL;
    char *of_amf = NULL, *of_smf = NULL;

    keys_init();
    key = key_generate(EVP_PKEY_EC, NID_X9_62_prime256v1);
    amf = cert_write_with_type("amf", key, "URI:urn:uuid:" AMF_ID, "AMF", NULL, NULL, 3600);
    next_scp = cert_write_with_type("scp", key, "URI:urn:uuid:" SMF_ID, "SCP", NULL, NULL, 3600);
    no_id = cert_write("no-id", key, "DNS:amf.example", NULL, NULL, 3600);
    EVP_PKEY_free(key);
    of_amf = token_of(key_generate(EVP_PKEY_EC, NID_X9_62_prime256v1), AMF_ID);
    of_smf = token_of(key_generate(EVP_PKEY_EC, NID_X9_62_prime256v1), SMF_ID);
    ogs_sbi_oauth2_config()->enabled = true;

    CHECK(relayed(amf, URI, NULL, NULL, NULL));
    CHECK(relayed(amf, URI, OGS_SBI_AUTHORIZATION, of_amf, NULL));
    CHECK(!relayed(amf, URI, OGS_SBI_AUTHORIZATION, of_smf, NULL));
    CHECK(relayed(no_id, URI, OGS_SBI_AUTHORIZATION, of_smf, NULL) && relayed(NULL, URI, OGS_SBI_AUTHORIZATION, of_smf, NULL));
    /* one that is no token is for the producer to refuse */
    CHECK(relayed(amf, URI, OGS_SBI_AUTHORIZATION, "Bearer a.b.c", NULL));

    /* the SCP would ask for a token in the name of the other */
    CHECK(relayed(amf, URI, OGS_SBI_CUSTOM_DISCOVERY_REQUESTER_NF_INSTANCE_ID, AMF_ID, NULL));
    CHECK(!relayed(amf, URI, OGS_SBI_CUSTOM_DISCOVERY_REQUESTER_NF_INSTANCE_ID, SMF_ID, NULL));
    CHECK(relayed(amf, "/oauth2/token", NULL, NULL, TOKEN_FORM(AMF_ID)));
    CHECK(!relayed(amf, "/oauth2/token", NULL, NULL, TOKEN_FORM(SMF_ID)));
    CHECK(!relayed(amf, "/oauth2/token", NULL, NULL, "nf%49nstanceId=" SMF_ID));
    CHECK(!relayed(amf, "/oauth2/token", NULL, NULL, NULL));

    /* the requests of another SCP are of its consumers */
    CHECK(!relayed(next_scp, URI, OGS_SBI_AUTHORIZATION, of_amf, NULL));

    ogs_sbi_oauth2_config()->enabled = false;
    CHECK(relayed(amf, URI, OGS_SBI_AUTHORIZATION, of_smf, NULL));
    ogs_free(of_amf);
    ogs_free(of_smf);
    X509_free(amf);
    X509_free(next_scp);
    X509_free(no_id);
    keys_final();
}

static ogs_sbi_server_t *start_server(int port, int (*cb)(ogs_sbi_request_t *request, void *data))
{
    ogs_sockaddr_t *addr = NULL;
    ogs_sbi_server_t *server = NULL;

    ogs_assert(ogs_getaddrinfo(&addr, AF_INET, "127.0.0.1", port, 0) == OGS_OK);
    server = ogs_sbi_server_add(NULL, OpenAPI_uri_scheme_http, addr, NULL);
    ogs_freeaddrinfo(addr);
    ogs_assert(server && server->actions->start(server, cb) == OGS_OK);
    return server;
}

int main(void)
{
    static char file[] = "/tmp/open5gs-test-XXXXXX";
    const char *argv[] = { "scp-sbi", "-c", file, NULL };
    ogs_sockaddr_t *addr = NULL;
    ogs_sbi_server_t *nrf_server = NULL, *producer_server = NULL;
    FILE *fp = fdopen(mkstemp(file), "w");

    ogs_assert(fp);
    fprintf(fp, "logger:\n  level: fatal\nscp:\n  sbi:\n    server:\n      - address: 127.0.0.1\n        port: %d\n"
            "    client:\n      nrf:\n        - uri: http://127.0.0.1:%d\n    oauth2:\n      enabled: true\n", SCP_PORT, NRF_PORT);
    fclose(fp);
    ogs_assert(ogs_app_initialize(NULL, NULL, argv) == OGS_OK);
    unlink(file);
    ogs_assert(ogs_app_parse_local_conf("scp") == OGS_OK);
    ogs_sbi_context_init(OpenAPI_nf_type_SCP);
    scp_context_init();
    ogs_assert(ogs_sbi_context_parse_config("scp", "nrf", "next_scp") == OGS_OK);
    ogs_assert(scp_context_parse_config() == OGS_OK);
    ogs_assert(scp_sbi_open() == OGS_OK);
    if (ogs_sbi_self()->nf_instance->fqdn)
        ogs_free(ogs_sbi_self()->nf_instance->fqdn);
    ogs_sbi_self()->nf_instance->fqdn = ogs_strdup("scp.example");
    nrf_server = start_server(NRF_PORT, nrf_cb);
    producer_server = start_server(PRODUCER_PORT, producer_cb);
    ogs_assert(ogs_getaddrinfo(&addr, AF_INET, "127.0.0.1", SCP_PORT, 0) == OGS_OK);
    scp_client = ogs_sbi_client_add(OpenAPI_uri_scheme_http, NULL, 0, addr, NULL);
    scp_client->is_untrusted = true;    /* The requests have only the header fields of the tests */
    ogs_freeaddrinfo(addr);

    test_access_token();
    test_discovery_parameters();
    test_peer_info();
    test_target_of_the_answer();
    test_routing_binding();
    test_reselection();
    test_authorization_in_the_cache();
    test_errors(nrf_server, producer_server);
    test_certificate_of_the_consumer();

    scp_sbi_close();
    scp_context_final();
    ogs_sbi_context_final();
    ogs_app_terminate();

    printf("%s: %d checks, %d failures\n", failures ? "FAILED" : "OK", checks, failures);
    return failures ? 1 : 0;
}
