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

#ifndef SMF_MBS_PCC_H
#define SMF_MBS_PCC_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The MBS policy decision the PCF provisions in the answers of Npcf_MBSPolicyControl (TS 29.537 V19.4.0 clause 5.2.3): its
 * MBS PCC rules are bound to the MBS QoS flows of the session, with the MBS Session-AMBR and the MBS charging data. */

/* Takes the decision of an answer of the PCF: what it changes of the one the session has. The rules that cannot be
 * installed are left out and kept to be reported. The QoS flows are not touched. Until smf_mbs_pcc_confirm() the decision
 * before is kept too. */
void smf_mbs_pcc_take(smf_mbs_sess_t *mbs_sess, const OpenAPI_mbs_policy_decision_t *decision);

/* The same with the whole decision that the PCF has now. Returns false, and there is nothing to confirm, when it is the one
 * that the session has. */
bool smf_mbs_pcc_take_whole(smf_mbs_sess_t *mbs_sess, const OpenAPI_mbs_policy_decision_t *decision);

/* Whether the decision taken could be applied to the session: if not, the session goes back to the decision before, and
 * the rules that changed are reported as failed */
void smf_mbs_pcc_confirm(smf_mbs_sess_t *mbs_sess, bool applied);

/* The MB-UPF refused the change of the QoS flows of the last decision: its rules are reported */
void smf_mbs_pcc_not_enforced(smf_mbs_sess_t *mbs_sess);

/* The MBS QoS flows of the session: those its PCC rules are bound to, or those of the MBS service information
 * \p mbs_serv_info when the PCF gave no rule. */
void smf_mbs_pcc_qos_flows(smf_mbs_sess_t *mbs_sess, OpenAPI_mbs_service_info_t *mbs_serv_info, ogs_list_t *flows);

/* Whether PCC rules of the PCF give the QoS flows of the session */
bool smf_mbs_pcc_has_rules(const smf_mbs_sess_t *mbs_sess);

/* Replaces the QoS flows of a session that has no user plane yet by those of the decision taken. Returns false when the
 * PCF gave rules and none could be installed. */
bool smf_mbs_pcc_set_first_flows(smf_mbs_sess_t *mbs_sess);

/* The rating groups of the MBS charging data the PCC rules refer to, each one once, and what is counted for them. Returns
 * how many, 0 when the PCF gave none. */
#define SMF_MBS_MAX_RATING_GROUPS 16
typedef struct smf_mbs_rating_group_s {
    uint32_t id;
    bool duration, volume;
} smf_mbs_rating_group_t;
int smf_mbs_pcc_rating_groups(const smf_mbs_sess_t *mbs_sess, smf_mbs_rating_group_t groups[SMF_MBS_MAX_RATING_GROUPS]);

/* The failures to report to the PCF, or NULL when there is none. The caller owns it, and it is not given again. */
OpenAPI_mbs_error_report_t *smf_mbs_pcc_take_error_report(smf_mbs_sess_t *mbs_sess);
bool smf_mbs_pcc_has_failures(const smf_mbs_sess_t *mbs_sess);

/* The decision goes with the session */
void smf_mbs_pcc_clear(smf_mbs_sess_t *mbs_sess);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_PCC_H */
