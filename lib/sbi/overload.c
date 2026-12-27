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


#include "ogs-sbi.h"

#include "curl/curl.h"

/*
 * [Implementation-defined] Jaime (UPV): TS 29.500 V19.7.1 clause 6.4.2.2: “The
 * mechanism to achieve this is implementation-specific”. All the requests to
 * the server are held back for the time of its Retry-After, up to this number
 * of seconds, so that a wrong one does not leave the server out for long. A
 * 503 or 429 without Retry-After does not hold anything back.
 */
#define MAX_RETRY_AFTER 600

typedef struct rejected_s {
    ogs_lnode_t lnode;

    ogs_timer_t *timer;
    ogs_sbi_client_cb_f client_cb;
    void *data;
    ogs_sbi_response_t *response;   /* NULL once it is given */
} rejected_t;

static OGS_LIST(rejected_list);

static int parse_retry_after(const char *value);
static ogs_sbi_response_t *build_response(
        const ogs_sbi_request_t *request, int seconds);
static void give_response(void *data);
static void free_rejected(bool all);

/*
 * TS 29.500 V19.7.1 clause 6.4.2.3: “The HTTP header field "Retry-After" may be
 * added in the response to indicate how long the NF Service Consumer has to
 * wait before making a new request.”
 */
void ogs_sbi_overload_update(
        ogs_sbi_client_t *client, const ogs_sbi_response_t *response)
{
    const char *value = NULL;
    int seconds;

    ogs_assert(client);
    ogs_assert(response);

    if (response->status != OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE &&
        response->status != OGS_SBI_HTTP_STATUS_TOO_MANY_REQUESTS)
        return;
    /* It is of a server behind the SCP or the SEPP, not of this one */
    if (ogs_sbi_header_find(response->http.headers, OGS_SBI_VIA))
        return;
    value = ogs_sbi_header_find(response->http.headers, OGS_SBI_RETRY_AFTER);
    seconds = value ? parse_retry_after(value) : 0;
    if (seconds <= 0)
        return;

    ogs_warn("[%s] is overloaded: no more requests in %d seconds",
            response->h.uri ? response->h.uri : "", seconds);
    client->overloaded_until =
        ogs_get_monotonic_time() + ogs_time_from_sec(seconds);
}

/* RFC 9110 section 10.2.3: seconds or a date. 0 if it is wrong or it is over */
static int parse_retry_after(const char *value)
{
    long long seconds = 0;
    time_t date;

    if (value[0] && strspn(value, "0123456789") == strlen(value)) {
        seconds = strlen(value) > 9 ? MAX_RETRY_AFTER : atoi(value);
    } else {
        date = curl_getdate(value, NULL);
        if (date != -1)
            seconds = (long long)date - ogs_time_sec(ogs_time_now());
    }
    return ogs_min(ogs_max(seconds, 0), MAX_RETRY_AFTER);
}

bool ogs_sbi_client_is_overloaded(const ogs_sbi_client_t *client)
{
    ogs_assert(client);
    return client->overloaded_until > ogs_get_monotonic_time();
}

void ogs_sbi_overload_reject(const ogs_sbi_client_t *client,
        ogs_sbi_client_cb_f client_cb,
        const ogs_sbi_request_t *request, void *data)
{
    rejected_t *rejected = NULL;
    ogs_time_t left;

    ogs_assert(client);
    ogs_assert(client_cb);
    ogs_assert(request);

    free_rejected(false);
    rejected = ogs_calloc(1, sizeof(*rejected));
    ogs_assert(rejected);

    left = client->overloaded_until - ogs_get_monotonic_time();
    rejected->client_cb = client_cb;
    rejected->data = data;
    rejected->response =
        build_response(request, ogs_time_sec(ogs_max(left, 0)) + 1);
    rejected->timer =
        ogs_timer_add(ogs_app()->timer_mgr, give_response, rejected);
    ogs_assert(rejected->timer);
    ogs_timer_start(rejected->timer, 1);
    ogs_list_add(&rejected_list, rejected);
}

static ogs_sbi_response_t *build_response(
        const ogs_sbi_request_t *request, int seconds)
{
    ogs_sbi_message_t message;
    OpenAPI_problem_details_t problem;
    ogs_sbi_response_t *response = NULL;
    char value[16];

    memset(&problem, 0, sizeof(problem));
    problem.is_status = true;
    problem.status = OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE;
    problem.title = (char *)"The server is overloaded";
    problem.cause = (char *)"NF_CONGESTION";
    memset(&message, 0, sizeof(message));
    message.http.content_type = (char *)OGS_SBI_CONTENT_PROBLEM_TYPE;
    message.ProblemDetails = &problem;

    response = ogs_sbi_build_response(&message, problem.status);
    ogs_assert(response);
    response->h.method = ogs_strdup(request->h.method);
    response->h.uri = ogs_strdup(request->h.uri);
    ogs_snprintf(value, sizeof(value), "%d", seconds);
    ogs_sbi_header_set(response->http.headers, OGS_SBI_RETRY_AFTER, value);
    return response;
}

/* A timer cannot be deleted in its callback: free_rejected() does it later */
static void give_response(void *data)
{
    rejected_t *rejected = data;
    ogs_sbi_response_t *response = rejected->response;

    rejected->response = NULL;
    rejected->client_cb(OGS_OK, response, rejected->data);
}

static void free_rejected(bool all)
{
    rejected_t *rejected = NULL, *next = NULL;

    ogs_list_for_each_safe(&rejected_list, next, rejected) {
        if (rejected->response && !all)
            continue;
        ogs_list_remove(&rejected_list, rejected);
        ogs_timer_delete(rejected->timer);
        if (rejected->response)
            ogs_sbi_response_free(rejected->response);
        ogs_free(rejected);
    }
}

void ogs_sbi_overload_final(void)
{
    free_rejected(true);
}
