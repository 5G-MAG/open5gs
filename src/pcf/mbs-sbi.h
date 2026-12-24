/*
 * 5G-MAG Reference Tools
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

#ifndef PCF_MBS_SBI_H
#define PCF_MBS_SBI_H

#include "mbs-policy.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The PCF as a consumer of the Nbsf_Management service (binding of the MBS sessions it serves, TS 29.521 V19.7.0 clauses 4.2.2.4
 * and 4.2.3.4) and of the Nudr_DataRepository service (MBS Session policy control data, TS 29.519 V19.9.0 clause 5.2.16). Both
 * are optional for the PCF (pcf.mbsPolicy.bsfBinding and pcf.mbsPolicy.udrPolicyData); with neither, the service operations
 * of TS 29.537 are answered at once. Each operation below answers the stream itself, after the exchange with the BSF or the UDR.
 */

/* The type of the SBI objects of these exchanges. No NF of lib/sbi holds a context for an MBS session, so the value is outside
 * of ogs_sbi_obj_type_e and the enumeration of lib/sbi stays as it is. */
#define PCF_MBS_SBI_OBJ_TYPE ((ogs_sbi_obj_type_e)(OGS_SBI_OBJ_TOP + 1))

void pcf_mbs_sbi_init(void);
void pcf_mbs_sbi_final(void);

/* The wire forms of the two consumers, so that they run without a peer */
OpenAPI_pcf_mbs_binding_t *pcf_mbs_binding_build(const OpenAPI_mbs_session_id_t *session_id, const char *pcf_id,
        const char *fqdn, OpenAPI_list_t *ip_end_points, const char *recovery_time);
/* The apiRoot of the PCF that the BSF names in its answer to a registration (pcfFqdn or the first IP end point), or NULL */
char *pcf_mbs_binding_api_root(const char *scheme, const cJSON *existing);
/* The value of the 3gpp-Sbi-Target-Nf-Id header of the redirect to that PCF ("nfinst=" and the pcfId of the binding), or NULL */
char *pcf_mbs_binding_target_nf_id(const cJSON *existing);

/* Whether a Create of an MBS Policy Association checks the BSF first: the MBS service information is not present, or the MBS
 * session is an instance of a location-dependent MBS service with an Area Session Policy ID that this PCF does not serve yet */
bool pcf_mbs_bsf_check_wanted(const OpenAPI_mbs_policy_ctxt_data_t *request, uint64_t features, bool session_in_use,
        bool bound);

/*
 * What the PCF does with the answer of the BSF to its DELETE of the binding of an MBS session (Nbsf_Management_Deregister,
 * TS 29.521 V19.7.0 clause 5.3.10.3.2). The status codes 400, 401, 403, 404, 429, 500, 502 and 503 are the mandatory ones of
 * TS 29.500 V19.7.1 table 5.2.7.1-1 for the DELETE method; 307 and 308 are the redirections of the table of the resource.
 */
typedef enum {
    PCF_MBS_BSF_DELETE_DONE = 0,    /* the binding is gone at the BSF (204), or the BSF has none to remove (404) */
    PCF_MBS_BSF_DELETE_REDIRECT,    /* the DELETE is sent again to *target (307, 308) */
    PCF_MBS_BSF_DELETE_RETRY,       /* the DELETE is sent again after *delay_seconds (429, 503) */
    PCF_MBS_BSF_DELETE_FAILED,      /* the BSF did not remove it and it is not asked again */
} pcf_mbs_bsf_delete_action_e;

/* The number of redirections that one DELETE follows, the number of times that it is sent again after an overload answer, the
 * wait when the BSF gives none that can be used, and the longest wait that the PCF takes. No clause gives these four values. */
#define PCF_MBS_BSF_REDIRECT_MAX_HOPS       3
#define PCF_MBS_BSF_RETRY_MAX               3
#define PCF_MBS_BSF_RETRY_DEFAULT_SECONDS   5
#define PCF_MBS_BSF_RETRY_MAX_SECONDS       60

/*
 * \p status is the status code of the answer; \p request_uri the URI that was asked; \p location the Location header and
 * \p retry_after the Retry-After header of the answer (NULL for none); \p body, of \p body_len octets, its body (NULL for none);
 * \p redirects the redirections that this DELETE has followed and \p retries the times that it has been sent again. For
 * PCF_MBS_BSF_DELETE_REDIRECT *target is the URI to ask, to be freed with ogs_free(); for PCF_MBS_BSF_DELETE_RETRY
 * *delay_seconds is the wait.
 */
pcf_mbs_bsf_delete_action_e pcf_mbs_bsf_delete_decide(int status, const char *request_uri, const char *location,
        const char *retry_after, const char *body, size_t body_len, int redirects, int retries, char **target,
        int *delay_seconds);

void pcf_mbs_ex_policy_create(ogs_sbi_stream_t *stream, const OpenAPI_mbs_policy_ctxt_data_t *request);
void pcf_mbs_ex_policy_update(ogs_sbi_stream_t *stream, const char *id, const OpenAPI_mbs_policy_ctxt_data_update_t *request);
void pcf_mbs_ex_policy_delete(ogs_sbi_stream_t *stream, const char *id);
void pcf_mbs_ex_appctx_create(ogs_sbi_stream_t *stream, const OpenAPI_mbs_app_session_ctxt_t *request);
void pcf_mbs_ex_appctx_update(ogs_sbi_stream_t *stream, const char *id, const OpenAPI_mbs_app_session_ctxt_patch_t *request);
void pcf_mbs_ex_appctx_delete(ogs_sbi_stream_t *stream, const char *id);

/* The events of the exchanges (pcf-sm.c): the NRF found no instance or answered the discovery with an error, the BSF or the UDR
 * answered, or the answer did not come in time. */
void pcf_mbs_ex_handle_discovered(ogs_sbi_xact_t *xact, bool found);
void pcf_mbs_ex_handle_response(ogs_sbi_xact_t *xact, ogs_sbi_message_t *recvmsg, const ogs_sbi_response_t *response);
void pcf_mbs_ex_handle_timeout(ogs_sbi_xact_t *xact);
/* The wait before a DELETE of a binding is sent again is over (PCF_EVT_MBS_BSF_DELETE_RETRY) */
void pcf_mbs_ex_handle_retry(ogs_pool_id_t ex_id);

#ifdef __cplusplus
}
#endif

#endif /* PCF_MBS_SBI_H */
