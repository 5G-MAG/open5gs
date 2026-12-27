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

#include "notify.h"
#include "sbi-path.h"

typedef struct notification_s {
    char *uri;
    char *content;
    bool is_redirected;
} notification_t;

static bool send_notification(notification_t *notification);
static int notification_answered(
        int status, ogs_sbi_response_t *response, void *data);
static void free_notification(notification_t *notification);

void nef_notify(const char *uri, cJSON *body)
{
    notification_t *notification = ogs_calloc(1, sizeof(*notification));

    ogs_assert(uri);
    ogs_assert(body);
    ogs_assert(notification);

    notification->uri = ogs_strdup(uri);
    notification->content = cJSON_PrintUnformatted(body);
    ogs_assert(notification->uri && notification->content);
    cJSON_Delete(body);

    if (!send_notification(notification))
        free_notification(notification);
}

void nef_notify_test(const char *uri, const char *subscription)
{
    cJSON *body = cJSON_CreateObject();

    ogs_assert(body);
    cJSON_AddStringToObject(body, "subscription", subscription);
    nef_notify(uri, body);
}

/* The AF is out of the reach of the SCP: the NEF sends to it directly. */
static bool send_notification(notification_t *notification)
{
    ogs_sbi_client_t *client = nef_af_client(notification->uri);
    ogs_sbi_request_t *request = NULL;
    bool rc;

    if (!client) return false;

    request = ogs_sbi_request_new();
    ogs_assert(request);
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_POST);
    request->h.uri = ogs_strdup(notification->uri);
    request->http.content = ogs_strdup(notification->content);
    ogs_assert(request->http.content);
    request->http.content_length = strlen(request->http.content);
    ogs_sbi_header_set(request->http.headers,
            OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    ogs_sbi_header_set(request->http.headers, OGS_SBI_USER_AGENT,
            OpenAPI_nf_type_ToString(OpenAPI_nf_type_NEF));

    rc = ogs_sbi_client_send_request(
            client, notification_answered, request, notification);
    ogs_sbi_request_free(request);
    if (!rc)
        ogs_error("Cannot notify [%s]", notification->uri);

    return rc;
}

/*
 * TS 29.122 V19.8.0 clause 5.2.10: “The SCEF should then send the HTTP request towards the new target SCS/AS.”
 */
static int notification_answered(
        int status, ogs_sbi_response_t *response, void *data)
{
    notification_t *notification = data;
    const char *location = NULL;
    bool is_sent = false;

    if (status != OGS_OK || !response) {
        ogs_warn("The AF does not answer the notification [%s]",
                notification->uri);
        free_notification(notification);
        return OGS_ERROR;
    }

    location = ogs_sbi_header_get(response->http.headers, OGS_SBI_LOCATION);
    if ((response->status == OGS_SBI_HTTP_STATUS_TEMPORARY_REDIRECT ||
         response->status == OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT) &&
        location && !notification->is_redirected) {
        ogs_free(notification->uri);
        notification->uri = ogs_strdup(location);
        notification->is_redirected = true;
        is_sent = send_notification(notification);
    } else if (response->status < 200 || response->status > 299) {
        ogs_warn("The AF refuses the notification [%s:%d]",
                notification->uri, response->status);
    }

    ogs_sbi_response_free(response);
    if (!is_sent)
        free_notification(notification);

    return OGS_OK;
}

static void free_notification(notification_t *notification)
{
    ogs_free(notification->uri);
    ogs_free(notification->content);
    ogs_free(notification);
}
