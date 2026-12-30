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

/* The SMF with the MB-SMF of the same process, tested by its SBI messages: the requests come in as from the HTTP server,
 * the requests of the SMF are kept instead of sent, and the test answers them. */

#ifndef SMF_MBS_HARNESS_H
#define SMF_MBS_HARNESS_H

#include <unistd.h>
#include <arpa/inet.h>

#include "context.h"
#include "sbi-path.h"
#include "smf-sm.h"
#include "metrics.h"
#include "pfcp-path.h"

static int checks = 0, failures = 0;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

/* --- Requests of the SMF --- */

typedef struct sent_request_s {
    char method[8];
    char *uri;
    char *body;
    size_t length;          /* of the body */
    ogs_sbi_client_cb_f cb;
    void *data;
    bool answered;
    char peer_info[64];
} sent_request_t;

static sent_request_t sent[256];
static int num_of_sent = 0;

bool ogs_sbi_client_send_request(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb,
        ogs_sbi_request_t *request, void *data)
{
    sent_request_t *s = NULL;

    ogs_assert(num_of_sent < (int)OGS_ARRAY_SIZE(sent));
    s = &sent[num_of_sent++];
    memset(s, 0, sizeof(*s));
    ogs_cpystrn(s->method, request->h.method, sizeof(s->method));
    ogs_cpystrn(s->peer_info, ogs_sbi_header_get(request->http.headers, OGS_SBI_CUSTOM_NF_PEER_INFO), sizeof(s->peer_info));
    if (!request->h.uri)        /* as the client does */
        request->h.uri = ogs_sbi_client_uri(client, &request->h);
    s->uri = ogs_strdup(request->h.uri);
    /* the query parameters, in the URI as the client puts them */
    if (ogs_hash_count(request->http.params)) {
        ogs_hash_index_t *hi = NULL;

        for (hi = ogs_hash_first(request->http.params); hi; hi = ogs_hash_next(hi))
            s->uri = ogs_mstrcatf(s->uri, "%c%s=%s", strchr(s->uri, '?') ? '&' : '?',
                    (char *)ogs_hash_this_key(hi), (char *)ogs_hash_this_val(hi));
    }
    s->length = request->http.content ? request->http.content_length : 0;
    s->body = ogs_calloc(1, s->length + 1);
    ogs_assert(s->body);
    memcpy(s->body, request->http.content, s->length);
    s->cb = client_cb;
    s->data = data;
    return true;
}

static inline void forget_sent(void)
{
    int i;

    for (i = 0; i < num_of_sent; i++) {
        ogs_free(sent[i].uri);
        ogs_free(sent[i].body);
    }
    num_of_sent = 0;
}

/* The first request not answered whose method is \p method and whose URI has \p part */
static inline sent_request_t *find_sent(const char *method, const char *part)
{
    int i;

    for (i = 0; i < num_of_sent; i++)
        if (!sent[i].answered && strcmp(sent[i].method, method) == 0 && strstr(sent[i].uri, part))
            return &sent[i];
    return NULL;
}

/* The JSON of the request, the first part of a multipart one */
static inline cJSON *sent_json(const sent_request_t *s)
{
    const char *json = s ? strpbrk(s->body, "[{") : NULL;

    return json ? cJSON_ParseWithOpts(json, NULL, 0) : NULL;
}

static inline ogs_pkbuf_t *new_pkbuf(const void *data, size_t length)
{
    ogs_pkbuf_t *pkbuf = ogs_pkbuf_alloc(NULL, length);

    ogs_assert(pkbuf);
    ogs_pkbuf_put_data(pkbuf, data, length);
    return pkbuf;
}

/* The NGAP part of a multipart request, which is its last one; NULL without it */
static inline ogs_pkbuf_t *sent_n2(const sent_request_t *s)
{
    static const char type[] = OGS_SBI_CONTENT_NGAP_TYPE "\r\n\r\n", boundary[] = "\r\n--";
    size_t start = 0, end = 0;

    if (!s || s->length < sizeof(type))
        return NULL;
    while (start + sizeof(type) < s->length && memcmp(s->body + start, type, sizeof(type) - 1))
        start++;
    start += sizeof(type) - 1;
    for (end = s->length - sizeof(boundary); end > start && memcmp(s->body + end, boundary, sizeof(boundary) - 1);)
        end--;
    if (end <= start)
        return NULL;
    return new_pkbuf(s->body + start, end - start);
}

static ogs_fsm_t smf_test_sm;

#define TEST_BOUNDARY "=-test"
#define TEST_MULTIPART OGS_SBI_CONTENT_MULTIPART_TYPE "; boundary=\"" TEST_BOUNDARY "\""

/* \p json and the NGAP part \p n2, which is freed, whose content ID is "ngap-sm" */
static inline char *multipart(const char *json, ogs_pkbuf_t *n2, size_t *length)
{
    char *content = ogs_msprintf("--" TEST_BOUNDARY "\r\nContent-Type: application/json\r\n\r\n%s\r\n--" TEST_BOUNDARY
            "\r\nContent-Id: " OGS_SBI_CONTENT_NGAP_SM_ID "\r\nContent-Type: " OGS_SBI_CONTENT_NGAP_TYPE "\r\n\r\n", json);
    static const char last[] = "\r\n--" TEST_BOUNDARY "--\r\n";

    *length = strlen(content);
    content = ogs_realloc(content, *length + n2->len + sizeof(last));
    ogs_assert(content);
    memcpy(content + *length, n2->data, n2->len);
    *length += n2->len;
    memcpy(content + *length, last, sizeof(last));
    *length += sizeof(last) - 1;
    ogs_pkbuf_free(n2);
    return content;
}

static inline void handle_events(void)
{
    smf_event_t *e = NULL;

    while (ogs_queue_trypop(ogs_app()->queue, (void **)&e) == OGS_OK) {
        smf_state_operational(&smf_test_sm, e);
        ogs_event_free(e);
    }
}

/* Nobody answers the request: the time that the SMF waits is over */
static inline void time_out_sent(sent_request_t *s)
{
    smf_event_t e;

    s->answered = true;
    memset(&e, 0, sizeof(e));
    e.h.id = OGS_EVENT_SBI_TIMER;
    e.h.timer_id = OGS_TIMER_SBI_CLIENT_WAIT;
    e.h.sbi.data = s->data;
    smf_state_operational(&smf_test_sm, &e);
}

/* The answer to a request, as the client hands it to the SMF. \p location, \p body and \p n2, which is freed, may be NULL. */
static inline void answer_sent_n2(sent_request_t *s, int status, const char *location, const char *body, ogs_pkbuf_t *n2)
{
    ogs_sbi_response_t *response = NULL;
    char *query = NULL;

    ogs_assert(s);
    s->answered = true;
    response = ogs_sbi_response_new();
    ogs_assert(response);
    response->status = status;
    response->h.method = ogs_strdup(s->method);
    response->h.uri = ogs_strdup(s->uri);
    query = strchr(response->h.uri, '?');
    if (query)
        *query = '\0';
    if (location)
        ogs_sbi_header_set(response->http.headers, "Location", location);
    if (n2) {
        ogs_sbi_header_set(response->http.headers, "Content-Type", TEST_MULTIPART);
        response->http.content = multipart(body, n2, &response->http.content_length);
    } else if (body) {
        ogs_sbi_header_set(response->http.headers, "Content-Type",
                status >= 300 ? OGS_SBI_CONTENT_PROBLEM_TYPE : OGS_SBI_CONTENT_JSON_TYPE);
        response->http.content = ogs_strdup(body);
        response->http.content_length = strlen(body);
    }
    ogs_assert(s->cb(OGS_OK, response, s->data) == OGS_OK);
    handle_events();
}

static inline void answer_sent(sent_request_t *s, int status, const char *location, const char *body)
{
    answer_sent_n2(s, status, location, body, NULL);
}

/* --- Requests to the SMF --- */

typedef struct test_stream_s {
    ogs_sbi_stream_common_t common;
} test_stream_t;

#define MAX_TEST_STREAM 64
static test_stream_t streams[MAX_TEST_STREAM];
static ogs_sbi_server_t test_server;
static ogs_sbi_server_actions_t test_server_actions;

static struct {
    int count;              /* the answers of the SMF to its requests, the last one below */
    ogs_pool_id_t stream_id;
    int status;
    char *location;
    char *body;
    char target_nf_id[64];  /* 3gpp-Sbi-Target-Nf-Id, "" without it */
    ogs_pkbuf_t *n1, *n2;
} answer;

static inline void take_header(char *to, size_t size, ogs_sbi_response_t *response, const char *name)
{
    const char *value = ogs_sbi_header_find(response->http.headers, name);

    ogs_cpystrn(to, value ? value : "", size);
}

static inline bool test_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    ogs_sbi_message_t message;
    char *location = NULL;

    if (answer.location)
        ogs_free(answer.location);
    if (answer.body)
        ogs_free(answer.body);
    if (answer.n1)
        ogs_pkbuf_free(answer.n1);
    if (answer.n2)
        ogs_pkbuf_free(answer.n2);
    answer.location = answer.body = NULL;
    answer.n1 = answer.n2 = NULL;

    answer.count++;
    answer.status = response->status;
    answer.stream_id = ((test_stream_t *)stream)->common.id;
    ((test_stream_t *)stream)->common.id = OGS_INVALID_POOL_ID;
    location = ogs_sbi_header_get(response->http.headers, "Location");
    if (!location)
        location = ogs_sbi_header_get(response->http.headers, "location");
    if (location)
        answer.location = ogs_strdup(location);
    take_header(answer.target_nf_id, sizeof(answer.target_nf_id), response, OGS_SBI_CUSTOM_TARGET_NF_ID);
    if (response->http.content)
        answer.body = ogs_memdup(response->http.content, response->http.content_length + 1);

    response->h.uri = ogs_strdup("/nsmf-pdusession/v1/sm-contexts/1/modify");
    if (ogs_sbi_parse_response(&message, response) == OGS_OK) {
        ogs_pkbuf_t *part = ogs_sbi_find_part_by_content_id(&message, (char *)OGS_SBI_CONTENT_5GNAS_SM_ID);

        if (part)
            answer.n1 = ogs_pkbuf_copy(part);
        part = ogs_sbi_find_part_by_content_id(&message, (char *)OGS_SBI_CONTENT_NGAP_SM_ID);
        if (part)
            answer.n2 = ogs_pkbuf_copy(part);
        ogs_sbi_message_free(&message);
    }
    ogs_sbi_response_free(response);
    return true;
}

/* The transaction is not cancelled with the stream */
static inline void test_xact_attach(ogs_sbi_stream_t *stream, ogs_sbi_xact_t *xact)
{
}

void *ogs_sbi_stream_find_by_id(ogs_pool_id_t id)
{
    int i;

    for (i = 0; i < MAX_TEST_STREAM; i++)
        if (id != OGS_INVALID_POOL_ID && streams[i].common.id == id)
            return &streams[i];
    return NULL;
}

static inline ogs_pool_id_t new_stream(void)
{
    static ogs_pool_id_t next_id = 0;
    test_stream_t *stream = &streams[next_id % MAX_TEST_STREAM];

    memset(stream, 0, sizeof(*stream));
    stream->common.id = ++next_id;
    stream->common.server = &test_server;
    return stream->common.id;
}

/* A request to the SMF; returns the status of its answer, 0 when it is not answered yet */
static inline int receive_content(
        const char *method, const char *uri, const char *body, size_t length, const char *content_type)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    int count = answer.count;
    smf_event_t e;

    ogs_assert(request);
    request->h.method = ogs_strdup(method);
    request->h.uri = ogs_strdup(uri);
    /* the query parameter, as the server hands it: decoded */
    if (strchr(request->h.uri, '?')) {
        char *name = strchr(request->h.uri, '?'), *value = strchr(name, '=');

        ogs_assert(value);
        *name++ = *value++ = '\0';
        ogs_sbi_header_set(request->http.params, name, value);
    }
    if (body) {
        request->http.content = ogs_memdup(body, length + 1);
        request->http.content_length = length;
        ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE,
                content_type ? content_type : OGS_SBI_CONTENT_JSON_TYPE);
    }
    memset(&e, 0, sizeof(e));
    e.h.id = OGS_EVENT_SBI_SERVER;
    e.h.sbi.request = request;
    e.h.sbi.data = OGS_UINT_TO_POINTER(new_stream());
    smf_state_operational(&smf_test_sm, &e);
    ogs_sbi_request_free(request);
    return answer.count == count ? 0 : answer.status;
}

static inline int receive_request(const char *method, const char *uri, const char *body, const char *content_type)
{
    return receive_content(method, uri, body, body ? strlen(body) : 0, content_type);
}

/* With the NGAP part \p n2, which is freed */
static inline int receive_request_n2(const char *method, const char *uri, const char *json, ogs_pkbuf_t *n2)
{
    size_t length = 0;
    char *content = multipart(json, n2, &length);
    int status = receive_content(method, uri, content, length, TEST_MULTIPART);

    ogs_free(content);
    return status;
}

static inline cJSON *answer_json(void)
{
    return answer.body ? cJSON_Parse(answer.body) : NULL;
}

/* "a.b.0.c" of the JSON document */
static inline cJSON *jpath(cJSON *json, const char *path)
{
    char *copy = ogs_strdup(path), *save = NULL, *name = NULL;

    for (name = ogs_strtok_r(copy, ".", &save); name && json; name = ogs_strtok_r(NULL, ".", &save))
        json = cJSON_IsArray(json) ? cJSON_GetArrayItem(json, atoi(name)) :
            cJSON_GetObjectItemCaseSensitive(json, name);
    ogs_free(copy);
    return json;
}

static inline bool jstr_is(cJSON *json, const char *path, const char *value)
{
    cJSON *item = jpath(json, path);

    return cJSON_IsString(item) && strcmp(item->valuestring, value) == 0;
}

static inline bool jnum_is(cJSON *json, const char *path, int value)
{
    cJSON *item = jpath(json, path);

    return cJSON_IsNumber(item) && item->valueint == value;
}

/* --- Setup --- */

/* --- The MB-UPF --- */

typedef struct pfcp_request_s {
    ogs_pfcp_message_t *message;
    ogs_pkbuf_t *pkbuf;
    ogs_pfcp_node_t *node;
    bool answered;
} pfcp_request_t;

static pfcp_request_t pfcp_sent[128];
static int num_of_pfcp_sent = 0;
static ogs_pfcp_node_t *association_asked_to = NULL;    /* by the last PFCP Association Setup Request */
/* The first CP PFCP Entity IP Address of the PFCP Session Retention Information of that one, 0 without the IE */
static uint32_t retention_asked_for = 0;
static uint16_t mb_upf_offending_ie = 0;    /* of its answers to a PFCP Session Modification Request, 0 without the IE */
static uint8_t mb_upf_report_cause = 0;     /* of the answer to its last PFCP Session Report Request */
#define MB_UPF_INGRESS_PORT 5000             /* of the ingress tunnel address of its sessions, if they are asked for one */
static uint32_t mb_upf_c_teid = 0x100;      /* the Common TEID of the last session the MB-UPF took in */

int ogs_pfcp_sendto(ogs_pfcp_node_t *node, ogs_pkbuf_t *pkbuf)
{
    pfcp_request_t *r = NULL;
    ogs_pkbuf_t *copy = ogs_pkbuf_copy(pkbuf);
    ogs_pfcp_message_t *message = NULL;

    ogs_assert(copy);
    message = ogs_pfcp_parse_msg(copy);
    ogs_assert(message);
    if (message->h.type == OGS_PFCP_ASSOCIATION_SETUP_REQUEST_TYPE) {
        ogs_pfcp_association_setup_request_t *req = &message->pfcp_association_setup_request;
        ogs_pfcp_tlv_cp_pfcp_entity_ip_address_t *address = req->pfcp_session_retention_information.cp_pfcp_entity_ip_address;

        association_asked_to = node;
        retention_asked_for = 0;
        if (req->pfcp_session_retention_information.presence && address->len == 5 && ((uint8_t *)address->data)[0] == 0x02)
            memcpy(&retention_asked_for, (uint8_t *)address->data + 1, 4);
    }
    if (message->h.type == OGS_PFCP_HEARTBEAT_REQUEST_TYPE || message->h.type == OGS_PFCP_HEARTBEAT_RESPONSE_TYPE ||
            message->h.type == OGS_PFCP_ASSOCIATION_SETUP_REQUEST_TYPE) {
        ogs_pfcp_message_free(message);
        ogs_pkbuf_free(copy);
        return OGS_OK;
    }
    if (message->h.type == OGS_PFCP_SESSION_REPORT_RESPONSE_TYPE) {
        mb_upf_report_cause = message->pfcp_session_report_response.cause.u8;
        ogs_pfcp_message_free(message);
        ogs_pkbuf_free(copy);
        return OGS_OK;
    }
    ogs_assert(num_of_pfcp_sent < (int)OGS_ARRAY_SIZE(pfcp_sent));
    r = &pfcp_sent[num_of_pfcp_sent++];
    r->message = message;
    r->pkbuf = copy;
    r->node = node;
    r->answered = false;
    return OGS_OK;
}

static inline void forget_pfcp_sent(void)
{
    int i;

    for (i = 0; i < num_of_pfcp_sent; i++) {
        ogs_pfcp_message_free(pfcp_sent[i].message);
        ogs_pkbuf_free(pfcp_sent[i].pkbuf);
    }
    num_of_pfcp_sent = 0;
}

/* The answer of the UP function to a request, with the MBS transport of an MB-UPF at the establishment */
static inline void mb_upf_answer(pfcp_request_t *r, uint8_t cause)
{
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));
    ogs_pfcp_f_seid_t f_seid;
    ogs_pfcp_multicast_transport_information_t mti;
    ogs_pfcp_local_ingress_tunnel_t ingress;
    uint32_t address = r->node->config_addr->sin.sin_addr.s_addr;
    char mti_buf[64];
    smf_event_t e;

    ogs_assert(message);
    r->answered = true;
    message->h.type = r->message->h.type + 1;
    message->h.sqn = r->message->h.sqn;
    message->h.seid_presence = 1;

    switch (r->message->h.type) {
    case OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE: {
        ogs_pfcp_session_establishment_response_t *rsp = &message->pfcp_session_establishment_response;

        memcpy(&f_seid, r->message->pfcp_session_establishment_request.cp_f_seid.data, 9);
        message->h.seid = be64toh(f_seid.seid);
        rsp->cause.presence = 1;
        rsp->cause.u8 = cause;
        f_seid.seid = htobe64(0x1000 + message->h.seid);
        rsp->up_f_seid.presence = 1;
        rsp->up_f_seid.data = &f_seid;
        rsp->up_f_seid.len = 13;
        memset(&mti, 0, sizeof(mti));
        mti.c_teid = htobe32(++mb_upf_c_teid);
        mti.ip_multicast_distribution_address.address_length = OGS_IPV4_LEN;
        mti.ip_multicast_distribution_address.ipv4_addr = htobe32(0xe8000000 + mb_upf_c_teid);
        mti.ip_source_address.address_length = OGS_IPV4_LEN;
        mti.ip_source_address.ipv4_addr = address;
        rsp->mbs_session_n4mb_information.presence = 1;
        rsp->mbs_session_n4mb_information.multicast_transport_information.presence = 1;
        ogs_pfcp_build_multicast_transport_information(
                &rsp->mbs_session_n4mb_information.multicast_transport_information, &mti, mti_buf, 15);
        if (r->message->pfcp_session_establishment_request.create_traffic_endpoint.local_ingress_tunnel.presence) {
            memset(&ingress, 0, sizeof(ingress));
            ingress.ipv4 = 1;
            ingress.port = htobe16(MB_UPF_INGRESS_PORT);
            ingress.addr = address;
            rsp->created_traffic_endpoint.presence = 1;
            rsp->created_traffic_endpoint.local_ingress_tunnel.presence = 1;
            rsp->created_traffic_endpoint.local_ingress_tunnel.data = &ingress;
            rsp->created_traffic_endpoint.local_ingress_tunnel.len = 7;
        }
        break;
    }
    case OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE:
        message->h.seid = r->message->h.seid - 0x1000;
        message->pfcp_session_modification_response.cause.presence = 1;
        message->pfcp_session_modification_response.cause.u8 = cause;
        message->pfcp_session_modification_response.offending_ie.presence = mb_upf_offending_ie != 0;
        message->pfcp_session_modification_response.offending_ie.u16 = mb_upf_offending_ie;
        break;
    case OGS_PFCP_SESSION_DELETION_REQUEST_TYPE:
        message->h.seid = r->message->h.seid - 0x1000;
        message->pfcp_session_deletion_response.cause.presence = 1;
        message->pfcp_session_deletion_response.cause.u8 = cause;
        break;
    default:
        ogs_assert_if_reached();
    }

    memset(&e, 0, sizeof(e));
    e.h.id = SMF_EVT_N4_MESSAGE;
    e.pfcp_node = r->node;
    e.pfcp_message = message;
    e.pkbuf = ogs_pkbuf_alloc(NULL, 8);
    smf_state_operational(&smf_test_sm, &e);
}

/* A PFCP Session Report Request of the MB-UPF \p node, whose SEID is the one that the MB-SMF gave; \p message is freed */
static inline void mb_upf_report(ogs_pfcp_node_t *node, uint64_t seid, ogs_pfcp_message_t *message)
{
    static uint32_t sqn = 0x100000;
    smf_event_t e;

    message->h.type = OGS_PFCP_SESSION_REPORT_REQUEST_TYPE;
    message->h.sqn = OGS_PFCP_XID_TO_SQN(++sqn);
    message->h.seid_presence = 1;
    message->h.seid = seid;
    memset(&e, 0, sizeof(e));
    e.h.id = SMF_EVT_N4_MESSAGE;
    e.pfcp_node = node;
    e.pfcp_message = message;
    e.pkbuf = ogs_pkbuf_alloc(NULL, 8);
    mb_upf_report_cause = 0;
    smf_state_operational(&smf_test_sm, &e);
}

/* The MB-UPF accepts everything it has been asked */
static inline void mb_upf_accept_all(void)
{
    int i;

    for (i = 0; i < num_of_pfcp_sent; i++)
        if (!pfcp_sent[i].answered)
            mb_upf_answer(&pfcp_sent[i], OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    forget_pfcp_sent();
}

static inline int smf_test_setup(const char *config)
{
    char path[] = "/tmp/smf-mbs-harness-XXXXXX";
    const char *argv[] = { "smf-mbs-harness", "-c", path, NULL };
    int fd = mkstemp(path), rv;
    ogs_socknode_t *node = NULL;
    ogs_pfcp_node_t *upf = NULL;

    if (fd < 0 || write(fd, config, strlen(config)) != (ssize_t)strlen(config))
        return OGS_ERROR;
    close(fd);
    rv = ogs_app_initialize(NULL, path, argv);
    unlink(path);
    if (rv != OGS_OK || ogs_app_parse_local_conf("smf") != OGS_OK)
        return OGS_ERROR;

    ogs_gtp_context_init(ogs_app()->pool.nf * OGS_MAX_NUM_OF_GTPU_RESOURCE);
    ogs_pfcp_context_init();
    ogs_sbi_context_init(OpenAPI_nf_type_SMF);
    smf_context_init();
    if (ogs_gtp_context_parse_config("smf", "upf") != OGS_OK ||
            ogs_pfcp_context_parse_config("smf", "upf") != OGS_OK ||
            ogs_sbi_context_parse_config("smf", "nrf", "scp") != OGS_OK ||
            smf_context_parse_config() != OGS_OK)
        return OGS_ERROR;
    ogs_pfcp_xact_init();
    smf_metrics_init();

    /* the local PFCP address is learned when the socket is opened; here it is taken from the configuration */
    node = ogs_list_first(&ogs_pfcp_self()->pfcp_list);
    if (!node)
        return OGS_ERROR;
    ogs_pfcp_self()->pfcp_addr = node->addr;

    /* the UPF of the configuration, associated */
    ogs_list_for_each(&ogs_pfcp_self()->pfcp_peer_list, upf) {
        smf_event_t e;

        memset(&e, 0, sizeof(e));
        e.pfcp_node = upf;
        ogs_fsm_init(&upf->sm, smf_pfcp_state_initial, smf_pfcp_state_final, &e);
        upf->sm.state = (ogs_fsm_handler_t)smf_pfcp_state_associated;
    }

    ogs_assert(ogs_sbi_server_first());
    test_server = *ogs_sbi_server_first();
    test_server_actions.send_response = test_send_response;
    test_server_actions.xact_attach = test_xact_attach;
    test_server.actions = &test_server_actions;
    return OGS_OK;
}

/* What a function makes of the YAML of its key */
static inline bool parses(bool (*parse)(ogs_yaml_iter_t *iter), const char *yaml)
{
    yaml_parser_t parser;
    yaml_document_t document;
    ogs_yaml_iter_t iter;
    bool parsed;

    ogs_assert(yaml_parser_initialize(&parser));
    yaml_parser_set_input_string(&parser, (const unsigned char *)yaml, strlen(yaml));
    ogs_assert(yaml_parser_load(&parser, &document));
    ogs_yaml_iter_init(&iter, &document);
    parsed = parse(&iter);
    yaml_document_delete(&document);
    yaml_parser_delete(&parser);
    return parsed;
}

#endif /* SMF_MBS_HARNESS_H */
