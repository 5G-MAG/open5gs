/*
 * The NRF as the authorization server of the service based interface (Nnrf_AccessToken): the token endpoint and the Retrieve Key
 * Request custom operation. Off by default: the NRF serves them only when its configuration has "nrf.oauth2.enabled".
 *
 * Basis: 3GPP TS 29.510 V19.8.0 clauses 5.4 and 6.3, 3GPP TS 33.501 V19.7.0 clause 13.4.1.
 *
 * This file is part of Open5GS.
 *
 * This program is free software: you can redistribute it and/or modify it under the terms of the GNU Affero General Public
 * License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later
 * version.
 */

#ifndef NRF_OAUTH2_HANDLER_H
#define NRF_OAUTH2_HANDLER_H

#include "ogs-sbi.h"
#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* What the NRF answers: the HTTP status, the body, its content type and whether it must not be stored by a cache */
typedef struct nrf_oauth2_reply_s {
    int status;
    char *content;                  /* allocated, to be freed with nrf_oauth2_reply_clear() */
    const char *content_type;       /* "application/json" or "application/problem+json" */
    bool no_store;                  /* Cache-Control: no-store and Pragma: no-cache (TS 29.510 tables 6.3.4.2.2-3 and -4) */
} nrf_oauth2_reply_t;

/*
 * The Access Token Request: content_type and body are those of the POST request, now the time in seconds since the epoch. The
 * NF instances registered at the NRF are the ones that the request is checked against.
 */
void nrf_oauth2_token(const char *content_type, const char *body, int64_t now, nrf_oauth2_reply_t *reply);
/* The Retrieve Key Request custom operation: body is the RetrieveKeyReq JSON */
void nrf_oauth2_retrieve_key(const char *body, nrf_oauth2_reply_t *reply);
void nrf_oauth2_reply_clear(nrf_oauth2_reply_t *reply);

/* The HTTP response for a reply (to be sent with ogs_sbi_server_send_response); NULL when it cannot be built */
ogs_sbi_response_t *nrf_oauth2_build_response(const nrf_oauth2_reply_t *reply);

/*
 * OGS_SBI_OAUTH2_RESOURCE_TOKEN or OGS_SBI_OAUTH2_RESOURCE_RETRIEVE_KEY when the NRF serves the request as authorization
 * server; NULL when the request is for another resource, or when "nrf.oauth2.enabled" is not set.
 */
const char *nrf_oauth2_resource(ogs_sbi_request_t *request);
/* Serves the request found by nrf_oauth2_resource() and sends the response on the stream */
bool nrf_nnrf_handle_oauth2(ogs_sbi_stream_t *stream, ogs_sbi_request_t *request, const char *resource);

#ifdef __cplusplus
}
#endif

#endif /* NRF_OAUTH2_HANDLER_H */
