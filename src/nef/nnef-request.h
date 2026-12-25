/*
 * The checks of a request of an AF to a northbound API of the NEF that no API makes for itself: the mandatory error codes of the table
 * 5.2.6-1 of TS 29.122 that are about the HTTP request as such (406, 411, 429), and the 405 with the Allow header.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 5.29.7.1.
 */

#ifndef NEF_REQUEST_H
#define NEF_REQUEST_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * nef.request in the configuration:
 *   content_length_required: true (default) | false: a POST, PUT or PATCH with a body and no Content-Length header is answered 411;
 *   max_requests_per_second: 0 (default, no limit) or the number of requests of the AFs the NEF takes in a second, the others are
 *                            answered 429 with Retry-After.
 */
int nef_request_parse_config(ogs_yaml_iter_t *iter);
void nef_request_set(bool content_length_required, int max_requests_per_second);
/*
 * nef.unavailable: "nf", or the names of the northbound APIs, separated by commas or blanks, that are out of service: a request of
 * the NEF, or of that API, is answered 500 with the cause NF_FAILOVER, or NF_SERVICE_FAILOVER. OGS_ERROR for a name that is neither.
 */
int nef_request_parse_unavailable(const char *value);
void nef_request_set_unavailable(bool nf, unsigned apis);
bool nef_request_content_length_required(void);
int nef_request_max_per_second(void);

/*
 * The response that refuses a request (406 for a GET whose Accept header takes no JSON, 411, 429), NULL when the request may go on.
 * \p now is the seconds since the epoch; the requests of a second are counted for the limit.
 */
ogs_sbi_response_t *nef_request_check(const ogs_sbi_request_t *request, int64_t now);

/* Answers a request that nef_request_check() refuses on its stream and returns true */
bool nef_request_reject(ogs_sbi_stream_t *stream, ogs_sbi_request_t *request);

/* The 405 response of an operation the target resource does not have; \p allow is the list of the methods it has ("GET, POST") */
ogs_sbi_response_t *nef_method_not_allowed_response(const ogs_sbi_message_t *message, const char *allow);
bool nef_relay_send_method_not_allowed(ogs_sbi_stream_t *stream, const ogs_sbi_message_t *message, const char *allow);

#ifdef __cplusplus
}
#endif

#endif /* NEF_REQUEST_H */
