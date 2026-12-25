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

#include "context.h"
#include "mbs-ctxcons.h"
#include "mbs-join.h"
#include "mbs-nas.h"
#include "mbs-ctxcons.h"
#include "mbs-qosflow.h"
#include "mbs-removal.h"
#include "mbs-indiv.h"
#include "mbs-assistance.h"
#include "mbs-mobility.h"
#include "namf-build.h"
#include "ngap-build.h"
#include "sbi-path.h"

/* Whether the PDU session joined a multicast MBS session that is not being released, and whether the UE has MBS assistance information
 * for one of them (\p assistance_only) */
static bool joined_a_session(smf_sess_t *sess, bool assistance_only)
{
    smf_mbs_sess_t *mbs_sess = NULL;
    smf_mbs_ctx_cons_t *cons = NULL;
    smf_ue_t *smf_ue = smf_ue_find_by_id(sess->smf_ue_id);

    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, mbs_sess) {
        if (mbs_sess->release_triggered || !smf_mbs_sess_has_joined_ue(mbs_sess, sess->id))
            continue;
        if (!assistance_only || (smf_ue && smf_ue_mbs_assistance_info(smf_ue, mbs_sess->tmgi)))
            return true;
    }

    /* the sessions of other MB-SMFs, the contexts that this SMF consumes */
    for (cons = smf_mbs_ctx_cons_first(); cons; cons = smf_mbs_ctx_cons_next(cons)) {
        if (!smf_mbs_ctx_cons_is_ready(cons) || !smf_mbs_ctx_cons_has_joined_ue(cons, sess->id))
            continue;
        if (!assistance_only || (smf_ue && smf_ue_mbs_assistance_info(smf_ue, &cons->tmgi)))
            return true;
    }

    return false;
}

void smf_mbs_mobility_path_switch_support(smf_sess_t *sess, int level)
{
    bool supported = level > 0;

    ogs_assert(sess);

    sess->mbs_path_switch_pending = false;

    if (supported && !HOME_ROUTED_ROAMING_IN_VSMF(sess)) {
        /* The source NG-RAN node did not support MBS (the NG-RAN node that the PDU session had said so, or the one that did not say it),
         * and the target node does: the data of the multicast MBS sessions reaches the UE over the N3 tunnel of the PDU session until
         * the target node has the multicast MBS session information and has answered. The delivery is not changed at the Path Switch
         * Request. Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.3.4. */
        if (sess->mbs_ngran_support == SMF_MBS_NGRAN_SUPPORT_NO && joined_a_session(sess, false)) {
            sess->mbs_path_switch_pending = true;
            return;
        }

        /* The target node supports multicast reception in RRC_INACTIVE state and the source node did not: the modification of the PDU
         * session gives it the MBS assistance information. The delivery is shared already.
         * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.3.8.1. */
        if (sess->mbs_ngran_support == SMF_MBS_NGRAN_SUPPORT_YES && level >= 2 && !sess->mbs_ngran_rrc_inactive &&
                joined_a_session(sess, true))
            sess->mbs_path_switch_pending = true;
    }

    smf_mbs_indiv_ngran_support_level(sess, level);
}

void smf_mbs_mobility_handover_target(smf_sess_t *sess, struct NGAP_ProtocolExtensionContainer *ext)
{
    int level;

    ogs_assert(sess);

    level = smf_mbs_ngran_support_level_in_extensions(ext, SMF_MBS_SUPPORT_HANDOVER_REQUEST_ACK);
    sess->handover.mbs_known = true;
    sess->handover.mbs_ngran_supported = level > 0;
    sess->handover.mbs_ngran_rrc_inactive = level >= 2;
}

void smf_mbs_mobility_handover_completed(smf_sess_t *sess)
{
    ogs_assert(sess);

    if (!sess->handover.mbs_known)
        return;
    sess->handover.mbs_known = false;
    /* the multicast MBS sessions of the PDU session follow the target NG-RAN node: individually delivered or not any more */
    smf_mbs_indiv_ngran_support_level(sess, !sess->handover.mbs_ngran_supported ? 0 : sess->handover.mbs_ngran_rrc_inactive ? 2 : 1);
}

void smf_mbs_mobility_path_switch_acknowledged(smf_sess_t *sess)
{
    smf_ue_t *smf_ue = NULL;
    smf_mbs_sess_t *mbs_sess = NULL;
    smf_mbs_ctx_cons_t *cons = NULL;
    smf_mbs_nas_session_info_t *info = NULL;
    smf_mbs_nas_session_info_t *next = NULL;
    smf_n1_n2_message_transfer_param_t param;
    ogs_list_t list;

    ogs_assert(sess);

    if (!sess->mbs_path_switch_pending) {
        /* The Path Switch Request had no MBS support information (the target NG-RAN node does not support MBS): the QoS flows dedicated for
         * multicast of the multicast MBS sessions that are still inactive, which the SMF provided before, are removed after the path switch
         * is acknowledged, from the UE and the NG-RAN node (the individual delivery of a session that is inactive has no DL PDRs).
         * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.3.7. */
        if (sess->mbs_ngran_support == SMF_MBS_NGRAN_SUPPORT_NO && !HOME_ROUTED_ROAMING_IN_VSMF(sess) &&
                smf_mbs_assoc_flows_release_if(sess, smf_mbs_session_inactive))
            smf_mbs_removal_release_flows_at_ngran(sess);
        return;
    }
    sess->mbs_path_switch_pending = false;

    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);

    /* The modification of the associated PDU session at the target NG-RAN node, with the multicast MBS session related information as
     * in step 7 of clause 7.2.1.3: an MBS Session ID for each multicast MBS session that the PDU session joined (the entries are the
     * ones of a recognised JOIN, as the activation of an MBS session builds them).
     * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.3.4. */
    ogs_list_init(&list);
    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, mbs_sess) {
        if (mbs_sess->release_triggered || !smf_mbs_sess_has_joined_ue(mbs_sess, sess->id))
            continue;

        info = ogs_calloc(1, sizeof(*info));
        ogs_assert(info);
        info->recognized = true;
        info->operation = SMF_MBS_NAS_OPERATION_JOIN;
        info->mbs_sess_found = true;
        info->accepted = true;
        info->tmgi = *mbs_sess->tmgi;
        /* Why: the target node is given the Area Session ID of the part of a location dependent session that the UE is joined to, the
         * new one if the move changed it, as it is for a session of another MB-SMF below.
         * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.4.2.3. */
        info->has_area_session_id = mbs_sess->location_dependent;
        info->area_session_id = mbs_sess->area_session_id;
        ogs_list_add(&list, &info->lnode);
    }
    for (cons = smf_mbs_ctx_cons_first(); cons; cons = smf_mbs_ctx_cons_next(cons)) {
        if (!smf_mbs_ctx_cons_is_ready(cons) || !smf_mbs_ctx_cons_has_joined_ue(cons, sess->id))
            continue;

        info = ogs_calloc(1, sizeof(*info));
        ogs_assert(info);
        info->recognized = true;
        info->operation = SMF_MBS_NAS_OPERATION_JOIN;
        info->mbs_sess_found = true;
        info->accepted = true;
        info->tmgi = cons->tmgi;
        /* the Area Session ID of the area of the UE, for a location dependent session of another MB-SMF */
        info->has_area_session_id = smf_mbs_ctx_cons_joined_area(&cons->tmgi, sess->id, &info->area_session_id);
        ogs_list_add(&list, &info->lnode);
    }

    if (!ogs_list_count(&list))
        return;

    memset(&param, 0, sizeof(param));
    param.state = SMF_MBS_SESSION_ACTIVATION;
    param.n2smbuf = ngap_build_pdu_session_resource_modify_request_transfer_mbs_qos(sess, &list);
    if (param.n2smbuf) {
        ogs_info("[%s:%d] Path switch from an NG-RAN node without MBS support: N2 SM information of the joined MBS sessions sent",
                smf_ue && smf_ue->supi ? smf_ue->supi : "-", sess->psi);
        smf_namf_comm_send_n1_n2_message_transfer(sess, NULL, &param);
    } else {
        ogs_error("[%s:%d] Path switch: the N2 SM information of the joined MBS sessions could not be built",
                smf_ue && smf_ue->supi ? smf_ue->supi : "-", sess->psi);
    }

    ogs_list_for_each_safe(&list, next, info) {
        ogs_list_remove(&list, info);
        ogs_free(info);
    }
}
