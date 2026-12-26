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

#ifndef PCF_MBS_POLICY_H
#define PCF_MBS_POLICY_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Npcf_MBSPolicyControl and Npcf_MBSPolicyAuthorization (TS 29.537 V19.4.0 clauses 5.2 and 5.3): the MBS policy associations with the MB-SMF
 * and the MBS application session contexts of the AF, NEF or MBSF.
 */
void pcf_npcf_mbspolicycontrol_handle(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, const char *content);
void pcf_npcf_mbspolicyauthorization_handle(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, const char *content);

/* The answers of the BSF and of the UDR to the requests that these services need, and the lack of an answer */
void pcf_mbs_policy_handle_response(ogs_sbi_xact_t *xact, ogs_sbi_message_t *recvmsg, const char *content);
void pcf_mbs_policy_handle_no_response(ogs_sbi_xact_t *xact);
void pcf_mbs_policy_handle_timeout(ogs_pool_id_t client_id);

void pcf_mbs_policy_final(void);

#ifdef __cplusplus
}
#endif

#endif /* PCF_MBS_POLICY_H */
