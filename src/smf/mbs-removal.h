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
/* The rules of the QoS flows that left an MBS session and that an MB-UPF may still have */
#ifndef SMF_MBS_REMOVAL_H
#define SMF_MBS_REMOVAL_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct smf_mbs_removal_s {
    ogs_lnode_t lnode;          /* in the removal_list of the MB-UPF */
    uint16_t pdr_id;
    uint32_t far_id;
    uint32_t qer_id;
    uint8_t qfi;
    ogs_pool_id_t xact_id;      /* of the N4mb Session Modification Request that has it, OGS_INVALID_POOL_ID to send it again */
    bool alone;                 /* that request has nothing else */
} smf_mbs_removal_t;

/* The flows that \p change removes are kept until the MB-UPF removes them */
void smf_mbs_flow_removals_keep(smf_mbs_upf_t *upf, const smf_mbs_flow_change_t *change);
/* They are in the request of the PFCP transaction */
void smf_mbs_flow_removals_sent(smf_mbs_upf_t *upf, const smf_mbs_flow_change_t *change, ogs_pool_id_t xact_id);
/* The answer to that request, if it had any: \p cause is 0 when the MB-UPF did not answer */
void smf_mbs_flow_removals_answered(smf_mbs_upf_t *upf, ogs_pool_id_t xact_id, uint8_t cause, uint16_t offending_ie);
/* Those that the MB-UPF refused, or did not answer, are sent again */
void smf_mbs_flow_removals_send_again(smf_mbs_upf_t *upf);
/* The MB-UPF does not have them */
void smf_mbs_flow_removals_forget(smf_mbs_upf_t *upf);

/* Whether an MB-UPF of the MBS session may still have a rule with the identifier of one of \p pdr, or a flow with the QFI */
bool smf_mbs_flow_removals_have_rules_of(const smf_mbs_sess_t *mbs_sess, const ogs_pfcp_pdr_t *pdr);
bool smf_mbs_flow_removals_have_qfi(const smf_mbs_sess_t *mbs_sess, uint8_t qfi);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_REMOVAL_H */
