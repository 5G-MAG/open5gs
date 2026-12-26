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

#include "mbs-sbi.h"
#include "nnrf-handler.h"

/* [Implementation-defined] Jaime (UPV): the redirections that one request follows, so that two servers that redirect to each
 * other end; TS 29.500 V19.6.0 clause 6.10.9.1 sets no limit */
#define MAX_REDIRECTIONS 3

typedef struct transaction_s {
    ogs_sbi_request_t *request;
    bool parse;
    smf_mbs_sbi_answer_f answered;
    uint32_t key;

    int num_of_redirections;
    char *location;                 /* the URI of the last 308 Permanent Redirect */

    ogs_sbi_response_t *response;   /* NULL: nobody answered */
} transaction_t;

static int transaction_cb(int status, ogs_sbi_response_t *response, void *data);

static transaction_t *transaction_new(ogs_sbi_request_t *request, bool parse, smf_mbs_sbi_answer_f answered, uint32_t key)
{
    transaction_t *t = ogs_calloc(1, sizeof(*t));

    ogs_assert(t);
    t->request = request;
    t->parse = parse;
    t->answered = answered;
    t->key = key;
    return t;
}

static void transaction_free(transaction_t *t)
{
    ogs_sbi_request_free(t->request);
    if (t->location)
        ogs_free(t->location);
    if (t->response)
        ogs_sbi_response_free(t->response);
    ogs_free(t);
}

bool smf_mbs_sbi_send(ogs_sbi_client_t *client, ogs_sbi_request_t *request, bool parse, smf_mbs_sbi_answer_f answered,
        uint32_t key)
{
    transaction_t *t = NULL;

    ogs_assert(request);

    t = transaction_new(request, parse, answered, key);
    if (!client || !ogs_sbi_send_request_to_client(client, transaction_cb, request, t)) {
        ogs_error("[%s] %s cannot be sent", request->h.method, request->h.uri ? request->h.uri : request->h.service.name);
        transaction_free(t);
        return false;
    }
    return true;
}

bool smf_mbs_sbi_discover(OpenAPI_nf_type_e nf_type, ogs_sbi_discovery_option_t *option, smf_mbs_sbi_answer_f answered,
        uint32_t key)
{
    ogs_sbi_request_t *request = NULL;
    transaction_t *t = NULL;
    bool sent = false;

    ogs_assert(option);

    if (NF_INSTANCE_CLIENT(ogs_sbi_self()->nrf_instance) || NF_INSTANCE_CLIENT(ogs_sbi_self()->scp_instance))
        request = ogs_nnrf_disc_build_discover(nf_type, OpenAPI_nf_type_SMF, option);
    else
        ogs_error("No NRF to discover the %s", OpenAPI_nf_type_ToString(nf_type));
    if (request) {
        t = transaction_new(request, true, answered, key);
        sent = ogs_sbi_send_request_to_nrf(OpenAPI_service_name_nnrf_disc, option, transaction_cb, request, t);
        if (!sent)
            transaction_free(t);
    }
    ogs_sbi_discovery_option_free(option);
    return sent;
}

/* The answer is handled as any other message, from the event queue */
static int transaction_cb(int status, ogs_sbi_response_t *response, void *data)
{
    transaction_t *t = data;
    smf_event_t *e = NULL;
    int rv;

    ogs_assert(t);

    if (status == OGS_DONE) {   /* the client ends with the SMF */
        transaction_free(t);
        return OGS_ERROR;
    }
    if (status != OGS_OK)
        ogs_warn("[%s] %s: no answer [%d]", t->request->h.method, t->request->h.uri, status);

    t->response = response;
    e = smf_event_new(SMF_EVT_MBS_SBI_ANSWER);
    ogs_assert(e);
    e->h.sbi.data = t;
    rv = ogs_queue_push(ogs_app()->queue, e);
    if (rv != OGS_OK) {
        ogs_error("ogs_queue_push() failed:%d", (int)rv);
        transaction_free(t);
        ogs_event_free(e);
        return OGS_ERROR;
    }
    return OGS_OK;
}

/* TS 29.500 V19.6.0 clause 6.10.9.1: “it shall use the apiRoot included in targetScp IE as the apiRoot of the request
 * URI to retransmit the HTTP request message via the alternative SCP”, whatever the Location says, with the cause
 * SCP_REDIRECTION. The apiRoot, to be freed; NULL for another cause. */
static char *redirecting_target_scp(const ogs_sbi_response_t *response)
{
    cJSON *json = response->http.content ? cJSON_Parse(response->http.content) : NULL;
    cJSON *cause = cJSON_GetObjectItemCaseSensitive(json, "cause");
    cJSON *scp = cJSON_GetObjectItemCaseSensitive(json, "targetScp");
    char *apiroot = NULL;

    if (cJSON_IsString(cause) && !strcmp(cause->valuestring, "SCP_REDIRECTION") && cJSON_IsString(scp))
        apiroot = ogs_strdup(scp->valuestring);
    cJSON_Delete(json);
    return apiroot;
}

/* The URI of the request at \p location. The Location may be the apiRoot only: TS 29.537 V19.4.0 clause 6.1.3.2.3.1:
 * “Contains the URI (i.e. "apiRoot") of the PCF currently handling the MBS Session and towards which the request is
 * redirected.” The path from the service on is then that of the request. */
static char *redirected_uri(const ogs_sbi_request_t *request, const char *location)
{
    char *service = NULL, *uri = NULL;
    const char *path = NULL;
    size_t len = strlen(location);

    if (!request->h.service.name || !request->h.uri)
        return ogs_strdup(location);
    service = ogs_msprintf("/%s/", request->h.service.name);
    ogs_assert(service);
    path = strstr(request->h.uri, service);
    if (!path || strstr(location, service))
        uri = ogs_strdup(location);
    else
        uri = ogs_msprintf("%.*s%s", (int)(len && location[len - 1] == '/' ? len - 1 : len), location, path);
    ogs_free(service);
    ogs_assert(uri);
    return uri;
}

/* TS 29.500 V19.6.0 clause 6.10.9.1: "the URI of the target NF service instance towards which the request is redirected shall
 * be given by the Location header field of the 307 Temporary Redirect or 308 Permanent Redirect response" and "The HTTP
 * client should then send the HTTP request towards the new target NF service instance using the same or a different SCP."
 * Returns whether the request was sent again. */
static bool follow_redirection(transaction_t *t, const ogs_sbi_response_t *response)
{
    ogs_sbi_client_t *client = NULL;
    char *location = NULL, *scp = NULL, *uri = NULL;

    if (t->num_of_redirections == MAX_REDIRECTIONS) {
        ogs_error("[%s] %s: redirected more than %d times", t->request->h.method, t->request->h.uri, MAX_REDIRECTIONS);
        return false;
    }
    t->num_of_redirections++;

    scp = redirecting_target_scp(response);
    if (scp) {
        client = smf_mbs_client_from_uri(scp);
        ogs_free(scp);
        return client && ogs_sbi_client_send_via_scp_or_sepp(client, transaction_cb, t->request, t);
    }

    location = ogs_sbi_header_get(response->http.headers, "Location");
    if (!location)
        location = ogs_sbi_header_get(response->http.headers, "location");
    client = location ? smf_mbs_client_from_uri(location) : NULL;
    if (!client) {
        ogs_error("[%s] %s: redirected without a valid Location", t->request->h.method, t->request->h.uri);
        return false;
    }
    uri = redirected_uri(t->request, location);
    ogs_free(t->request->h.uri);
    t->request->h.uri = uri;
    if (response->status == OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT) {
        if (t->location)
            ogs_free(t->location);
        t->location = ogs_strdup(uri);
    }
    return ogs_sbi_send_request_to_client(client, transaction_cb, t->request, t);
}

bool smf_mbs_sbi_is_redirection(int status)
{
    return status == OGS_SBI_HTTP_STATUS_TEMPORARY_REDIRECT || status == OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT;
}

bool smf_mbs_sbi_redirect(ogs_sbi_request_t *request, const ogs_sbi_response_t *response, smf_mbs_sbi_answer_f answered,
        uint32_t key)
{
    transaction_t *t = NULL;

    ogs_assert(request);
    ogs_assert(response);

    t = transaction_new(request, true, answered, key);
    if (follow_redirection(t, response))
        return true;
    transaction_free(t);
    return false;
}

void smf_mbs_sbi_handle_answer(smf_event_t *e)
{
    transaction_t *t = NULL;
    ogs_sbi_message_t message;
    bool parsed = false;

    ogs_assert(e);
    t = e->h.sbi.data;
    ogs_assert(t);

    if (t->response && smf_mbs_sbi_is_redirection(t->response->status) && follow_redirection(t, t->response)) {
        ogs_sbi_response_free(t->response);
        t->response = NULL;
        return;
    }

    if (t->answered) {
        memset(&message, 0, sizeof(message));
        if (t->response && t->parse) {
            parsed = ogs_sbi_parse_response(&message, t->response) == OGS_OK;
            if (!parsed)
                ogs_error("[%s] %s: the answer [%d] cannot be parsed", t->request->h.method, t->request->h.uri,
                        t->response->status);
            else if (message.SearchResult)
                ogs_nnrf_disc_handle_nf_discover_search_result(message.SearchResult);
        } else if (t->response) {
            message.res_status = t->response->status;
        }
        t->answered(t->key, t->response && (parsed || !t->parse) ? &message : NULL, t->location);
        if (parsed)
            ogs_sbi_message_free(&message);
    }
    transaction_free(t);
}
