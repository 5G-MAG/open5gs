/*
 * HR-SBO of the SMF: see hr-sbo.h.
 */

#include "context.h"
#include "hr-sbo.h"

OpenAPI_hrsbo_info_from_vplmn_t *smf_hrsbo_request_info(smf_sess_t *sess)
{
    OpenAPI_hrsbo_info_from_vplmn_t *info = NULL;

    ogs_assert(sess);

    /* the V-SMF asks for the authorization of the breakout if it supports HR-SBO and the AMF allows the breakout for the session.
     * Basis: 3GPP TS 29.502 V19.8.0, clause 6.1.6.2.72. */
    if (!smf_self()->hr_sbo || !sess->hrsbo_allowed)
        return NULL;

    info = ogs_calloc(1, sizeof(*info));
    ogs_assert(info);
    info->is_hrsbo_auth_req_ind = true;
    info->hrsbo_auth_req_ind = true;
    return info;
}

void smf_hrsbo_handle_answer(smf_sess_t *sess, const OpenAPI_hrsbo_info_from_hplmn_t *info)
{
    ogs_assert(sess);

    /* the PDU session works in HR-SBO mode if the H-SMF authorized the breakout; the absence of the IE is a refusal.
     * Basis: 3GPP TS 29.502 V19.8.0, clauses 6.1.6.2.10 and 6.1.6.2.73. */
    sess->hr_sbo_mode = smf_self()->hr_sbo && sess->hrsbo_allowed && info &&
        info->is_hrsbo_auth_result && info->hrsbo_auth_result;
}

void smf_hrsbo_handle_request(smf_sess_t *sess, const OpenAPI_hrsbo_info_from_vplmn_t *info)
{
    ogs_assert(sess);

    sess->hrsbo_auth_requested = info && info->is_hrsbo_auth_req_ind && info->hrsbo_auth_req_ind;
}

OpenAPI_hrsbo_info_from_hplmn_t *smf_hrsbo_answer_info(smf_sess_t *sess)
{
    OpenAPI_hrsbo_info_from_hplmn_t *info = NULL;

    ogs_assert(sess);

    /* the information is there if the H-SMF supports HR-SBO and got a request for it; its absence says that HR-SBO is not allowed.
     * Basis: 3GPP TS 29.502 V19.8.0, clause 6.1.6.2.10. */
    if (!smf_self()->hr_sbo || !sess->hrsbo_auth_requested)
        return NULL;

    info = ogs_calloc(1, sizeof(*info));
    ogs_assert(info);
    info->is_hrsbo_auth_result = true;
    info->hrsbo_auth_result = smf_self()->hr_sbo_authorize;
    return info;
}
