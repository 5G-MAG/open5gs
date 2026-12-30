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

#include "mbs-removal.h"
#include "n4mb-build.h"
#include "pfcp-path.h"

/* [Implementation-defined] Jaime (UPV): TS 29.537 V19.4.0 clause 5.2.4.1: “the removal of MBS PCC rule(s) shall not fail.” The MB-SMF
 * asks the MB-UPF again after this time, for as long as it refuses the removal or does not answer. */
#define SEND_AGAIN_AFTER ogs_time_from_sec(10)

static void send_again_timeout(void *data)
{
    smf_mbs_flow_removals_send_again(data);
}

static smf_mbs_removal_t *find(smf_mbs_upf_t *upf, uint16_t pdr_id)
{
    smf_mbs_removal_t *removal = NULL;

    ogs_list_for_each(&upf->removal_list, removal)
        if (removal->pdr_id == pdr_id)
            return removal;
    return NULL;
}

void smf_mbs_flow_removals_keep(smf_mbs_upf_t *upf, const smf_mbs_flow_change_t *change)
{
    int i;

    ogs_assert(upf);

    for (i = 0; change && i < change->num_removed; i++) {
        smf_mbs_removal_t *removal = find(upf, change->removed[i].pdr_id);

        if (removal)
            continue;
        removal = ogs_calloc(1, sizeof(*removal));
        ogs_assert(removal);
        removal->pdr_id = change->removed[i].pdr_id;
        removal->far_id = change->removed[i].far_id;
        removal->qer_id = change->removed[i].qer_id;
        removal->qfi = change->removed[i].qfi;
        ogs_list_add(&upf->removal_list, removal);
    }
    if (ogs_list_empty(&upf->removal_list))
        return;
    if (!upf->t_removal) {
        upf->t_removal = ogs_timer_add(ogs_app()->timer_mgr, send_again_timeout, upf);
        ogs_assert(upf->t_removal);
    }
    if (!upf->t_removal->running)
        ogs_timer_start(upf->t_removal, SEND_AGAIN_AFTER);
}

/* The only change of the request is the removal of one flow */
static bool is_alone(const smf_mbs_flow_change_t *change)
{
    return change->num_removed == 1 && !change->num_added && !change->num_updated && !change->num_refiltered &&
        !change->ambr_qer_added && !change->ambr_qer_updated && !change->ambr_qer_removed;
}

void smf_mbs_flow_removals_sent(smf_mbs_upf_t *upf, const smf_mbs_flow_change_t *change, ogs_pool_id_t xact_id)
{
    int i;

    ogs_assert(upf);

    for (i = 0; change && i < change->num_removed; i++) {
        smf_mbs_removal_t *removal = find(upf, change->removed[i].pdr_id);

        ogs_assert(removal);
        removal->xact_id = xact_id;
        removal->alone = is_alone(change);
    }
}

static void removal_free(smf_mbs_upf_t *upf, smf_mbs_removal_t *removal)
{
    ogs_list_remove(&upf->removal_list, removal);
    ogs_free(removal);
}

/* [Implementation-defined] Jaime (UPV): TS 29.244 does not say how the UP function answers to a Remove PDR for a PDR that it does
 * not have. The refusal of a removal alone because of its PDR ID is taken for that. */
static bool is_unknown(const smf_mbs_removal_t *removal, uint8_t cause, uint16_t offending_ie)
{
    return removal->alone && cause == OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT && offending_ie == OGS_PFCP_PDR_ID_TYPE;
}

void smf_mbs_flow_removals_answered(smf_mbs_upf_t *upf, ogs_pool_id_t xact_id, uint8_t cause, uint16_t offending_ie)
{
    smf_mbs_removal_t *removal = NULL, *next = NULL;

    ogs_assert(upf);

    if (cause == OGS_PFCP_CAUSE_SESSION_CONTEXT_NOT_FOUND) {
        smf_mbs_flow_removals_forget(upf);
        return;
    }
    ogs_list_for_each_safe(&upf->removal_list, next, removal) {
        if (removal->xact_id != xact_id)
            continue;
        if (cause == OGS_PFCP_CAUSE_REQUEST_ACCEPTED || is_unknown(removal, cause, offending_ie))
            removal_free(upf, removal);
        else
            removal->xact_id = OGS_INVALID_POOL_ID;
    }
}

void smf_mbs_flow_removals_send_again(smf_mbs_upf_t *upf)
{
    smf_mbs_removal_t *removal = NULL;

    ogs_assert(upf);

    if (upf->deleting)
        smf_mbs_flow_removals_forget(upf);
    ogs_list_for_each(&upf->removal_list, removal) {
        smf_mbs_flow_change_t change;
        smf_n4mb_modification_t mod;

        if (removal->xact_id != OGS_INVALID_POOL_ID)
            continue;
        memset(&change, 0, sizeof(change));
        change.num_removed = 1;
        change.removed[0].pdr_id = removal->pdr_id;
        change.removed[0].far_id = removal->far_id;
        change.removed[0].qer_id = removal->qer_id;
        change.removed[0].qfi = removal->qfi;
        memset(&mod, 0, sizeof(mod));
        mod.flows = &change;
        ogs_warn("MBS session mbsSessionRef[%s]: the MB-UPF is asked again to remove the QoS flow [%d]",
                upf->mbs_sess->mbs_session_ref, removal->qfi);
        ogs_expect(smf_5gc_pfcp_n4mb_send_session_modification_request(upf, &mod) == OGS_OK);
    }
    if (!ogs_list_empty(&upf->removal_list))
        ogs_timer_start(upf->t_removal, SEND_AGAIN_AFTER);
}

void smf_mbs_flow_removals_forget(smf_mbs_upf_t *upf)
{
    smf_mbs_removal_t *removal = NULL, *next = NULL;

    ogs_assert(upf);

    ogs_list_for_each_safe(&upf->removal_list, next, removal)
        removal_free(upf, removal);
    if (upf->t_removal)
        ogs_timer_delete(upf->t_removal);
    upf->t_removal = NULL;
}

bool smf_mbs_flow_removals_have_rules_of(const smf_mbs_sess_t *mbs_sess, const ogs_pfcp_pdr_t *pdr)
{
    smf_mbs_upf_t *upf = NULL;
    smf_mbs_removal_t *removal = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(pdr && pdr->far && pdr->qer);

    ogs_list_for_each(&mbs_sess->upf_list, upf)
        ogs_list_for_each(&upf->removal_list, removal)
            if (removal->pdr_id == pdr->id || removal->far_id == pdr->far->id || removal->qer_id == pdr->qer->id)
                return true;
    return false;
}

bool smf_mbs_flow_removals_have_qfi(const smf_mbs_sess_t *mbs_sess, uint8_t qfi)
{
    smf_mbs_upf_t *upf = NULL;
    smf_mbs_removal_t *removal = NULL;

    ogs_assert(mbs_sess);

    ogs_list_for_each(&mbs_sess->upf_list, upf)
        ogs_list_for_each(&upf->removal_list, removal)
            if (removal->qfi == qfi)
                return true;
    return false;
}
