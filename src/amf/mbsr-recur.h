/*
 * The recurring time periods of the MBSR Operation allowed information of the Access and Mobility Subscription data
 * (TS 29.503 clause 6.1.6.2.111, type RecurTime), as the AMF evaluates them when it determines whether an MBSR is
 * authorized to operate (TS 23.502 clause 5.2.3.3.1).
 */

#ifndef AMF_MBSR_RECUR_H
#define AMF_MBSR_RECUR_H

#include "ogs-sbi.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Whether \p now is within one of the occurrences of the recurring time period \p recur */
bool amf_mbsr_recur_time_holds(const OpenAPI_recur_time_t *recur, ogs_time_t now);

#ifdef __cplusplus
}
#endif

#endif /* AMF_MBSR_RECUR_H */
