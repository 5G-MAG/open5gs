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

/* The MBS PCC rules of the MBS Policy Decision of the PCF (TS 29.537 clause 5.2.3) and their binding to the MBS QoS
 * flows of the MBS session (TS 23.247 clause 6.10.1, TS 29.513 clause 6.5.3). The MBS Policy Decision of the Create is
 * the whole decision, that of an Update the changes to it. */

typedef struct smf_mbs_pcc_s smf_mbs_pcc_t;

/* A failure of the installation of a decision, as the MbsReport of the MbsErrorReport reports it (TS 29.537 clause
 * 5.2.4.1): rule_id is NULL for a failure of the MBS Policy Decision as a whole */
typedef struct smf_mbs_pcc_failure_s {
    ogs_lnode_t lnode;
    char *rule_id;
    OpenAPI_mbs_pcc_rule_status_e status;
    OpenAPI_mbs_failure_code_e code;
} smf_mbs_pcc_failure_t;

typedef struct smf_mbs_pcc_result_s {
    ogs_list_t failures;                /* smf_mbs_pcc_failure_t */
    smf_mbs_flow_change_t flow_change;  /* what the new binding changed in the MBS QoS flows */
    /* A change whose flows that go and flows that come do not fit one N4mb Session Modification Request is made in two: this one,
     * the flows that go (and those that stay with other parameters), is sent first, and flow_change, the flows that come, after it */
    bool has_flow_change_first;
    smf_mbs_flow_change_t flow_change_first;
    bool flows_changed;                 /* the MBS QoS flows of the session are other than before */
    bool decision_applied;              /* the rules of the decision are those of the session now */
} smf_mbs_pcc_result_t;

/* Installs the MBS Policy Decision of the PCF: the decision is applied to a copy of the rules, bound to MBS QoS flows,
 * and, with \p replace_flows, the flows of the session are replaced (smf_mbs_sess_replace_flows); without it the caller
 * replaces them from smf_mbs_pcc_qos_flows() (an Update of the MBS session does it with the service information).
 * Nothing is changed when the flows do not fit the session. The failures of the rules that could not be installed are
 * listed in result->failures, the other rules are installed. Returns false when the decision as a whole could not be
 * applied. */
bool smf_mbs_pcc_install(smf_mbs_sess_t *mbs_sess, OpenAPI_mbs_policy_decision_t *decision,
        smf_mbs_pcc_result_t *result, bool replace_flows);

void smf_mbs_pcc_result_clear(smf_mbs_pcc_result_t *result);

/* The MBS QoS flows of the session follow the rules as they are (and the MBS service information without rules): for
 * when the Update that would have done it was refused. Returns false when the flows do not fit. */
bool smf_mbs_pcc_resync_flows(smf_mbs_sess_t *mbs_sess, smf_mbs_pcc_result_t *result);

/* Whether the session has MBS PCC rules: its MBS QoS flows then come from their binding, not from the MBS service
 * information */
bool smf_mbs_pcc_active(const smf_mbs_sess_t *mbs_sess);

/* The MBS QoS flows of the installed rules in place of the flows of \p flows (which are freed), QFI and PDR not set.
 * Does nothing when the session has no rules. */
void smf_mbs_pcc_qos_flows(smf_mbs_sess_t *mbs_sess, ogs_list_t *flows);

/* The MBS PCC rules bound to the MBS QoS flow of the key, as the identifiers of a report; NULL when there are none */
OpenAPI_list_t *smf_mbs_pcc_rule_ids_of_flow(const smf_mbs_sess_t *mbs_sess, const char *flow_key);

/* The rating group and the metering method that the MBS charging data of the decision gives (0 and NULL without) */
bool smf_mbs_pcc_charging(const smf_mbs_sess_t *mbs_sess, uint32_t *rating_group, OpenAPI_metering_method_e *method);

/* The Policy Control Request Triggers the PCF armed, and whether it armed MBS_SESSION_UPDATE (true without a list) */
bool smf_mbs_pcc_trigger_armed(const smf_mbs_sess_t *mbs_sess, OpenAPI_mbs_pcrt_e trigger);

/* The MbsErrorReport of the failures of a result (NULL without): one MbsReport for each failure code and status */
OpenAPI_mbs_error_report_t *smf_mbs_pcc_build_error_report(smf_mbs_pcc_result_t *result);

/* The report of all the MBS PCC rules that are bound to an MBS QoS flow as inactive for the failure code: the MBS QoS
 * flows could not be kept at the MB-UPF. NULL when there are none. */
OpenAPI_mbs_error_report_t *smf_mbs_pcc_report_rules(smf_mbs_sess_t *mbs_sess, OpenAPI_mbs_failure_code_e code);

void smf_mbs_pcc_free(smf_mbs_sess_t *mbs_sess);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_PCC_H */
