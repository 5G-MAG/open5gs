/*
 * The SMF relays the User Plane Node Management Information Container (UMIC) between the PCF and the UPF with the NW-TT, as it is (TS 29.512
 * V19.7.0 clauses 4.2.3.23 and 4.2.4.23, TS 29.244 V19.6.0 clause 5.26.3.1): the UMIC of the SmPolicyDecision (tsnBridgeManCont, encoded as
 * Bytes) goes to the UPF in the TSC Management Information IE of a PFCP Session Modification Request, and the UMIC of the PFCP Session
 * Modification Response goes to the PCF in the SmPolicyUpdateContextData (tsnBridgeManCont), with the policy control request trigger
 * TSN_BRIDGE_INFO.
 */

#ifndef SMF_UMIC_H
#define SMF_UMIC_H

#include "ogs-app.h"
#include "ogs-pfcp.h"
#include "ogs-sbi.h"

#ifdef __cplusplus
extern "C" {
#endif

struct smf_sess_s;

/* The UMIC that goes to the UPF next (heap, while the request is built) */
typedef struct smf_umic_sess_s {
    uint8_t     *request;
    int         request_len;
} smf_umic_sess_t;

/* The decision of the PCF has a UMIC: it goes to the UPF of the PDU session */
void smf_umic_apply_decision(struct smf_sess_s *sess, const OpenAPI_sm_policy_decision_t *decision);

/* The UMIC of the PFCP Session Modification Response goes to the PCF, if the PCF armed the trigger TSN_BRIDGE_INFO */
void smf_umic_handle_response(struct smf_sess_s *sess,
        const ogs_pfcp_tlv_tsc_management_information_ie_within_pfcp_session_modification_response_t *tsc);

#ifdef __cplusplus
}
#endif

#endif /* SMF_UMIC_H */
