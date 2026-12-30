/*
 * The Nlmf_Location DetermineLocation request of the AMF for a UE, with the Additional ULI of a UE that is served by an MBSR
 * (TS 23.501 clause 5.35A.6, TS 29.572 clause 6.1.6.2.2).
 */

#ifndef AMF_NLMF_BUILD_H
#define AMF_NLMF_BUILD_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Feature MBSR of the Nlmf_Location API (TS 29.572 clause 6.1.9, feature number 4), as the bit of the supported features */
#define AMF_NLMF_LOC_FEATURE_MBSR   0x8

/*
 * Nlmf_Location DetermineLocation request (POST {apiRoot}/nlmf-loc/v1/determine-location) of a UE: the AMF instance, the SUPI
 * and the NR cell that serves the UE and, for a UE that is served by an MBSR (the NG-RAN node gave the Additional ULI), the
 * mbsrInfo and the additionalUeInfo with the Additional ULI. Only the input parameters that the AMF keeps are set, the
 * others of the operation (location QoS, external client type, ...) belong to the procedure that asks for the location.
 */
ogs_sbi_request_t *amf_nlmf_location_build_determine_location(
        amf_ue_t *amf_ue, void *data);

#ifdef __cplusplus
}
#endif

#endif /* AMF_NLMF_BUILD_H */
