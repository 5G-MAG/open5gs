/*
 * Unit test of the mandatory HTTP custom headers of TS 29.500 Table 5.2.3.2.1-1 in lib/sbi (message.c): each header that
 * an NF service consumer or producer sends is built into the request or the response, and each that it receives is given
 * in the parsed message; the 3gpp-Sbi-NF-Peer-Info header carries the source and the destination of every request and
 * response.
 *
 * Cases of board 84 (card 604): dd7eba51b822 (the mandatory custom headers of clause 5.2.3.2 of TS 29.500 shall be
 * supported).
 *
 * Self-contained (its own main): `meson test sbi-custom-headers`.
 */

#include <unistd.h>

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

#define CHECK_STR(actual, expected) do { \
    const char *a_ = (actual), *e_ = (expected); \
    checks++; \
    if (!a_ || strcmp(a_, e_)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s is [%s], expected [%s]\n", __FILE__, __LINE__, #actual, a_ ? a_ : "(none)", e_); \
    } \
} while (0)

#define SELF_ID "11111111-2222-3333-4444-555555555555"
#define PEER_ID "aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee"

static char *header(ogs_hash_t *headers, const char *name)
{
    return ogs_sbi_header_get(headers, name);
}

/* The request as an HTTP/2 server has it: the names of the header fields are in lower case */
static ogs_sbi_request_t *as_received(ogs_sbi_request_t *sent)
{
    ogs_sbi_request_t *received = ogs_sbi_request_new();
    ogs_hash_index_t *hi;

    ogs_assert(received);
    received->h.method = ogs_strdup(sent->h.method);
    received->h.uri = ogs_strdup(sent->h.uri ? sent->h.uri : "http://127.0.0.1:7777/nmbsf-mbs-us/v1/mbs-user-service-announcement");
    for (hi = ogs_hash_first(sent->http.headers); hi; hi = ogs_hash_next(hi)) {
        char *name = ogs_strdup(ogs_hash_this_key(hi)), *p;

        for (p = name; *p; p++)
            if (*p >= 'A' && *p <= 'Z')
                *p += 'a' - 'A';
        ogs_sbi_header_set(received->http.headers, name, ogs_hash_this_val(hi));
        ogs_free(name);
    }
    return received;
}

static ogs_sbi_response_t *response_as_received(ogs_sbi_response_t *sent)
{
    ogs_sbi_response_t *received = ogs_sbi_response_new();
    ogs_hash_index_t *hi;

    ogs_assert(received);
    received->status = sent->status;
    received->h.uri = ogs_strdup("http://127.0.0.1:7777/nudr-dr/v2/subscription-data");
    for (hi = ogs_hash_first(sent->http.headers); hi; hi = ogs_hash_next(hi)) {
        char *name = ogs_strdup(ogs_hash_this_key(hi)), *p;

        for (p = name; *p; p++)
            if (*p >= 'A' && *p <= 'Z')
                *p += 'a' - 'A';
        ogs_sbi_header_set(received->http.headers, name, ogs_hash_this_val(hi));
        ogs_free(name);
    }
    return received;
}

static void set_request_headers(ogs_sbi_message_t *message)
{
    memset(message, 0, sizeof(*message));
    message->h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message->h.service.name = (char *)"nmbsf-mbs-us";
    message->h.api.version = (char *)"v1";
    message->h.resource.component[0] = (char *)"mbs-user-service-announcement";
    message->http.custom.callback = (char *)"Nmbsf_Notify; apiversion=2";
    message->http.custom.nrf_uri = (char *)"nnrf-disc: \"https://nrf.example/nnrf-disc/v1\"";
    message->http.custom.routing_binding = (char *)"bl=nf-instance; nfinst=" PEER_ID;
    message->http.custom.binding = (char *)"bl=nf-set; nfset=set1.smfset.5gc.mnc012.mcc345";
    message->http.custom.oci = (char *)"Timestamp: \"Tue, 04 Feb 2020 08:49:37 GMT\"; Period-of-Validity: 10s; "
        "Overload-Reduction-Metric: 20%; NF-Instance: " PEER_ID;
    message->http.custom.lci = (char *)"Timestamp: \"Tue, 04 Feb 2020 08:49:37 GMT\"; Load-Metric: 30%; "
        "NF-Instance: " PEER_ID;
    message->http.custom.client_credentials = (char *)"aaa.bbb.ccc";
    message->http.custom.source_nf_client_credentials = (char *)"ddd.eee.fff";
    message->http.custom.max_forward_hops = (char *)"5; nodetype=scp";
    message->http.custom.originating_network_id = (char *)"123-45";
    message->http.custom.access_scope = (char *)"nmbsf-mbs-us";
    message->http.custom.nrf_uri_callback = (char *)"nnrf-disc: \"https://nrf.example/nnrf-disc/v1\"";
    message->http.custom.message_priority_presence = true;
    message->http.custom.message_priority = 10;
}

/*
 * TS 29.500 V19.7.1 clause 5.2.3.2.1: “The 3GPP NF Services shall support the HTTP custom headers specified in Table 5.2.3.2.1-1 below.”
 *
 * The headers of a request go on the wire under their names of Table 5.2.3.2.1-1 and come out of the parsing of the request
 * as they went in, when the names are in lower case as in HTTP/2; the headers of a response are not set in a request.
 */
static void test_dd7eba51b822_e69449f6b7e5_the_custom_headers_of_a_request(void)
{
    ogs_sbi_message_t message, parsed;
    ogs_sbi_request_t *request, *received;

    set_request_headers(&message);
    request = ogs_sbi_build_request(&message);
    CHECK(request != NULL);
    if (!request)
        return;

    CHECK_STR(header(request->http.headers, "3gpp-Sbi-Callback"), "Nmbsf_Notify; apiversion=2");
    CHECK_STR(header(request->http.headers, "3gpp-Sbi-Nrf-Uri"), "nnrf-disc: \"https://nrf.example/nnrf-disc/v1\"");
    CHECK_STR(header(request->http.headers, "3gpp-Sbi-Routing-Binding"), "bl=nf-instance; nfinst=" PEER_ID);
    CHECK_STR(header(request->http.headers, "3gpp-Sbi-Binding"), "bl=nf-set; nfset=set1.smfset.5gc.mnc012.mcc345");
    CHECK(header(request->http.headers, "3gpp-Sbi-Oci") != NULL);
    CHECK(header(request->http.headers, "3gpp-Sbi-Lci") != NULL);
    CHECK_STR(header(request->http.headers, "3gpp-Sbi-Client-Credentials"), "aaa.bbb.ccc");
    CHECK_STR(header(request->http.headers, "3gpp-Sbi-Source-NF-Client-Credentials"), "ddd.eee.fff");
    CHECK_STR(header(request->http.headers, "3gpp-Sbi-Max-Forward-Hops"), "5; nodetype=scp");
    CHECK_STR(header(request->http.headers, "3gpp-Sbi-Originating-Network-Id"), "123-45");
    CHECK_STR(header(request->http.headers, "3gpp-Sbi-Access-Scope"), "nmbsf-mbs-us");
    CHECK(header(request->http.headers, "3gpp-Sbi-Nrf-Uri-Callback") != NULL);
    CHECK_STR(header(request->http.headers, "3gpp-Sbi-Message-Priority"), "10");
    /* the headers that a response has are not set in a request */
    CHECK(header(request->http.headers, "3gpp-Sbi-Producer-Id") == NULL);
    CHECK(header(request->http.headers, "3gpp-Sbi-Access-Token") == NULL);
    CHECK(header(request->http.headers, "3gpp-Sbi-Target-Nf-Id") == NULL);

    /* HTTP/2 gives the names in lower case */
    received = as_received(request);
    memset(&parsed, 0, sizeof(parsed));
    CHECK(ogs_sbi_parse_request(&parsed, received) == OGS_OK);
    CHECK_STR(parsed.http.custom.callback, "Nmbsf_Notify; apiversion=2");
    CHECK_STR(parsed.http.custom.nrf_uri, "nnrf-disc: \"https://nrf.example/nnrf-disc/v1\"");
    CHECK_STR(parsed.http.custom.routing_binding, "bl=nf-instance; nfinst=" PEER_ID);
    CHECK_STR(parsed.http.custom.binding, "bl=nf-set; nfset=set1.smfset.5gc.mnc012.mcc345");
    CHECK_STR(parsed.http.custom.oci, message.http.custom.oci);
    CHECK_STR(parsed.http.custom.lci, message.http.custom.lci);
    CHECK_STR(parsed.http.custom.client_credentials, "aaa.bbb.ccc");
    CHECK_STR(parsed.http.custom.source_nf_client_credentials, "ddd.eee.fff");
    CHECK_STR(parsed.http.custom.max_forward_hops, "5; nodetype=scp");
    CHECK_STR(parsed.http.custom.originating_network_id, "123-45");
    CHECK_STR(parsed.http.custom.access_scope, "nmbsf-mbs-us");
    CHECK_STR(parsed.http.custom.nrf_uri_callback, message.http.custom.nrf_uri_callback);
    CHECK(parsed.http.custom.message_priority_presence && parsed.http.custom.message_priority == 10);
    CHECK(parsed.http.custom.producer_id == NULL);
    ogs_sbi_message_free(&parsed);

    ogs_sbi_request_free(received);
    ogs_sbi_request_free(request);
}

/* The headers of a response, and the ones that a request has and a response does not */
static void test_dd7eba51b822_the_custom_headers_of_a_response(void)
{
    ogs_sbi_message_t message, parsed;
    ogs_sbi_response_t *response, *received;

    memset(&message, 0, sizeof(message));
    message.http.custom.binding = (char *)"bl=nf-instance; nfinst=" PEER_ID "; recoverytime=\"Tue, 04 Feb 2020 08:49:37 GMT\"";
    message.http.custom.producer_id = (char *)"nfinst=" PEER_ID "; nfservinst=xyz";
    message.http.custom.oci = (char *)"Timestamp: \"Tue, 04 Feb 2020 08:49:37 GMT\"; Period-of-Validity: 10s; "
        "Overload-Reduction-Metric: 20%; NF-Instance: " PEER_ID;
    message.http.custom.lci = (char *)"Timestamp: \"Tue, 04 Feb 2020 08:49:37 GMT\"; Load-Metric: 30%; NF-Instance: " PEER_ID;
    message.http.custom.target_nf_id = (char *)"nfinst=" PEER_ID "; nfservinst=xyz";
    message.http.custom.access_token = (char *)"Bearer abc";
    message.http.custom.target_nf_group_id = (char *)"nfgid=\"udm-group-15\"";
    message.http.custom.message_priority_presence = true;
    message.http.custom.message_priority = 0;
    /* a header of a request is not set in a response */
    message.http.custom.client_credentials = (char *)"aaa.bbb.ccc";
    message.http.custom.callback = (char *)"Nmbsf_Notify";

    response = ogs_sbi_build_response(&message, OGS_SBI_HTTP_STATUS_TEMPORARY_REDIRECT);
    CHECK(response != NULL);
    if (!response)
        return;
    CHECK(header(response->http.headers, "3gpp-Sbi-Client-Credentials") == NULL);
    CHECK(header(response->http.headers, "3gpp-Sbi-Callback") == NULL);
    CHECK_STR(header(response->http.headers, "3gpp-Sbi-Message-Priority"), "0");

    received = response_as_received(response);
    memset(&parsed, 0, sizeof(parsed));
    CHECK(ogs_sbi_parse_response(&parsed, received) == OGS_OK);
    CHECK_STR(parsed.http.custom.binding, message.http.custom.binding);
    CHECK_STR(parsed.http.custom.producer_id, "nfinst=" PEER_ID "; nfservinst=xyz");
    CHECK_STR(parsed.http.custom.oci, message.http.custom.oci);
    CHECK_STR(parsed.http.custom.lci, message.http.custom.lci);
    CHECK_STR(parsed.http.custom.target_nf_id, "nfinst=" PEER_ID "; nfservinst=xyz");
    CHECK_STR(parsed.http.custom.access_token, "Bearer abc");
    CHECK_STR(parsed.http.custom.target_nf_group_id, "nfgid=\"udm-group-15\"");
    CHECK(parsed.http.custom.message_priority_presence && parsed.http.custom.message_priority == 0);
    CHECK(parsed.http.custom.client_credentials == NULL);
    ogs_sbi_message_free(&parsed);

    ogs_sbi_response_free(received);
    ogs_sbi_response_free(response);
}

/*
 * TS 29.500 V19.7.1 clause 5.2.3.2.2: “The header contains the HTTP/2 message priority value from 0 to 31, as defined in clause 6.8.4.”
 *
 * TS 29.500 V19.7.1 clause 5.2.3.2.2: “A message with 3gpp-Sbi-Message-Priority "0" has the highest priority.”
 *
 * A priority that is not from 0 to 31 is not sent, and one that is received is not a priority.
 */
static void test_dd7eba51b822_the_message_priority_is_from_0_to_31(void)
{
    ogs_sbi_message_t message, parsed;
    ogs_sbi_request_t *request;
    int priority;

    for (priority = 30; priority <= 33; priority++) {
        set_request_headers(&message);
        message.http.custom.message_priority = priority;
        request = ogs_sbi_build_request(&message);
        CHECK(request != NULL);
        if (!request)
            continue;
        if (priority <= 31)
            CHECK(header(request->http.headers, "3gpp-Sbi-Message-Priority") != NULL);
        else
            CHECK(header(request->http.headers, "3gpp-Sbi-Message-Priority") == NULL);
        ogs_sbi_request_free(request);
    }
    set_request_headers(&message);
    message.http.custom.message_priority = -1;
    request = ogs_sbi_build_request(&message);
    if (request) {
        CHECK(header(request->http.headers, "3gpp-Sbi-Message-Priority") == NULL);
        ogs_sbi_request_free(request);
    }

    /* a value that is received: from 0 to 31 only */
    {
        static const struct { const char *value; bool priority; int number; } cases[] = {
            { "31", true, 31 }, { "0", true, 0 }, { "32", false, 0 }, { "-1", false, 0 }, { "ten", false, 0 }, { "", false, 0 },
        };
        size_t i;

        for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
            ogs_sbi_request_t *received = ogs_sbi_request_new();

            ogs_assert(received);
            received->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_GET);
            received->h.uri = ogs_strdup("http://127.0.0.1:7777/nudr-dr/v2/subscription-data");
            ogs_sbi_header_set(received->http.headers, "3gpp-sbi-message-priority", cases[i].value);
            memset(&parsed, 0, sizeof(parsed));
            CHECK(ogs_sbi_parse_request(&parsed, received) == OGS_OK);
            CHECK(parsed.http.custom.message_priority_presence == cases[i].priority);
            if (cases[i].priority)
                CHECK(parsed.http.custom.message_priority == cases[i].number);
            ogs_sbi_message_free(&parsed);
            ogs_sbi_request_free(received);
        }
    }
}

/*
 * TS 29.500 V19.7.1 clause 5.2.3.2.1: “The HTTP client and server should include this header in every HTTP request and response messages.”
 *
 * TS 29.500 V19.7.1 clause 5.2.3.2.21: “The header shall contain the source peer information, and should contain the destination peer information if available.”
 *
 * Every request and every response that the library builds has the source: this NF instance. The destination of a request
 * is the NF instance that it is sent to, or its FQDN when the instance is not known; that of a response is the source of
 * the request.
 */
static void test_dd7eba51b822_the_peers_of_requests_and_responses(void)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request, *received;
    ogs_sbi_response_t *response;

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_GET;
    message.h.service.name = (char *)"nudr-dr";
    message.h.api.version = (char *)"v2";
    message.h.resource.component[0] = (char *)"subscription-data";

    request = ogs_sbi_build_request(&message);
    CHECK(request != NULL);
    if (!request)
        return;
    CHECK_STR(header(request->http.headers, "3gpp-Sbi-NF-Peer-Info"), "srcinst=" SELF_ID);

    /* an NF instance, then another one: the first is kept */
    ogs_sbi_request_set_peer_destination(request, PEER_ID, NULL);
    CHECK_STR(header(request->http.headers, "3gpp-Sbi-NF-Peer-Info"), "srcinst=" SELF_ID "; dstinst=" PEER_ID);
    ogs_sbi_request_set_peer_destination(request, "99999999-9999-9999-9999-999999999999", "nrf.example");
    CHECK_STR(header(request->http.headers, "3gpp-Sbi-NF-Peer-Info"), "srcinst=" SELF_ID "; dstinst=" PEER_ID);
    ogs_sbi_request_free(request);

    /* the FQDN when the instance is not known, and the instance when it is known later */
    request = ogs_sbi_build_request(&message);
    ogs_assert(request);
    ogs_sbi_request_set_peer_destination(request, NULL, "nrf.example");
    CHECK_STR(header(request->http.headers, "3gpp-Sbi-NF-Peer-Info"), "srcinst=" SELF_ID "; dstfqdn=nrf.example");

    /* the response to a request that has the FQDN: the source of the request is its destination, the FQDN its source */
    received = as_received(request);
    memset(&message, 0, sizeof(message));
    response = ogs_sbi_build_response(&message, OGS_SBI_HTTP_STATUS_OK);
    ogs_assert(response);
    CHECK_STR(header(response->http.headers, "3gpp-Sbi-NF-Peer-Info"), "srcinst=" SELF_ID);
    ogs_sbi_response_set_peer_info(response, received);
    CHECK_STR(header(response->http.headers, "3gpp-Sbi-NF-Peer-Info"),
            "srcinst=" SELF_ID "; dstinst=" SELF_ID "; srcfqdn=nrf.example");
    /* a second time gives the same */
    ogs_sbi_response_set_peer_info(response, received);
    CHECK_STR(header(response->http.headers, "3gpp-Sbi-NF-Peer-Info"),
            "srcinst=" SELF_ID "; dstinst=" SELF_ID "; srcfqdn=nrf.example");
    ogs_sbi_response_free(response);
    ogs_sbi_request_free(received);
    ogs_sbi_request_free(request);

    /* a response to a request without peers has only its source; a response without a request too */
    response = ogs_sbi_build_response(&message, OGS_SBI_HTTP_STATUS_OK);
    ogs_assert(response);
    ogs_sbi_response_set_peer_info(response, NULL);
    CHECK_STR(header(response->http.headers, "3gpp-Sbi-NF-Peer-Info"), "srcinst=" SELF_ID);
    ogs_sbi_response_free(response);
}

/*
 * TS 29.500 V19.7.1 clause 5.2.3.2.21: “Sbi-NF-Peer-Info-Header = "3gpp-Sbi-NF-Peer-Info" ":" OWS peerinfo *( ";" OWS peerinfo ) OWS”
 *
 * TS 29.500 V19.7.1 clause 5.2.3.2.21: “srcservinst (Source NF service instance): indicates the Source NF Service Instance ID, as defined in TS 29.510 [8]; if this parameter is present, srcinst shall also be present;”
 */
static void test_dd7eba51b822_the_peer_info_header_is_parsed_and_built(void)
{
    ogs_sbi_peer_info_t info;
    char *value;

    /* EXAMPLE 1 and EXAMPLE 2 of the clause */
    CHECK(ogs_sbi_peer_info_parse(&info,
                "srcinst=54804518-4191-46b3-955c-ac631f953ed8; dstinst=54804518-4191-4453-569c-ac631f74765cd"));
    CHECK_STR(info.srcinst, "54804518-4191-46b3-955c-ac631f953ed8");
    CHECK_STR(info.dstinst, "54804518-4191-4453-569c-ac631f74765cd");
    CHECK(info.dstfqdn[0] == '\0' && info.srcservinst[0] == '\0');
    CHECK(ogs_sbi_peer_info_parse(&info,
                "srcinst=54804518-4191-46b3-955c-ac631f953ed8; dstfqdn= inst1.nrf.5gc.mnc123.mcc456.3gppnetwork.org"));
    CHECK_STR(info.dstfqdn, "inst1.nrf.5gc.mnc123.mcc456.3gppnetwork.org");

    /* the other peer types, white space, a peer type that is not known */
    CHECK(ogs_sbi_peer_info_parse(&info,
                " srcinst=a ;srcservinst=b;srcscp=SCP-x.example;srcsepp=SEPP-y.example;dstinst=c;dstservinst=d;"
                "dstscp=SCP-z.example;dstsepp=SEPP-w.example;future=1 "));
    CHECK_STR(info.srcservinst, "b");
    CHECK_STR(info.srcscp, "SCP-x.example");
    CHECK_STR(info.srcsepp, "SEPP-y.example");
    CHECK_STR(info.dstservinst, "d");
    CHECK_STR(info.dstscp, "SCP-z.example");
    CHECK_STR(info.dstsepp, "SEPP-w.example");
    value = ogs_sbi_peer_info_build(&info);
    CHECK_STR(value, "srcinst=a; srcservinst=b; srcscp=SCP-x.example; srcsepp=SEPP-y.example; dstinst=c; dstservinst=d; "
            "dstscp=SCP-z.example; dstsepp=SEPP-w.example");
    ogs_free(value);

    /* not of the form of the clause */
    CHECK(!ogs_sbi_peer_info_parse(&info, "srcinst"));
    CHECK(!ogs_sbi_peer_info_parse(&info, "srcinst=a; =b"));
    CHECK(!ogs_sbi_peer_info_parse(&info, "srcinst="));
    CHECK(!ogs_sbi_peer_info_parse(&info, NULL));
    CHECK(info.srcinst[0] == '\0');

    /* an instance of a service is only with the instance */
    memset(&info, 0, sizeof(info));
    snprintf(info.srcservinst, sizeof(info.srcservinst), "svc");
    snprintf(info.dstservinst, sizeof(info.dstservinst), "svc");
    snprintf(info.dstfqdn, sizeof(info.dstfqdn), "f.example");
    value = ogs_sbi_peer_info_build(&info);
    CHECK_STR(value, "dstfqdn=f.example");
    ogs_free(value);
    memset(&info, 0, sizeof(info));
    CHECK(ogs_sbi_peer_info_build(&info) == NULL);

    /* the request that carries the peers in the message */
    {
        ogs_sbi_message_t message, parsed;
        ogs_sbi_request_t *request, *received;

        set_request_headers(&message);
        snprintf(message.http.custom.peer_info.srcservinst, OGS_SBI_PEER_INFO_LEN, "svc-1");
        snprintf(message.http.custom.peer_info.dstinst, OGS_SBI_PEER_INFO_LEN, PEER_ID);
        request = ogs_sbi_build_request(&message);
        ogs_assert(request);
        CHECK_STR(header(request->http.headers, "3gpp-Sbi-NF-Peer-Info"),
                "srcinst=" SELF_ID "; srcservinst=svc-1; dstinst=" PEER_ID);
        received = as_received(request);
        memset(&parsed, 0, sizeof(parsed));
        CHECK(ogs_sbi_parse_request(&parsed, received) == OGS_OK);
        CHECK_STR(parsed.http.custom.peer_info.srcinst, SELF_ID);
        CHECK_STR(parsed.http.custom.peer_info.srcservinst, "svc-1");
        CHECK_STR(parsed.http.custom.peer_info.dstinst, PEER_ID);
        ogs_sbi_message_free(&parsed);
        ogs_sbi_request_free(received);
        ogs_sbi_request_free(request);
    }
}

/*
 * TS 29.500 V19.7.1 clause 5.2.3.2.1: “This header is used in a service request for Indirect Communication to indicate the access scope of the service request for NF service access authorization. See clauses 6.7.3 and 6.10.11.”
 *
 * TS 29.500 V19.7.1 clause 5.2.3.2.1: “This header shall be inserted by an NF service consumer or an NF service producer originating an HTTP request message towards a different PLMN or SNPN.”
 *
 * A request to an SCP names it as its destination and has the access scope of the service (the NF service name of the
 * producer); one to a SEPP names it and has the PLMN of the NF as its Originating Network Id. What the NF set stays.
 */
static void test_dd7eba51b822_the_next_hop_of_a_request(void)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request;

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_GET;
    message.h.service.name = (char *)"nudr-dr";
    message.h.api.version = (char *)"v2";
    message.h.resource.component[0] = (char *)"subscription-data";

    request = ogs_sbi_build_request(&message);
    ogs_assert(request);
    ogs_sbi_request_set_peer_destination(request, PEER_ID, NULL);
    ogs_sbi_request_set_next_hop(request, false, "scp.example");
    CHECK_STR(header(request->http.headers, "3gpp-Sbi-NF-Peer-Info"),
            "srcinst=" SELF_ID "; dstinst=" PEER_ID "; dstscp=SCP-scp.example");
    CHECK_STR(header(request->http.headers, "3gpp-Sbi-Access-Scope"), "nudr-dr");
    CHECK(header(request->http.headers, "3gpp-Sbi-Originating-Network-Id") == NULL);
    ogs_sbi_request_free(request);

    request = ogs_sbi_build_request(&message);
    ogs_assert(request);
    ogs_sbi_request_set_next_hop(request, true, "sepp.example");
    CHECK_STR(header(request->http.headers, "3gpp-Sbi-NF-Peer-Info"), "srcinst=" SELF_ID "; dstsepp=SEPP-sepp.example");
    CHECK_STR(header(request->http.headers, "3gpp-Sbi-Originating-Network-Id"), "999-70");
    CHECK(header(request->http.headers, "3gpp-Sbi-Access-Scope") == NULL);
    ogs_sbi_request_free(request);

    /* what the NF set is not replaced */
    set_request_headers(&message);
    message.http.custom.originating_network_id = (char *)"123-456";
    message.http.custom.access_scope = (char *)"nudr-dr nudr-dr:read";
    request = ogs_sbi_build_request(&message);
    ogs_assert(request);
    ogs_sbi_request_set_next_hop(request, true, "sepp.example");
    ogs_sbi_request_set_next_hop(request, false, "scp.example");
    CHECK_STR(header(request->http.headers, "3gpp-Sbi-Originating-Network-Id"), "123-456");
    CHECK_STR(header(request->http.headers, "3gpp-Sbi-Access-Scope"), "nudr-dr nudr-dr:read");
    ogs_sbi_request_free(request);
}

int main(void)
{
    char dir[] = "/tmp/sbi-custom-headers-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "sbi-custom-headers", "-c", path, NULL };

    if (!mkdtemp(dir)) return 2;
    snprintf(path, sizeof(path), "%s/udm.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return 2;
    fputs("logger:\n  level: error\nglobal:\n  max:\n    ue: 64\n", fp);
    fclose(fp);
    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot initialise the application\n");
        return 2;
    }
    unlink(path);
    rmdir(dir);

    ogs_sbi_context_init(OpenAPI_nf_type_UDM);
    ogs_sbi_nf_instance_set_id(ogs_sbi_self()->nf_instance, SELF_ID);
    ogs_plmn_id_build(&ogs_local_conf()->serving_plmn_id[0], 999, 70, 2);
    ogs_local_conf()->num_of_serving_plmn_id = 1;
    ogs_local_conf()->time.message.duration = ogs_time_from_sec(10);

    test_dd7eba51b822_e69449f6b7e5_the_custom_headers_of_a_request();
    test_dd7eba51b822_the_custom_headers_of_a_response();
    test_dd7eba51b822_the_message_priority_is_from_0_to_31();
    test_dd7eba51b822_the_peers_of_requests_and_responses();
    test_dd7eba51b822_the_peer_info_header_is_parsed_and_built();
    test_dd7eba51b822_the_next_hop_of_a_request();

    ogs_sbi_context_final();
    ogs_app_terminate();
    printf("sbi-custom-headers: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
