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

#ifndef SMF_IPTV_H
#define SMF_IPTV_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * IP multicast over a PDU session, for IPTV (TS 23.316 V19.3.0 clause 7.7.1, TS 29.512 V19.8.0 clause C.3 and TS 29.244 V19.6.0
 * clause 5.25): the PCC rules with Multicast Access Control become the PFCP rules with which the UPF accepts or denies the joins of
 * the UE and replicates the data, and the joins and leaves that the UPF reports go to the PCF.
 */

/* smf.iptv: returns OGS_ERROR for a value that is not valid */
int smf_iptv_parse_config(ogs_yaml_iter_t *parent);

/* === N7 =============================================================== */

/* The Policy Control Request Triggers and the Traffic Control Data of a decision, before its PCC rules */
void smf_iptv_take_decision(smf_sess_t *sess, OpenAPI_sm_policy_decision_t *decision);
/* An entry of its pccRules. Returns true when nothing else is to be done with it: a rule without Multicast Access Control is not of
 * here, and one with a QoS of its own also needs its QoS flow. */
bool smf_iptv_take_rule(smf_sess_t *sess, OpenAPI_sm_policy_decision_t *decision, OpenAPI_map_t *entry);

/* === N4 =============================================================== */

/* The PDU session needs a UPF with IPTV */
bool smf_iptv_has_rules(smf_sess_t *sess);
/* The UPF gets the rules that the PDU session is to have now, if it does not have them: after a change of the policy, of the QoS
 * flows or of the MBS sessions that the UE joined, and once the UPF has answered. */
void smf_iptv_update(smf_sess_t *sess);
/* The PFCP Session Modification Request with the changes, NULL if there are none */
ogs_pkbuf_t *smf_iptv_build_n4_request(uint8_t type, smf_sess_t *sess, ogs_pfcp_xact_t *xact);
/* It is answered: \p accepted, or refused, or without answer */
void smf_iptv_n4_answered(smf_sess_t *sess, uint32_t xid, bool accepted);
/* A PFCP Session Establishment Request had every rule (after a restart of the UPF) */
void smf_iptv_restored(smf_sess_t *sess);
/* A Usage Report about the URR \p urr_id. Returns false when the URR is not of here. */
bool smf_iptv_take_report(smf_sess_t *sess, uint32_t urr_id, ogs_pfcp_tlv_usage_report_session_report_request_t *report);

void smf_iptv_remove(smf_sess_t *sess);

#ifdef __cplusplus
}
#endif

#endif /* SMF_IPTV_H */
