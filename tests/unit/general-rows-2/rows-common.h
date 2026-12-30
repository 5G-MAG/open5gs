/*
 * What the unit tests of the rows of general scope (board 84, second chunk) share: the check of a protocol error of an HTTP answer
 * against the table of the protocol and application errors common to the 5GC SBI APIs (TS 29.500 V19.7.1 Table 5.2.7.2-1), which the
 * northbound APIs of the NEF take as their protocol errors (TS 29.122 clause 5.2.6, TS 29.522 clauses 5.19.7.2, 5.20.7.2, 5.26.7.2).
 *
 * TS 29.500 V19.7.1 clause 5.2.7.2: “Table 5.2.7.2-1: Protocol and application errors common to several 5GC SBI API specifications (HTTP server)”
 * TS 29.500 V19.7.1 Table 5.2.7.2-1: “INVALID_MSG_FORMAT | 400 Bad Request | The HTTP request has an invalid format.”
 * TS 29.500 V19.7.1 Table 5.2.7.2-1: “MANDATORY_IE_MISSING | 400 Bad Request | A mandatory IE (within the JSON body or within the variable part of an "apiSpecificResourceUriPart" or within an HTTP header), or conditional IE but mandatory required, for an HTTP method is not included in the request. (NOTE 1)”
 * TS 29.500 V19.7.1 Table 5.2.7.2-1: “RESOURCE_URI_STRUCTURE_NOT_FOUND | 404 Not Found | The request is rejected because a path segmentof an "apiSpecificResourceUriPart" (as defined in clause 4.4.1 of TS 29.501 [5]) neither matches the format of an expected known variable part nor matches the name of an expected fixed part, and therefore is not found in the NF. (NOTE 5)”
 * TS 29.500 V19.7.1 Table 5.2.7.2-1: “UNSPECIFIED_NF_FAILURE | 500 Internal Server Error | The request is rejected due to unspecified reason at the NF. (NOTE 3)”
 */

#ifndef GENERAL_ROWS_2_COMMON_H
#define GENERAL_ROWS_2_COMMON_H

#include <string.h>

typedef struct {
    const char *cause;
    int status;
} rows_common_error_t;

/* The causes of Table 5.2.7.2-1 with the HTTP status code the table gives each */
static const rows_common_error_t rows_common_errors[] = {
    { "INVALID_API", 400 }, { "INVALID_MSG_FORMAT", 400 }, { "INVALID_QUERY_PARAM", 400 },
    { "MANDATORY_QUERY_PARAM_INCORRECT", 400 }, { "OPTIONAL_QUERY_PARAM_INCORRECT", 400 },
    { "MANDATORY_QUERY_PARAM_MISSING", 400 }, { "MANDATORY_IE_INCORRECT", 400 }, { "OPTIONAL_IE_INCORRECT", 400 },
    { "MANDATORY_IE_MISSING", 400 }, { "UNSPECIFIED_MSG_FAILURE", 400 }, { "ACCESS_TOKEN_CLAIM_MISSING", 401 },
    { "RESOURCE_CONTEXT_NOT_FOUND", 400 }, { "ACCESS_TOKEN_CLAIM_MISMATCH", 403 }, { "CCA_VERIFICATION_FAILURE", 403 },
    { "SOURCE_NF_CCA_VERIFICATION_FAILURE", 403 }, { "TOKEN_CCA_MISMATCH", 403 }, { "TOKEN_SOURCE_NF_CCA_MISMATCH", 403 },
    { "MODIFICATION_NOT_ALLOWED", 403 }, { "MISSING_PARAMETER", 403 }, { "SUBSCRIPTION_NOT_FOUND", 404 },
    { "RESOURCE_URI_STRUCTURE_NOT_FOUND", 404 }, { "INCORRECT_LENGTH", 411 }, { "MAX_JSON_SIZE_EXCEEDED", 413 },
    { "NF_CONGESTION_RISK", 429 }, { "NF_SERVICE_CONGESTION_RISK", 429 }, { "INSUFFICIENT_RESOURCES", 500 },
    { "UNSPECIFIED_NF_FAILURE", 500 }, { "SYSTEM_FAILURE", 500 }, { "NF_FAILOVER", 500 }, { "NF_SERVICE_FAILOVER", 500 },
    { "INBOUND_SERVER_ERROR", 502 }, { "NF_CONGESTION", 503 }, { "NF_SERVICE_CONGESTION", 503 },
    { "TARGET_NF_NOT_REACHABLE", 504 }, { "TIMED_OUT_REQUEST", 504 },
    { NULL, 0 }
};

/* Whether the error \p cause with the status \p status is one of the table; no cause is no error of the table to check */
static inline int rows_common_error_listed(int status, const char *cause)
{
    int i;

    if (!cause)
        return 1;
    for (i = 0; rows_common_errors[i].cause; i++) {
        if (rows_common_errors[i].status == status && !strcmp(rows_common_errors[i].cause, cause))
            return 1;
    }
    return 0;
}

#endif /* GENERAL_ROWS_2_COMMON_H */
