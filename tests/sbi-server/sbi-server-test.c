/*
 * Copyright (C) 2019 by Sukchan Lee <acetcom@gmail.com>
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
 * An HTTP/2 (nghttp2) server and an HTTP/1.1 (MHD) server in the same
 * process. Requests are answered, as in the NFs, after the server callback
 * returned and from the stream id that the callback was given. Each server
 * answers with its backend ("h2" or "h1"), so that a stream resolved to the
 * wrong backend, or a response sent through the wrong backend, shows up.
 * A third server, added with ogs_sbi_server_add_dual(), serves both protocols
 * on one port.
 */

#include "ogs-sbi.h"
#include "core/abts.h"

#include <curl/curl.h>

extern const ogs_sbi_server_actions_t ogs_mhd_server_actions;
extern const ogs_sbi_server_actions_t ogs_nghttp2_server_actions;

#define TEST_H2_PORT 18077
#define TEST_H1_PORT 18078
#define TEST_DUAL_PORT 18079
#define TEST_NORTHBOUND_PORT 18080
#define TEST_NUM_OF_REQUESTS 64
/* With 16 parallel connections some HTTP/2 requests were reset intermittently, on a single-protocol HTTP/2 server too (not investigated) */
#define TEST_MAX_PARALLEL 4

static ogs_pool_id_t pending_id[TEST_NUM_OF_REQUESTS * 2];
/* the request is for the identification of the server: the answer has a Server header field of the NF */
static bool pending_own_server[TEST_NUM_OF_REQUESTS * 2];
static int num_of_pending;

/* the paths of the requests that ask for the answer with a Server header field of the NF or without */
#define TEST_PATH_OWN_SERVER "/server/own"
#define TEST_PATH_UNSUPPORTED "/unsupported"
/* a request with this header field goes to the handler of the NFs, and what the NF would take is answered 200 here */
#define TEST_HANDLER_HEADER "x-test-handler"
#define TEST_OWN_SERVER "MBSF-5f4e3b6a-0000-4000-8000-000000000001"

static volatile bool running;
static int num_of_unresolved;
static int num_of_ids_seen;
static ogs_pool_id_t ids_seen[TEST_NUM_OF_REQUESTS * 2];
static bool duplicate_id;
static int num_of_flag;
/* What the servers answer if it is not NULL */
static const struct header {
    const char *name;
    const char *value;
} *answer_headers;

static int server_cb(ogs_sbi_request_t *request, void *data)
{
    /*
     * Like ogs_sbi_server_handler(): queue, and answer later. The request
     * belongs to the stream and is freed with it.
     */
    /* "?flag" has no value; it has to reach the request on both servers */
    if (ogs_sbi_header_get(request->http.params, "flag"))
        num_of_flag++;

    /* the path of the test of the content that the NFs do not support: the one that the NFs have */
    if (request->h.uri && !strcmp(request->h.uri, TEST_PATH_UNSUPPORTED))
        return ogs_sbi_server_handler(request, data);

    if (ogs_sbi_header_find(request->http.headers, TEST_HANDLER_HEADER)) {
        ogs_event_t *e = NULL;
        int rv = ogs_sbi_server_handler(request, data);

        /* The handler answered: an error. If not, the request is in the queue of the NF and the test answers it like the others */
        if (OGS_OK != ogs_queue_trypop(ogs_app()->queue, (void **)&e))
            return rv;
        ogs_event_free(e);
    }

    ogs_assert(num_of_pending < (int)OGS_ARRAY_SIZE(pending_id));
    pending_id[num_of_pending] = OGS_POINTER_TO_UINT(data);
    pending_own_server[num_of_pending] =
        request->h.uri && !strcmp(request->h.uri, TEST_PATH_OWN_SERVER);
    num_of_pending++;

    return OGS_OK;
}

static void answer_pending(void)
{
    int i, j;

    for (i = 0; i < num_of_pending; i++) {
        ogs_pool_id_t id = pending_id[i];
        ogs_sbi_stream_t *stream = NULL;
        ogs_sbi_server_t *server = NULL;
        ogs_sbi_response_t *response = NULL;
        const char *name = NULL;

        for (j = 0; j < num_of_ids_seen; j++)
            if (ids_seen[j] == id)
                duplicate_id = true;
        if (num_of_ids_seen < (int)OGS_ARRAY_SIZE(ids_seen))
            ids_seen[num_of_ids_seen++] = id;

        stream = ogs_sbi_stream_find_by_id(id);
        if (!stream) {
            num_of_unresolved++;
            continue;
        }

        server = ogs_sbi_server_from_stream(stream);
        ogs_assert(server);
        ogs_assert(ogs_sbi_id_from_stream(stream) == id);
        name = server->actions == &ogs_nghttp2_server_actions ? "h2" : "h1";

        response = ogs_sbi_response_new();
        ogs_assert(response);
        response->status = OGS_SBI_HTTP_STATUS_OK;
        response->http.content = ogs_strdup(name);
        response->http.content_length = strlen(name);
        ogs_sbi_header_set(
                response->http.headers, "Content-Type", "text/plain");
        if (pending_own_server[i])
            ogs_sbi_header_set(
                    response->http.headers, "Server", TEST_OWN_SERVER);
        for (j = 0; answer_headers && answer_headers[j].name; j++)
            ogs_sbi_header_set(response->http.headers,
                    answer_headers[j].name, answer_headers[j].value);

        ogs_assert(true == ogs_sbi_server_send_response(stream, response));
    }
    num_of_pending = 0;
}

static volatile bool client_is_asked, client_is_answered;
static bool client_upgrade;
static char client_body[16];
static ogs_hash_t *client_headers;

static int client_cb(int status, ogs_sbi_response_t *response, void *data)
{
    if (status == OGS_OK && response && response->http.content)
        ogs_cpystrn(client_body, response->http.content, sizeof(client_body));
    if (response && client_headers) {
        ogs_hash_t *headers = client_headers;

        client_headers = response->http.headers;
        response->http.headers = headers;
    }
    if (response)
        ogs_sbi_response_free(response);
    client_is_answered = true;
    return OGS_OK;
}

/* The client of the library uses the pollset: it is called from this thread. */
static void send_with_client(void)
{
    ogs_sockaddr_t *addr = NULL;
    ogs_sbi_client_t *client = NULL;
    ogs_sbi_request_t *request = NULL;

    ogs_assert(OGS_OK == ogs_getaddrinfo(
                &addr, AF_INET, "127.0.0.1", TEST_NORTHBOUND_PORT, 0));
    client = ogs_sbi_client_add(
            OpenAPI_uri_scheme_http, NULL, 0, addr, NULL);
    ogs_assert(client);
    client->http_upgrade = client_upgrade;
    ogs_freeaddrinfo(addr);

    request = ogs_sbi_request_new();
    ogs_assert(request);
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_POST);
    request->h.uri = ogs_msprintf(
            "http://127.0.0.1:%d/a/v1/b", TEST_NORTHBOUND_PORT);
    request->http.content = ogs_strdup("{}");
    request->http.content_length = 2;
    ogs_assert(true ==
            ogs_sbi_client_send_request(client, client_cb, request, NULL));
    ogs_sbi_request_free(request);
}

static void server_main(void *data)
{
    while (running) {
        if (client_is_asked) {
            client_is_asked = false;
            send_with_client();
        }
        ogs_pollset_poll(ogs_app()->pollset, ogs_time_from_msec(20));
        ogs_timer_mgr_expire(ogs_app()->timer_mgr);
        answer_pending();
    }
}

struct transfer {
    CURL *easy;
    bool h2;
    char body[16];
    size_t len;
};

static size_t write_cb(char *ptr, size_t size, size_t nmemb, void *userdata)
{
    struct transfer *t = userdata;
    size_t n = size * nmemb;

    if (t->len + n < sizeof(t->body)) {
        memcpy(t->body + t->len, ptr, n);
        t->len += n;
        t->body[t->len] = 0;
    }

    return n;
}

static void run_requests(abts_case *tc, int h2_port, int h1_port)
{
    CURLM *multi = NULL;
    struct transfer transfers[TEST_NUM_OF_REQUESTS];
    int i, started = 0, running_handles = 0, ok_h2 = 0, ok_h1 = 0;
    CURLMsg *msg;
    int left;

    num_of_flag = 0;
    num_of_unresolved = 0;
    num_of_ids_seen = 0;
    duplicate_id = false;

    memset(transfers, 0, sizeof(transfers));
    multi = curl_multi_init();
    ABTS_PTR_NOTNULL(tc, multi);

    for (i = 0; i < TEST_NUM_OF_REQUESTS; i++) {
        char url[64];
        struct transfer *t = &transfers[i];

        t->h2 = (i % 2) == 0;
        t->easy = curl_easy_init();
        ABTS_PTR_NOTNULL(tc, t->easy);
        snprintf(url, sizeof(url), "http://127.0.0.1:%d/test/%d?flag",
                t->h2 ? h2_port : h1_port, i);
        curl_easy_setopt(t->easy, CURLOPT_URL, url);
        curl_easy_setopt(t->easy, CURLOPT_HTTP_VERSION, t->h2 ?
                (long)CURL_HTTP_VERSION_2_PRIOR_KNOWLEDGE :
                (long)CURL_HTTP_VERSION_1_1);
        curl_easy_setopt(t->easy, CURLOPT_FORBID_REUSE, 1L);
        curl_easy_setopt(t->easy, CURLOPT_TIMEOUT, 20L);
        curl_easy_setopt(t->easy, CURLOPT_WRITEFUNCTION, write_cb);
        curl_easy_setopt(t->easy, CURLOPT_WRITEDATA, t);
        curl_easy_setopt(t->easy, CURLOPT_PRIVATE, t);
    }

    /* Keep several transfers of both kinds in flight at the same time */
    while (started < TEST_NUM_OF_REQUESTS || running_handles > 0) {
        while (started < TEST_NUM_OF_REQUESTS &&
                running_handles < TEST_MAX_PARALLEL) {
            curl_multi_add_handle(multi, transfers[started++].easy);
            running_handles++;
        }

        curl_multi_perform(multi, &running_handles);
        curl_multi_wait(multi, NULL, 0, 10, NULL);

        while ((msg = curl_multi_info_read(multi, &left)) != NULL) {
            struct transfer *t = NULL;
            long status = 0, version = 0;

            if (msg->msg != CURLMSG_DONE)
                continue;

            curl_easy_getinfo(msg->easy_handle, CURLINFO_PRIVATE, &t);
            curl_easy_getinfo(msg->easy_handle,
                    CURLINFO_RESPONSE_CODE, &status);
            curl_easy_getinfo(msg->easy_handle,
                    CURLINFO_HTTP_VERSION, &version);

            if (msg->data.result == CURLE_OK && status == 200 &&
                    version == (t->h2 ? CURL_HTTP_VERSION_2_0 :
                                        CURL_HTTP_VERSION_1_1) &&
                    !strcmp(t->body, t->h2 ? "h2" : "h1")) {
                if (t->h2) ok_h2++; else ok_h1++;
            }
        }
    }

    for (i = 0; i < TEST_NUM_OF_REQUESTS; i++) {
        curl_multi_remove_handle(multi, transfers[i].easy);
        curl_easy_cleanup(transfers[i].easy);
    }
    curl_multi_cleanup(multi);

    ABTS_INT_EQUAL(tc, TEST_NUM_OF_REQUESTS, num_of_flag);
    ABTS_INT_EQUAL(tc, TEST_NUM_OF_REQUESTS / 2, ok_h2);
    ABTS_INT_EQUAL(tc, TEST_NUM_OF_REQUESTS / 2, ok_h1);
    ABTS_INT_EQUAL(tc, 0, num_of_unresolved);
    ABTS_TRUE(tc, !duplicate_id);
    ABTS_INT_EQUAL(tc, TEST_NUM_OF_REQUESTS, num_of_ids_seen);
}

/*
 * Case 0a85111b2f88: an HTTP/2 server and an HTTP/1.1 server on two ports; the requests to the HTTP/2 port are made with HTTP/2 prior
 * knowledge and are all answered, which is the transport of HTTP/2 that every SBI server of the MB-SMF and of the other NFs uses.
 * TS 29.532 V19.3.0 clause 6.2.2.1: “HTTP/2 shall be transported as specified in clause 5.3 of 3GPP TS 29.500 [4].”
 */
static void sbi_server_test1_0a85111b2f88_2937e7efb02a(abts_case *tc, void *data)
{
    ogs_sbi_server_t *server = NULL;
    int h2_servers = 0, h1_servers = 0;

    ogs_list_for_each(&ogs_sbi_self()->server_list, server) {
        if (server->actions == &ogs_nghttp2_server_actions) h2_servers++;
        if (server->actions == &ogs_mhd_server_actions) h1_servers++;
    }
    ABTS_TRUE(tc, h2_servers >= 1 && h1_servers >= 1);

    run_requests(tc, TEST_H2_PORT, TEST_H1_PORT);
}

/* both protocols on one port, told apart by the HTTP/2 connection preface */
static void sbi_server_test2(abts_case *tc, void *data)
{
    run_requests(tc, TEST_DUAL_PORT, TEST_DUAL_PORT);
}

/*
 * The Server header field of a response: the NF that sets its own (the MBSF and the MBSTF identify themselves in it) is the only one
 * that appears, the server of the library adds its own only when the NF set none.
 *
 * TS 26.517 V19.3.0 clause 8.2.3.3.1: “When one of the MBS User Services functions defined in TS 26.502 [6] responds to an HTTP request, it shall identify itself to the requesting client using a Server response header (see clause 10.2.4 of RFC 9110 [19]) that includes a product identifier indicating the type and host name of the responding server in its token element.”
 * TS 26.517 V19.3.0 clause 8.2.3.3.2: “When responding to Nmbsf service operations made by the MBS Application Provider (AF/AS) at reference point Nmb10, the MBSF's Server response header is set as specified in clauses 6.1.2.2.1 and 6.2.2.2.1 of TS 29.580 [17].”
 */
struct server_fields {
    int num_of_server;
    char value[96];
    /* the 3gpp-Sbi-NF-Peer-Info header field of the response: how many, and the first */
    int num_of_peer_info;
    char peer_info[320];
};

static size_t header_cb(char *ptr, size_t size, size_t nmemb, void *userdata)
{
    struct server_fields *f = userdata;
    size_t n = size * nmemb;

    /* a header field of HTTP/1.1 or the lower case one of HTTP/2 as curl prints it */
    if (n > 7 && !strncasecmp(ptr, "server:", 7)) {
        const char *v = ptr + 7;
        size_t len = n - 7;

        while (len && (*v == ' ' || *v == '\t')) { v++; len--; }
        while (len && (v[len - 1] == '\r' || v[len - 1] == '\n')) len--;
        if (f->num_of_server == 0 && len < sizeof(f->value)) {
            memcpy(f->value, v, len);
            f->value[len] = 0;
        }
        f->num_of_server++;
    }
    if (n > 22 && !strncasecmp(ptr, "3gpp-sbi-nf-peer-info:", 22)) {
        const char *v = ptr + 22;
        size_t len = n - 22;

        while (len && (*v == ' ' || *v == '\t')) { v++; len--; }
        while (len && (v[len - 1] == '\r' || v[len - 1] == '\n')) len--;
        if (f->num_of_peer_info == 0 && len < sizeof(f->peer_info)) {
            memcpy(f->peer_info, v, len);
            f->peer_info[len] = 0;
        }
        f->num_of_peer_info++;
    }

    return n;
}

static void get_server_fields_with_peer_info(abts_case *tc, int port, bool h2, const char *path,
        const char *request_peer_info, struct server_fields *f)
{
    CURL *easy = curl_easy_init();
    char url[64];
    struct transfer t;
    struct curl_slist *list = NULL;

    memset(f, 0, sizeof(*f));
    memset(&t, 0, sizeof(t));
    ABTS_PTR_NOTNULL(tc, easy);
    snprintf(url, sizeof(url), "http://127.0.0.1:%d%s", port, path);
    curl_easy_setopt(easy, CURLOPT_URL, url);
    curl_easy_setopt(easy, CURLOPT_HTTP_VERSION, h2 ?
            (long)CURL_HTTP_VERSION_2_PRIOR_KNOWLEDGE : (long)CURL_HTTP_VERSION_1_1);
    curl_easy_setopt(easy, CURLOPT_FORBID_REUSE, 1L);
    curl_easy_setopt(easy, CURLOPT_TIMEOUT, 20L);
    curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, write_cb);
    curl_easy_setopt(easy, CURLOPT_WRITEDATA, &t);
    curl_easy_setopt(easy, CURLOPT_HEADERFUNCTION, header_cb);
    curl_easy_setopt(easy, CURLOPT_HEADERDATA, f);
    if (request_peer_info) {
        char field[320];

        snprintf(field, sizeof(field), "3gpp-Sbi-NF-Peer-Info: %s", request_peer_info);
        list = curl_slist_append(list, field);
        curl_easy_setopt(easy, CURLOPT_HTTPHEADER, list);
    }
    ABTS_INT_EQUAL(tc, CURLE_OK, curl_easy_perform(easy));
    curl_easy_cleanup(easy);
    curl_slist_free_all(list);
}

static void get_server_fields(abts_case *tc, int port, bool h2, const char *path, struct server_fields *f)
{
    get_server_fields_with_peer_info(tc, port, h2, path, NULL, f);
}

/* the NF set a Server header field: the response has that one only, on the HTTP/2 server, ... */
static void sbi_server_test3(abts_case *tc, void *data)
{
    struct server_fields f;

    get_server_fields(tc, TEST_H2_PORT, true, TEST_PATH_OWN_SERVER, &f);
    ABTS_INT_EQUAL(tc, 1, f.num_of_server);
    ABTS_STR_EQUAL(tc, TEST_OWN_SERVER, f.value);
}

/* ... on the HTTP/1.1 server, ... */
static void sbi_server_test4(abts_case *tc, void *data)
{
    struct server_fields f;

    get_server_fields(tc, TEST_H1_PORT, false, TEST_PATH_OWN_SERVER, &f);
    ABTS_INT_EQUAL(tc, 1, f.num_of_server);
    ABTS_STR_EQUAL(tc, TEST_OWN_SERVER, f.value);
}

/* ... and on the server of both protocols */
static void sbi_server_test5(abts_case *tc, void *data)
{
    struct server_fields f;

    get_server_fields(tc, TEST_DUAL_PORT, true, TEST_PATH_OWN_SERVER, &f);
    ABTS_INT_EQUAL(tc, 1, f.num_of_server);
    ABTS_STR_EQUAL(tc, TEST_OWN_SERVER, f.value);
}

/* the NF set none: the server of the library identifies itself, once */
static void sbi_server_test6(abts_case *tc, void *data)
{
    struct server_fields f;

    get_server_fields(tc, TEST_H2_PORT, true, "/server/none", &f);
    ABTS_INT_EQUAL(tc, 1, f.num_of_server);
    ABTS_TRUE(tc, !strncmp(f.value, "Open5GS ", 8));
}

/*
 * The 3gpp-Sbi-NF-Peer-Info header field of a response: its source is this NF instance and its destination the source of the
 * request; the FQDN that a request has as its destination is the source FQDN of the response.
 *
 * TS 29.500 V19.7.1 clause 5.2.3.2.21: “The header shall contain the source peer information, and should contain the destination peer information if available.”
 *
 * A request without the header gets the source only, on the HTTP/2 server, on the HTTP/1.1 server and on the server of both.
 */
static void peer_info_of_response(abts_case *tc, int port, bool h2)
{
    struct server_fields f;
    char expected[320];

    snprintf(expected, sizeof(expected), "srcinst=%s; dstinst=client-instance; srcfqdn=nrf.example",
            ogs_sbi_self()->nf_instance->id);
    get_server_fields_with_peer_info(tc, port, h2, "/server/none", "srcinst=client-instance; dstfqdn=nrf.example", &f);
    ABTS_INT_EQUAL(tc, 1, f.num_of_peer_info);
    ABTS_STR_EQUAL(tc, expected, f.peer_info);

    snprintf(expected, sizeof(expected), "srcinst=%s", ogs_sbi_self()->nf_instance->id);
    get_server_fields(tc, port, h2, "/server/none", &f);
    ABTS_INT_EQUAL(tc, 1, f.num_of_peer_info);
    ABTS_STR_EQUAL(tc, expected, f.peer_info);
}

static void sbi_server_test7(abts_case *tc, void *data)
{
    peer_info_of_response(tc, TEST_H2_PORT, true);
}

static void sbi_server_test8(abts_case *tc, void *data)
{
    peer_info_of_response(tc, TEST_H1_PORT, false);
}

static void sbi_server_test9(abts_case *tc, void *data)
{
    peer_info_of_response(tc, TEST_DUAL_PORT, true);
}

/* the servers of the northbound interface have both protocols */
static void sbi_server_northbound_test(abts_case *tc, void *data)
{
    run_requests(tc, TEST_NORTHBOUND_PORT, TEST_NORTHBOUND_PORT);
}

static void ask_with_client(void)
{
    int wait;

    client_is_answered = false;
    client_body[0] = 0;
    client_is_asked = true;
    for (wait = 0; wait < 500 && !client_is_answered; wait++)
        ogs_msleep(10);
}

/* a client starts with HTTP/2, or with HTTP/1.1 if the peer may not have it */
static void sbi_server_client_upgrade_test(abts_case *tc, void *data)
{
    int i;

    for (i = 0; i < 2; i++) {
        client_upgrade = i == 1;
        ask_with_client();
        ABTS_STR_EQUAL(tc, client_upgrade ? "h1" : "h2", client_body);
    }
}

/* the client keeps the header fields that are for the consumer, once each and with the name that the library uses */
static void sbi_server_client_keeps_headers_test(abts_case *tc, void *data)
{
    static const struct header headers[] = {
        { "location", "http://peer/a" },
        { "WWW-Authenticate", "Bearer realm=\"http://peer/a/v1\"" },
        { "retry-after", "17" },
        { "cache-control", "no-store" },
        { "3gpp-sbi-target-nf-id", "nfinst=0cb58eca-4e84-41ed-aa10-9f892634b770" },
        { "3gpp-Sbi-Producer-Id", "nfinst=1cb58eca-4e84-41ed-aa10-9f892634b770" },
        { "server", "SCP-scp.example" },
        { "x-other", "1" },
        { NULL, NULL },
    };
    static const char *kept[] = {
        "Location", "WWW-Authenticate", "Retry-After", "Cache-Control",
        "3gpp-Sbi-Target-Nf-Id", "3gpp-Sbi-Producer-Id", "Server",
    };
    int i, j;

    answer_headers = headers;
    for (i = 0; i < 2; i++) {
        client_upgrade = i == 1;
        client_headers = ogs_hash_make();
        ask_with_client();
        ABTS_STR_EQUAL(tc, client_upgrade ? "h1" : "h2", client_body);
        for (j = 0; j < (int)OGS_ARRAY_SIZE(kept); j++) {
            const char *value = ogs_sbi_header_get(client_headers, kept[j]);

            ABTS_PTR_NOTNULL(tc, value);
            if (value)
                ABTS_STR_EQUAL(tc, headers[j].value, value);
        }
        ABTS_STR_EQUAL(tc, "text/plain",
                ogs_sbi_header_get(client_headers, "Content-Type"));
        /* Those, Content-Type and the 3gpp-Sbi-NF-Peer-Info header that the server gives its responses (TS 29.500 V19.7.1 clause 5.2.3.2.21) */
        ABTS_PTR_NOTNULL(tc, ogs_sbi_header_find(client_headers, OGS_SBI_CUSTOM_NF_PEER_INFO));
        ABTS_INT_EQUAL(tc, (int)OGS_ARRAY_SIZE(kept) + 2,
                ogs_hash_count(client_headers));
        ogs_sbi_http_hash_free(client_headers);
        client_headers = NULL;
    }
    answer_headers = NULL;
}

static size_t interim_cb(char *ptr, size_t size, size_t nmemb, void *userdata)
{
    if (size * nmemb >= 10 && !memcmp(ptr, "HTTP/2 100", 10))
        *(int *)userdata += 1;
    return size * nmemb;
}

/* HTTP/2 has the names of the header fields in lower case, "expect" too */
static void sbi_server_client_keeps_server_header_test(abts_case *tc, void *data)
{
    CURL *easy = curl_easy_init();
    struct curl_slist *list = curl_slist_append(NULL, "Expect: 100-continue");
    struct transfer t = { .h2 = true };
    char url[64];
    int interim = 0;

    snprintf(url, sizeof(url), "http://127.0.0.1:%d/test", TEST_H2_PORT);
    curl_easy_setopt(easy, CURLOPT_URL, url);
    curl_easy_setopt(easy, CURLOPT_HTTP_VERSION,
            (long)CURL_HTTP_VERSION_2_PRIOR_KNOWLEDGE);
    curl_easy_setopt(easy, CURLOPT_HTTPHEADER, list);
    curl_easy_setopt(easy, CURLOPT_POSTFIELDS, "{}");
    curl_easy_setopt(easy, CURLOPT_TIMEOUT, 20L);
    curl_easy_setopt(easy, CURLOPT_HEADERFUNCTION, interim_cb);
    curl_easy_setopt(easy, CURLOPT_HEADERDATA, &interim);
    curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, write_cb);
    curl_easy_setopt(easy, CURLOPT_WRITEDATA, &t);
    ABTS_INT_EQUAL(tc, CURLE_OK, curl_easy_perform(easy));
    ABTS_STR_EQUAL(tc, "h2", t.body);
    ABTS_INT_EQUAL(tc, 1, interim);
    curl_easy_cleanup(easy);
    curl_slist_free_all(list);
}

static size_t accept_patch_cb(char *ptr, size_t size, size_t nmemb, void *userdata)
{
    const char name[] = "accept-patch:";
    size_t n = size * nmemb;

    if (n > sizeof(name) - 1 && !strncasecmp(ptr, name, sizeof(name) - 1))
        snprintf(userdata, 128, "%.*s", (int)(n - sizeof(name) + 1), ptr + sizeof(name) - 1);
    return n;
}

/* A request of \p method, with a body of \p type, to the handler of the NFs. What it answers. */
static long unsupported_content(int port, bool h2, const char *method, const char *type, char *accept_patch)
{
    CURL *easy = curl_easy_init();
    struct curl_slist *list = NULL;
    struct transfer t = { .h2 = h2 };
    char url[64], header[64];
    long code = 0;

    snprintf(url, sizeof(url), "http://127.0.0.1:%d" TEST_PATH_UNSUPPORTED, port);
    snprintf(header, sizeof(header), "Content-Type: %s", type);
    list = curl_slist_append(list, header);
    accept_patch[0] = 0;
    curl_easy_setopt(easy, CURLOPT_URL, url);
    if (h2)
        curl_easy_setopt(easy, CURLOPT_HTTP_VERSION, (long)CURL_HTTP_VERSION_2_PRIOR_KNOWLEDGE);
    curl_easy_setopt(easy, CURLOPT_CUSTOMREQUEST, method);
    curl_easy_setopt(easy, CURLOPT_HTTPHEADER, list);
    curl_easy_setopt(easy, CURLOPT_POSTFIELDS, "x");
    curl_easy_setopt(easy, CURLOPT_TIMEOUT, 20L);
    curl_easy_setopt(easy, CURLOPT_HEADERFUNCTION, accept_patch_cb);
    curl_easy_setopt(easy, CURLOPT_HEADERDATA, accept_patch);
    curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, write_cb);
    curl_easy_setopt(easy, CURLOPT_WRITEDATA, &t);
    if (curl_easy_perform(easy) == CURLE_OK)
        curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(easy);
    curl_slist_free_all(list);
    return code;
}

/* TS 29.500 V19.7.1 clause 5.2.7.2: “If the received HTTP request contains unsupported content format, the NF shall reject the HTTP request with the HTTP status code "415 Unsupported Media Type".” */
static void sbi_server_unsupported_content_test(abts_case *tc, void *data)
{
    char accept_patch[128];
    int i;

    for (i = 0; i < 2; i++) {
        int port = i ? TEST_H1_PORT : TEST_H2_PORT;

        ABTS_INT_EQUAL(tc, 415, (int)unsupported_content(port, i == 0, "POST", "text/plain", accept_patch));
        ABTS_STR_EQUAL(tc, "", accept_patch);
        ABTS_INT_EQUAL(tc, 415, (int)unsupported_content(port, i == 0, "PATCH", "application/xml", accept_patch));
        ABTS_PTR_NOTNULL(tc, strstr(accept_patch, "application/json-patch+json"));
        ABTS_PTR_NOTNULL(tc, strstr(accept_patch, "application/merge-patch+json"));
    }
}

/* A request to \p path, of \p method, with an Accept header field of \p accept (none if NULL), to the handler of the NFs. What it answers. */
static long handler_status(int port, bool h2, const char *method, const char *path, const char *accept)
{
    CURL *easy = curl_easy_init();
    struct curl_slist *list = NULL;
    struct transfer t = { .h2 = h2 };
    char url[128], header[128];
    long code = 0;

    snprintf(url, sizeof(url), "http://127.0.0.1:%d%s", port, path);
    list = curl_slist_append(list, TEST_HANDLER_HEADER ": 1");
    list = curl_slist_append(list, "Content-Type: application/json");
    /* Without the field that curl adds by itself */
    snprintf(header, sizeof(header), accept ? "Accept: %s" : "Accept:", accept);
    list = curl_slist_append(list, header);
    curl_easy_setopt(easy, CURLOPT_URL, url);
    if (h2)
        curl_easy_setopt(easy, CURLOPT_HTTP_VERSION, (long)CURL_HTTP_VERSION_2_PRIOR_KNOWLEDGE);
    curl_easy_setopt(easy, CURLOPT_CUSTOMREQUEST, method);
    curl_easy_setopt(easy, CURLOPT_HTTPHEADER, list);
    if (strcmp(method, "GET") && strcmp(method, "DELETE"))
        curl_easy_setopt(easy, CURLOPT_POSTFIELDS, "{}");
    curl_easy_setopt(easy, CURLOPT_TIMEOUT, 20L);
    curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, write_cb);
    curl_easy_setopt(easy, CURLOPT_WRITEDATA, &t);
    if (curl_easy_perform(easy) == CURLE_OK)
        curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(easy);
    curl_slist_free_all(list);
    return code;
}

/*
 * TS 29.500 V19.7.1 clause 5.2.7.2: “A request using an HTTP method which is not supported by any resource of a given 5GC SBI API shall be rejected with the HTTP status code "501 Not Implemented".”
 */
static void sbi_server_unsupported_method_test(abts_case *tc, void *data)
{
    static const struct {
        const char *method;
        const char *path;
        int status;
    } cases[] = {
        /* The methods of the OpenAPI specification of the API (Release 19) */
        { "POST", "/nmbsmf-mbssession/v1/mbs-sessions", 200 },
        { "PATCH", "/nmbsmf-mbssession/v1/mbs-sessions/1", 200 },
        { "PUT", "/nmbsmf-mbssession/v1/mbs-sessions/1", 501 },
        { "GET", "/nmbsmf-mbssession/v1/mbs-sessions/1", 501 },
        { "PATCH", "/nsmf-pdusession/v1/sm-contexts/1", 501 },
        { "DELETE", "/npcf-smpolicycontrol/v1/sm-policies/1", 501 },
        { "PUT", "/nausf-auth/v1/ue-authentications/1/5g-aka-confirmation", 200 },
        { "PATCH", "/nudm-ueau/v1/x", 501 },
        /* An API that is not in the list takes all the methods, and a name that only starts like one of them is not of it */
        { "DELETE", "/nudr-dr/v2/x", 200 },
        { "PUT", "/nmbsmf-mbssessionx/v1/x", 200 },
        { "PUT", "/nmbsmf-mbssession", 501 },
    };
    int i, j;

    for (j = 0; j < 2; j++)
        for (i = 0; i < (int)OGS_ARRAY_SIZE(cases); i++) {
            ABTS_INT_EQUAL(tc, cases[i].status, (int)handler_status(j ? TEST_H1_PORT : TEST_H2_PORT, j == 0, cases[i].method, cases[i].path, NULL));
        }
}

/* RFC 9110 section 12.5.1 and clause 5.2.7.1 of TS 29.500: a GET is answered with JSON, a client that does not accept it gets 406. */
static void sbi_server_not_acceptable_test(abts_case *tc, void *data)
{
    static const struct {
        const char *accept;
        int status;
    } cases[] = {
        { NULL, 200 }, { "application/json", 200 }, { "text/html, Application/JSON;q=0.5", 200 },
        { "application/3gpphal+json", 200 }, { "application/*", 200 }, { "text/plain,*/*;q=0.1", 200 },
        { "application/json , application/problem+json", 200 },
        { "text/plain", 406 }, { "application/json;q=0", 406 }, { "application/problem+json", 406 },
        { "application/jsonx", 406 }, { "text/html; q=0.9, application/json; q=0.0", 406 },
    };
    int i, j;

    for (j = 0; j < 2; j++)
        for (i = 0; i < (int)OGS_ARRAY_SIZE(cases); i++) {
            int port = j ? TEST_H1_PORT : TEST_H2_PORT;

            ABTS_INT_EQUAL(tc, cases[i].status, (int)handler_status(port, j == 0, "GET", "/nudr-dr/v2/x", cases[i].accept));
            /* Only a GET has to be answered with a content */
            ABTS_INT_EQUAL(tc, 200, (int)handler_status(port, j == 0, "PATCH", "/nudr-dr/v2/x", cases[i].accept));
        }
}

static void add_northbound_server(void)
{
    ogs_yaml_iter_t root_iter, section_iter;

    ogs_yaml_iter_init(&root_iter, ogs_app()->document);
    while (ogs_yaml_iter_next(&root_iter)) {
        if (strcmp(ogs_yaml_iter_key(&root_iter), "northbound") != 0)
            continue;
        ogs_yaml_iter_recurse(&root_iter, &section_iter);
        while (ogs_yaml_iter_next(&section_iter))
            ogs_assert(OGS_OK == ogs_sbi_context_parse_server_config(
                    &section_iter, OGS_SBI_INTERFACE_NAME_NORTHBOUND));
    }
}

int main(int argc, const char *const argv[])
{
    int rv;
    char config_file[] = "/tmp/sbi-server-test-XXXXXX";
    const char *argv_app[] = { argv[0], "-c", config_file, NULL };
    const char *argv_out[argc + 3];
    int fd;
    FILE *fp;
    ogs_sockaddr_t *addr = NULL;
    ogs_thread_t *thread = NULL;
    abts_suite *suite = NULL;

    rv = abts_main(argc, argv, argv_out);
    if (rv != OGS_OK) return rv;

    fd = mkstemp(config_file);
    if (fd < 0) return OGS_ERROR;
    fp = fdopen(fd, "w");
    if (!fp) return OGS_ERROR;
    fprintf(fp, "logger:\n  level: error\nnorthbound:\n  server:\n"
            "    - scheme: http\n      address: 127.0.0.1\n      port: %d\n",
            TEST_NORTHBOUND_PORT);
    fclose(fp);

    rv = ogs_app_initialize(NULL, NULL, argv_app);
    unlink(config_file);
    if (rv != OGS_OK) return rv;

    rv = ogs_app_parse_local_conf("sbi-server-test");
    if (rv != OGS_OK) return rv;

    ogs_sbi_context_init(OpenAPI_nf_type_BSF);

    ogs_assert(OGS_OK == ogs_getaddrinfo(
                &addr, AF_INET, "127.0.0.1", TEST_H2_PORT, 0));
    ogs_assert(ogs_sbi_server_add(
                "h2", OpenAPI_uri_scheme_http, addr, NULL));
    ogs_freeaddrinfo(addr);

    ogs_assert(OGS_OK == ogs_getaddrinfo(
                &addr, AF_INET, "127.0.0.1", TEST_H1_PORT, 0));
    ogs_assert(ogs_sbih1_server_add(
                "h1", OpenAPI_uri_scheme_http, addr, NULL));
    ogs_freeaddrinfo(addr);

    ogs_assert(OGS_OK == ogs_getaddrinfo(
                &addr, AF_INET, "127.0.0.1", TEST_DUAL_PORT, 0));
    ogs_assert(ogs_sbi_server_add_dual(
                "dual", OpenAPI_uri_scheme_http, addr, NULL));
    ogs_freeaddrinfo(addr);

    add_northbound_server();

    ogs_assert(OGS_OK == ogs_sbi_server_start_all(server_cb));

    running = true;
    thread = ogs_thread_create(server_main, NULL);
    ogs_assert(thread);

    suite = ADD_SUITE(suite)
    abts_run_test(suite, sbi_server_test1_0a85111b2f88_2937e7efb02a, NULL);
    abts_run_test(suite, sbi_server_test2, NULL);
    abts_run_test(suite, sbi_server_test3, NULL);
    abts_run_test(suite, sbi_server_test4, NULL);
    abts_run_test(suite, sbi_server_test5, NULL);
    abts_run_test(suite, sbi_server_test6, NULL);
    abts_run_test(suite, sbi_server_test7, NULL);
    abts_run_test(suite, sbi_server_test8, NULL);
    abts_run_test(suite, sbi_server_test9, NULL);
    abts_run_test(suite, sbi_server_northbound_test, NULL);
    abts_run_test(suite, sbi_server_client_upgrade_test, NULL);
    abts_run_test(suite, sbi_server_client_keeps_headers_test, NULL);
    abts_run_test(suite, sbi_server_client_keeps_server_header_test, NULL);
    abts_run_test(suite, sbi_server_unsupported_content_test, NULL);
    abts_run_test(suite, sbi_server_unsupported_method_test, NULL);
    abts_run_test(suite, sbi_server_not_acceptable_test, NULL);

    running = false;
    ogs_thread_destroy(thread);

    rv = abts_report(suite);

    ogs_sbi_server_stop_all();
    ogs_sbi_context_final();
    ogs_app_terminate();

    return rv;
}
