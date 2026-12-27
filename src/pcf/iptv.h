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

#ifndef PCF_IPTV_H
#define PCF_IPTV_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * IPTV: the Multicast Access Control of the PDU sessions. The PCF reads the IPTV configurations of the UE and of its groups at the UDR, and
 * keeps up with their changes (TS 29.513 V19.7.0 clauses 5.2.1 and 5.5.7). They become PCC rules for the SMF (TS 29.512 V19.8.0
 * clause C.3.6.1).
 */

/* The key "iptv" of the configuration */
int pcf_iptv_parse_config(ogs_yaml_iter_t *parent);
/* What it refers to is configured too */
bool pcf_iptv_check_config(void);
bool pcf_iptv_is_enabled(void);
void pcf_iptv_final(void);

/*
 * Called before the answer to the creation of the SM policy association. True if the UDR is asked first: the creation is answered later with
 * pcf_sbi_send_smpolicycontrol_create_response(), and this function is then false.
 */
bool pcf_iptv_prepare(pcf_sess_t *sess, ogs_sbi_stream_t *stream);
/* The SM policy association ends */
void pcf_iptv_stop(pcf_sess_t *sess);

/* The PCC rules and what they refer to for the answer to the creation, to be freed; NULL if there are none */
OpenAPI_sm_policy_decision_t *pcf_iptv_first_decision(pcf_sess_t *sess);
/* The policy control request triggers that IPTV needs. A decision that has the attribute replaces those that the SMF has. */
void pcf_iptv_add_triggers(pcf_sess_t *sess, OpenAPI_list_t *triggers);

/* The SMF tells that the UE joined a channel, or that a PCC rule cannot be enforced */
void pcf_iptv_handle_update(pcf_sess_t *sess, OpenAPI_sm_policy_update_context_data_t *update);

/* The UDR tells that an IPTV configuration changed; the request is answered */
void pcf_iptv_handle_notification(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, const char *content);
/* The answers of the UDR */
bool pcf_iptv_is_response(const ogs_sbi_message_t *recvmsg);
void pcf_iptv_handle_response(ogs_sbi_xact_t *xact, ogs_sbi_message_t *recvmsg, const char *content);
void pcf_iptv_handle_no_response(ogs_sbi_xact_t *xact);
void pcf_iptv_handle_timeout(ogs_pool_id_t id, bool is_preview);

#ifdef __cplusplus
}
#endif

#endif /* PCF_IPTV_H */
