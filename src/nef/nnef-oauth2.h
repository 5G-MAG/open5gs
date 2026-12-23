/*
 * The access token of a request to a northbound API of the NEF.
 *
 * Off by default: it is checked only when the NEF is configured with "oauth2.require_token", like every NF that uses the
 * token library of lib/sbi.
 */

#ifndef NEF_OAUTH2_H
#define NEF_OAUTH2_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The response that rejects a request of an AF to a northbound API (401 or 403 with the challenge), NULL when the request may go on:
 * it is for no northbound API, the NEF does not require a token, or the token is valid. \p api_root is the scheme and the authority
 * of the server that received the request, \p now the seconds since the epoch.
 */
ogs_sbi_response_t *nef_oauth2_check(const ogs_sbi_request_t *request, const char *api_root, int64_t now);

/* Answers a request that nef_oauth2_check() rejects on its stream and returns true */
bool nef_oauth2_reject(ogs_sbi_stream_t *stream, ogs_sbi_request_t *request);

/* The name the services of the NEF carry in the NF profile (TS 29.510 clause 6.1.6.3.11) when the NEF requires a token */
void nef_oauth2_build_nf_services(ogs_sbi_nf_instance_t *nf_instance);

#ifdef __cplusplus
}
#endif

#endif /* NEF_OAUTH2_H */
