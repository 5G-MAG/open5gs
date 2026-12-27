/*
 * HR-SBO (Session Breakout for a Home Routed PDU session in the VPLMN) of the SMF: the authorization that the V-SMF asks the H-SMF for,
 * and the HR-SBO mode of the PDU session that follows, which the V-SMF tells the V-UPF acting as Local PSA with the HRSBOM flag of N4.
 * The V-SMF supports HR-SBO when smf.hrSbo is true; the H-SMF authorizes a request when smf.hrSboAuthorize is true.
 * Basis: 3GPP TS 29.502 V19.8.0, clauses 6.1.6.2.72 and 6.1.6.2.73; 3GPP TS 29.244 V19.6.0, clauses 7.5.2.1 and 7.5.4.1.
 */

#ifndef SMF_HR_SBO_H
#define SMF_HR_SBO_H

#include "ogs-app.h"
#include "ogs-sbi.h"

#ifdef __cplusplus
extern "C" {
#endif

struct smf_sess_s;

/* V-SMF: the information of a request for HR-SBO authorization (hrsboAuthReqInd true), or NULL when the V-SMF asks for none: it does not support
 * HR-SBO or the AMF did not say that the breakout is allowed. The caller frees it with OpenAPI_hrsbo_info_from_vplmn_free(). */
OpenAPI_hrsbo_info_from_vplmn_t *smf_hrsbo_request_info(struct smf_sess_s *sess);

/* V-SMF: the answer of the H-SMF to the request; the PDU session works in HR-SBO mode if it authorized the breakout. No information is a refusal. */
void smf_hrsbo_handle_answer(struct smf_sess_s *sess, const OpenAPI_hrsbo_info_from_hplmn_t *info);

/* H-SMF: the request of the V-SMF is kept (no request is none) */
void smf_hrsbo_handle_request(struct smf_sess_s *sess, const OpenAPI_hrsbo_info_from_vplmn_t *info);

/* H-SMF: the answer to a request that was received, or NULL when none was or the H-SMF does not support HR-SBO (HR-SBO is then not allowed) */
OpenAPI_hrsbo_info_from_hplmn_t *smf_hrsbo_answer_info(struct smf_sess_s *sess);

#ifdef __cplusplus
}
#endif

#endif /* SMF_HR_SBO_H */
