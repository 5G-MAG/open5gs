/*
 * Copyright (C) 2026 by 5G-MAG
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

#ifndef NEF_RELAY_H
#define NEF_RELAY_H

#define NEF_HTTP_STATUS_BAD_GATEWAY 502

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* A request of the NEF to a producer, handed to nef_relay_build_request() as the data of the transaction */
typedef struct nef_relay_s {
    const char *method;         /* OGS_SBI_HTTP_METHOD_* */
    const char *service_name;   /* e.g. "nmbsf-mbs-us" */
    const char *resource;       /* first resource component, e.g. "mbs-user-services" */
    const char *res_id;         /* the id of the resource at the producer, NULL for a collection */
    const char *res_id2;        /* a second id below res_id, e.g. the subscription of the MBS sessions collection, or NULL */
    const char *content_type;   /* NULL when the request has no body */
    const char *body;
    const char *query_name;     /* a query parameter of the request, or NULL */
    const char *query_value;
    const char *query_name2;    /* a second query parameter of the request, or NULL */
    const char *query_value2;
    const char *routing_binding;    /* the value of the 3gpp-Sbi-Routing-Binding field of the request, or NULL */
    const char *api_version;    /* the apiVersion of the producer's API (OGS_SBI_API_V*), NULL for v1 */
} nef_relay_t;

ogs_sbi_request_t *nef_relay_build_request(nef_res_t *res, void *data);

/* Whether the first segment of the path of \p uri is the API name of a NEF northbound API of the MBS */
bool nef_uri_is_northbound(const char *uri);
/* Whether the first segment of the path of \p uri is the service name \p service_name of a producer */
bool nef_uri_is_service(const char *uri, const char *service_name);
/* Whether the first segment of the path of \p uri is the API name of the callback URIs the NEF hands to its producers */
bool nef_uri_is_callback(const char *uri);
/* The callback URI of \p server for the notifications of the subscription \p res_id of the NEF, as a new string */
char *nef_callback_uri(ogs_sbi_server_t *server, const char *res_id);
/* The same for the callback resource \p resource (NEF_CALLBACK_RESOURCE_*) */
char *nef_callback_uri_of(ogs_sbi_server_t *server, const char *resource, const char *res_id);
/* The request that relays a notification to the AF: POST of \p body to \p uri */
ogs_sbi_request_t *nef_relay_build_notification(const char *uri, const char *body);
/* Send \p body, a notification, to the notification URI \p uri of an AF; false if it cannot be sent (the answer is only logged) */
bool nef_relay_notify_af(const char *uri, const char *body);
/*
 * The media type that the body of a request with \p method to the resource \p resource (first resource component) of the northbound API
 * \p api_name has to have; NULL for a method that takes no body.
 */
const char *nef_request_media_type(const char *api_name, const char *method, const char *resource);
/*
 * The 415 response for a request whose body has a media type the operation does not take (with the Accept-Patch field of the PATCH
 * method that takes another patch document); NULL when the request may go on (no body, no Content-Type, or the right one).
 */
ogs_sbi_response_t *nef_media_type_check(const ogs_sbi_request_t *request, const char *api_name, const char *resource);

/*
 * The JSON Pointer (RFC 6901) of the IE that the check of the NEF named \p name, as a new string: the name of an attribute, or the names of
 * the attributes down to it joined by dots; the name of a data type or the label of an API (it starts in upper case) stands for the body.
 */
char *nef_json_pointer_of_name(const char *name);
/*
 * The cause of table 5.2.7.2-1 of TS 29.500 that an error of the NEF has when the place that raises it names none: NF_CONGESTION_RISK for
 * 429, UNSPECIFIED_NF_FAILURE for 500, INBOUND_SERVER_ERROR for 502 and NF_SERVICE_CONGESTION for 503; NULL for the other statuses.
 */
const char *nef_error_cause_default(int status);
/* The cause that an answer of the NEF carries: the one its caller gave, else the default of its status code */
const char *nef_relay_error_cause(int status, const char *cause);
/*
 * The error answer to the AF, which for the causes whose note asks for it (the IE or the query parameter that is missing or incorrect)
 * names the IE in invalidParams: \p detail is its name as nef_json_pointer_of_name() takes it.
 */
bool nef_relay_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message, const char *title, const char *detail,
        const char *cause);
/* Whether the body of \p request is not JSON that can be parsed; a request without a body is not malformed */
bool nef_request_body_malformed(const ogs_sbi_request_t *request);

/* Replace the string attribute \p member of \p doc by \p value; false if \p doc has no string attribute of that name */
bool nef_json_replace_string(cJSON *doc, const char *member, const char *value);
/* The last path segment of \p uri (a Location value), as a new string; NULL if it has none */
char *nef_uri_last_segment(const char *uri);

/*
 * The first member of \p names that \p doc, a JSON object, lacks; NULL if it has all of them.
 * (An AF representation is checked for the mandatory attributes of its data type before it is relayed.)
 */
const char *nef_json_missing_member(cJSON *doc, const char *const names[]);

/* Send \p body (JSON text, may be NULL) with \p status to the AF, with a Location header when \p location is not NULL */
void nef_relay_send(ogs_sbi_stream_t *stream, int status, const char *content_type, const char *location, const char *body);

/*
 * Answer the AF with what a producer answered: its status, its body (a representation or a ProblemDetails with its "cause")
 * and its content type. A failure of the producer without a body is answered with an empty ProblemDetails of that status.
 */
void nef_relay_producer_error(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);

#ifdef __cplusplus
}
#endif

#endif /* NEF_RELAY_H */
