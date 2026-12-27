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

#ifndef PCF_NMBSPOLICYCONTROL_HANDLER_H
#define PCF_NMBSPOLICYCONTROL_HANDLER_H

#include "mbs-policy.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The Npcf_MBSPolicyControl service of TS 29.537 clause 6.1: POST /mbs-policies, GET and DELETE
 * /mbs-policies/{mbsPolicyId}, POST /mbs-policies/{mbsPolicyId}/update */
bool pcf_nmbspolicycontrol_handle(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);

/* The 308 response that redirects a Create to the PCF that already serves the MBS session: Location, and the 3gpp-Sbi-Target-Nf-Id
 * header when the answer has the instance ID of that PCF. The answer keeps its strings. */
ogs_sbi_response_t *pcf_mbs_redirect_response(pcf_mbs_answer_t *answer);

/* Sends the answer of a service operation (a problem details body for an error) and clears it */
void pcf_mbs_send_answer(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, pcf_mbs_answer_t *answer,
        OpenAPI_service_name_e service, const char *resource, const char *id);

#ifdef __cplusplus
}
#endif

#endif /* PCF_NMBSPOLICYCONTROL_HANDLER_H */
