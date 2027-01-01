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

/* What the HTTP/2 and HTTP/1.1 servers answer to a content that the NF does not take, asked by a client that sends what it is told to */

#include <fcntl.h>
#include <unistd.h>
#include <nghttp2/nghttp2.h>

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

#define H2 18111
#define H1 18112
#define JSON "application/json"
#define MAX_JSON 16000000

/* The answer to the last request */
static struct {
    int num;
    int status;
    uint32_t reset;         /* The code of the RST_STREAM of the server */
    bool ended;
    char body[1024];
    size_t len;
} answer;

static bool has_cause(const char *cause)
{
    cJSON *json = cJSON_Parse(answer.body);
    const char *found = ogs_sbi_json_get_string(json, "cause");
    bool result = cause ? found && !strcmp(found, cause) : json && !found;

    cJSON_Delete(json);
    return result;
}

/* === The NF === */

static int num_of_handled;

static void run_nf(void)
{
    ogs_event_t *e = NULL;

    ogs_pollset_poll(ogs_app()->pollset, ogs_time_from_msec(1));
    ogs_timer_mgr_expire(ogs_app()->timer_mgr);
    while (ogs_queue_trypop(ogs_app()->queue, (void **)&e) == OGS_OK) {
        ogs_sbi_message_t message;
        ogs_sbi_response_t *response = ogs_sbi_response_new();

        num_of_handled++;
        response->status = ogs_sbi_parse_request(&message, e->sbi.request) == OGS_OK ? 204 : 400;
        ogs_sbi_message_free(&message);
        ogs_assert(ogs_sbi_server_send_response(ogs_sbi_stream_find_by_id(OGS_POINTER_TO_UINT(e->sbi.data)), response));
        ogs_event_free(e);
    }
}

static int connect_to(int port)
{
    struct sockaddr_in addr;
    int fd = socket(AF_INET, SOCK_STREAM, 0);

    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htobe16(port);
    addr.sin_addr.s_addr = htobe32(INADDR_LOOPBACK);
    ogs_assert(connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
    ogs_assert(fcntl(fd, F_SETFL, O_NONBLOCK) == 0);
    memset(&answer, 0, sizeof(answer));
    num_of_handled = 0;
    return fd;
}

/* === HTTP/2 === */

static struct {
    const char *text;
    size_t len, sent;
} content;
static size_t padding;

static ssize_t read_content(nghttp2_session *session, int32_t stream_id, uint8_t *buf, size_t length, uint32_t *flags,
        nghttp2_data_source *source, void *data)
{
    size_t len = ogs_min(length, content.len - content.sent);

    memcpy(buf, content.text + content.sent, len);
    content.sent += len;
    if (content.sent == content.len)
        *flags |= NGHTTP2_DATA_FLAG_EOF;
    return len;
}

static ssize_t select_padding(nghttp2_session *session, const nghttp2_frame *frame, size_t max, void *data)
{
    return ogs_min(max, frame->hd.length + (frame->hd.type == NGHTTP2_DATA ? padding : 0));
}

static int on_header(nghttp2_session *session, const nghttp2_frame *frame, const uint8_t *name, size_t namelen, const uint8_t *value,
        size_t valuelen, uint8_t flags, void *data)
{
    if (!strcmp((const char *)name, ":status")) {
        answer.num++;
        answer.status = atoi((const char *)value);
    }
    return 0;
}

static int on_data(nghttp2_session *session, uint8_t flags, int32_t stream_id, const uint8_t *text, size_t len, void *data)
{
    len = ogs_min(len, sizeof(answer.body) - 1 - answer.len);
    memcpy(answer.body + answer.len, text, len);
    answer.len += len;
    return 0;
}

static int on_close(nghttp2_session *session, int32_t stream_id, uint32_t error_code, void *data)
{
    answer.ended = true;
    answer.reset = error_code;
    return 0;
}

#define HEADER(n, v) { (uint8_t *)n, (uint8_t *)v, strlen(n), strlen(v), NGHTTP2_NV_FLAG_NONE }

/* The status of the answer to a POST with this Content-Length, NULL for none */
static int post(const char *type, const char *length, const char *text, size_t len)
{
    nghttp2_session_callbacks *callbacks = NULL;
    nghttp2_session *session = NULL;
    nghttp2_data_provider provider = { .read_callback = read_content };
    nghttp2_nv headers[] = {
        HEADER(":method", "POST"), HEADER(":scheme", "http"), HEADER(":authority", "127.0.0.1"),
        HEADER(":path", "/nmbsmf-tmgi/v1/tmgi"), HEADER("content-type", type), HEADER("content-length", length ? length : ""),
    };
    ogs_time_t end = ogs_get_monotonic_time() + ogs_time_from_sec(20);
    const uint8_t *out = NULL;
    ssize_t out_len = 0;
    int fd = connect_to(H2);

    content.text = text;
    content.len = len;
    content.sent = 0;
    nghttp2_session_callbacks_new(&callbacks);
    nghttp2_session_callbacks_set_on_header_callback(callbacks, on_header);
    nghttp2_session_callbacks_set_on_data_chunk_recv_callback(callbacks, on_data);
    nghttp2_session_callbacks_set_on_stream_close_callback(callbacks, on_close);
    nghttp2_session_callbacks_set_select_padding_callback(callbacks, select_padding);
    nghttp2_session_client_new(&session, callbacks, NULL);
    nghttp2_session_callbacks_del(callbacks);
    nghttp2_submit_settings(session, NGHTTP2_FLAG_NONE, NULL, 0);
    nghttp2_submit_request(session, NULL, headers, OGS_ARRAY_SIZE(headers) - (length ? 0 : 1), len ? &provider : NULL, NULL);

    while (!answer.ended && ogs_get_monotonic_time() < end) {
        uint8_t in[4096];
        ssize_t n;

        for (;;) {
            if (!out_len)
                out_len = nghttp2_session_mem_send(session, &out);
            if (out_len <= 0 || (n = send(fd, out, out_len, MSG_NOSIGNAL)) <= 0)
                break;
            out += n;
            out_len -= n;
        }
        run_nf();
        while ((n = recv(fd, in, sizeof(in), 0)) > 0)
            ogs_assert(nghttp2_session_mem_recv(session, in, n) == n);
        if (n == 0)
            break;
    }
    CHECK(answer.ended && answer.num == 1);
    nghttp2_session_del(session);
    close(fd);
    run_nf();
    return answer.status;
}

/* === HTTP/1.1 === */

/* The status of the answer to a POST with these headers */
static int post_h1(const char *headers, const char *text, size_t len)
{
    ogs_time_t end = ogs_get_monotonic_time() + ogs_time_from_sec(20);
    char *head = ogs_msprintf("POST /nmbsmf-tmgi/v1/tmgi HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n%s\r\n", headers);
    size_t head_len = strlen(head), sent = 0;
    char in[2048];
    size_t in_len = 0;
    int fd = connect_to(H1);

    memset(in, 0, sizeof(in));
    while (ogs_get_monotonic_time() < end) {
        ssize_t n;

        for (;;) {
            if (sent < head_len)
                n = send(fd, head + sent, head_len - sent, MSG_NOSIGNAL);
            else if (sent < head_len + len)
                n = send(fd, text + sent - head_len, len - (sent - head_len), MSG_NOSIGNAL);
            else
                break;
            if (n <= 0)
                break;
            sent += n;
        }
        run_nf();
        while ((n = recv(fd, in + in_len, sizeof(in) - 1 - in_len, 0)) > 0)
            in_len += n;
        if (n == 0 || errno == ECONNRESET)
            break;
    }
    if (!strncmp(in, "HTTP/1.1 ", 9))
        answer.status = atoi(in + 9);
    if (strstr(in, "\r\n\r\n"))
        snprintf(answer.body, sizeof(answer.body), "%s", strstr(in, "\r\n\r\n") + 4);
    ogs_free(head);
    close(fd);
    run_nf();
    return answer.status;
}

/* === Tests === */

static char *large_json(size_t len)
{
    char *text = ogs_malloc(len + 1);

    memset(text, 'a', len);
    text[0] = text[len - 1] = '"';
    text[len] = 0;
    return text;
}

/* TS 29.500 V19.7.1 clause 5.2.7.2: “The request is rejected due to incorrect value of a Content-length header field.” */

static void test_incorrect_length(void)
{
    static const struct { const char *length, *text; int status; } cases[] = {
        { NULL, "{}", 204 }, { "2", "{}", 204 }, { "0", "", 204 }, { "5", "{}", 411 }, { "1", "{}", 411 }, { "3", "", 411 },
    };
    int i;

    for (padding = 0; padding < 32; padding += 16)
        for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
            /* With the padding only nghttp2, which resets the stream, knows the length */
            if (padding && cases[i].status == 411 && cases[i].text[0])
                continue;
            CHECK(post(JSON, cases[i].length, cases[i].text, strlen(cases[i].text)) == cases[i].status);
            CHECK(num_of_handled == (cases[i].status == 204));
            if (cases[i].status == 411)
                CHECK(has_cause("INCORRECT_LENGTH"));
        }
    padding = 0;
}

/* TS 29.501 V19.5.0 clause 6.2: “The maximum size of the JSON body of any HTTP request/response shall not exceed 16 million octets” */
static void test_too_large(void)
{
    char *text = large_json(MAX_JSON + 1), *chunked = NULL;

    CHECK(post(JSON, NULL, text, MAX_JSON + 1) == 413 && has_cause("MAX_JSON_SIZE_EXCEEDED") && !num_of_handled);
    CHECK(answer.reset == NGHTTP2_NO_ERROR);
    CHECK(post("application/problem+json; charset=utf-8", "16000001", text, MAX_JSON + 1) == 413 && has_cause("MAX_JSON_SIZE_EXCEEDED"));
    CHECK(content.sent < MAX_JSON);     /* It is known from the length */
    CHECK(post("multipart/related; boundary=a", "268435457", text, MAX_JSON) == 413 && has_cause(NULL));

    CHECK(post_h1("Content-Type: application/json\r\nContent-Length: 16000001\r\n", "", 0) == 413 && has_cause("MAX_JSON_SIZE_EXCEEDED"));
    chunked = ogs_msprintf("F42401\r\n%s\r\n0\r\n\r\n", text);
    CHECK(post_h1("Content-Type: application/json\r\nTransfer-Encoding: chunked\r\n", chunked, strlen(chunked)) == 413 &&
            has_cause("MAX_JSON_SIZE_EXCEEDED") && !num_of_handled);
    ogs_free(chunked);
    CHECK(post_h1("Content-Type: application/json\r\nContent-Length: 2\r\n", "{}", 2) == 204 && num_of_handled == 1);

    text[MAX_JSON - 1] = '"';
    CHECK(post(JSON, "16000000", text, MAX_JSON) == 204);
    ogs_free(text);
}

/* TS 29.501 V19.5.0 clause 6.2: “The occurrence of the same name (or key) twice within such a structure shall be an error and the message
 * shall be rejected.” */
static void test_repeated_name(void)
{
    static const struct { const char *text; int status; } cases[] = {
        { "{\"a\":1,\"b\":{\"a\":1},\"c\":[{\"a\":1},{\"a\":1}],\"A\":2}", 204 },
        { "{\"a\":1,\"b\":2,\"a\":1}", 400 }, { "{\"a\":{\"b\":{\"c\":1,\"c\":2}}}", 400 }, { "[{\"x\":1},{\"y\":1,\"y\":1}]", 400 },
        { "{\"a\":1,\"\\u0061\":2}", 400 },
    };
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
        char *text = NULL, *headers = NULL;

        CHECK(post(JSON, NULL, cases[i].text, strlen(cases[i].text)) == cases[i].status);
        CHECK(num_of_handled == (cases[i].status == 204));
        if (cases[i].status == 400)
            CHECK(has_cause("INVALID_MSG_FORMAT"));

        headers = ogs_msprintf("Content-Type: application/json\r\nContent-Length: %d\r\n", (int)strlen(cases[i].text));
        CHECK(post_h1(headers, cases[i].text, strlen(cases[i].text)) == cases[i].status);
        ogs_free(headers);

        text = ogs_msprintf("--a\r\nContent-Type: application/json\r\n\r\n%s\r\n--a--\r\n", cases[i].text);
        CHECK(post("multipart/related; boundary=a", NULL, text, strlen(text)) == cases[i].status);
        ogs_free(text);
    }
}

int main(void)
{
    static char file[] = "/tmp/open5gs-test-XXXXXX";
    const char *argv[] = { "sbi-server", "-c", file, NULL };
    FILE *fp = fdopen(mkstemp(file), "w");
    ogs_sockaddr_t *addr = NULL;

    ogs_assert(fp);
    fprintf(fp, "logger:\n  level: fatal\nnef:\n  sbi:\n    server:\n      - address: 127.0.0.1\n        port: %d\n"
            "    client:\n      nrf:\n        - uri: http://127.0.0.10:7777\n", H2);
    fclose(fp);
    ogs_assert(ogs_app_initialize(NULL, NULL, argv) == OGS_OK);
    unlink(file);
    ogs_assert(ogs_app_parse_local_conf("nef") == OGS_OK);
    ogs_sbi_context_init(OpenAPI_nf_type_NEF);
    ogs_assert(ogs_sbi_context_parse_config("nef", "nrf", "scp") == OGS_OK);
    ogs_assert(ogs_getaddrinfo(&addr, AF_INET, "127.0.0.1", H1, 0) == OGS_OK);
    ogs_assert(ogs_sbih1_server_add(NULL, OpenAPI_uri_scheme_http, addr, NULL));
    ogs_freeaddrinfo(addr);
    ogs_assert(ogs_sbi_server_start_all(ogs_sbi_server_handler) == OGS_OK);

    test_incorrect_length();
    test_too_large();
    test_repeated_name();

    ogs_sbi_server_stop_all();
    ogs_sbi_context_final();
    ogs_app_terminate();

    printf("%s: %d checks, %d failures\n", failures ? "FAILED" : "OK", checks, failures);
    return failures ? 1 : 0;
}
