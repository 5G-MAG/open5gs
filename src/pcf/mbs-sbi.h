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

void pcf_mbs_ex_policy_create(ogs_sbi_stream_t *stream, const OpenAPI_mbs_policy_ctxt_data_t *request);
void pcf_mbs_ex_policy_update(ogs_sbi_stream_t *stream, const char *id, const OpenAPI_mbs_policy_ctxt_data_update_t *request);
void pcf_mbs_ex_policy_delete(ogs_sbi_stream_t *stream, const char *id);
void pcf_mbs_ex_appctx_create(ogs_sbi_stream_t *stream, const OpenAPI_mbs_app_session_ctxt_t *request);
void pcf_mbs_ex_appctx_update(ogs_sbi_stream_t *stream, const char *id, const OpenAPI_mbs_app_session_ctxt_patch_t *request);
void pcf_mbs_ex_appctx_delete(ogs_sbi_stream_t *stream, const char *id);

/* The events of the exchanges (pcf-sm.c): the NRF found no instance or answered the discovery with an error, the BSF or the UDR
 * answered, or the answer did not come in time. */
void pcf_mbs_ex_handle_discovered(ogs_sbi_xact_t *xact, bool found);
void pcf_mbs_ex_handle_response(ogs_sbi_xact_t *xact, ogs_sbi_message_t *recvmsg);
void pcf_mbs_ex_handle_timeout(ogs_sbi_xact_t *xact);

#ifdef __cplusplus
}
#endif

#endif /* PCF_MBS_SBI_H */
