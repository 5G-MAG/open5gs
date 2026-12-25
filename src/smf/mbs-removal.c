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
#include "gsm-build.h"
#include "mbs-aoi.h"
#include "mbs-ctxcons.h"
#include "mbs-ctxsubsc.h"
#include "mbs-indiv.h"
#include "mbs-join.h"
#include "mbs-nas.h"
#include "mbs-qosflow.h"
#include "mbs-removal.h"
#include "ngap-build.h"
#include "namf-build.h"
#include "sbi-path.h"

static void send_default(smf_sess_t *sess, smf_n1_n2_message_transfer_param_t *param)
{
    smf_namf_comm_send_n1_n2_message_transfer(sess, NULL, param);
}

static smf_mbs_removal_sender_f sender = send_default;

void smf_mbs_removal_set_sender(smf_mbs_removal_sender_f f)
{
    sender = f ? f : send_default;
}

/* a command the network starts: no PDU SESSION MODIFICATION REQUEST gave a PTI */
static ogs_pkbuf_t *build_network_command(smf_sess_t *sess, ogs_list_t *list)
{
    ogs_pkbuf_t *pkbuf;
    uint8_t pti = sess->pti;

    sess->pti = OGS_NAS_PROCEDURE_TRANSACTION_IDENTITY_UNASSIGNED;
    pkbuf = gsm_build_pdu_session_modification_command_mbs(sess, list);
    sess->pti = pti;
    return pkbuf;
}

ogs_pkbuf_t *smf_mbs_removal_build_command(smf_sess_t *sess, const ogs_tmgi_t *tmgi, uint8_t rejection_cause)
{
    smf_mbs_nas_session_info_t info;
    ogs_list_t list;

    ogs_assert(sess);

    if (!tmgi || !tmgi->mbs_service_id)
        return NULL;

    memset(&info, 0, sizeof(info));
    info.recognized = true;
    info.operation = SMF_MBS_NAS_OPERATION_LEAVE;
    info.mbs_sess_found = true;
    info.tmgi = *tmgi;
    info.rejection_cause = rejection_cause;

    /* The UE that is removed for another reason than the release of the session (it is outside the area, say) is given the MBS service area
     * that the session has now, unless the areas of the session are given by the service announcement (a location dependent session).
     * Basis: 3GPP TS 24.501 V19.9.0, clause 6.3.2.2. */
    if (rejection_cause != SMF_MBS_NAS_CAUSE_SESSION_RELEASED) {
        smf_mbs_sess_t *mbs_sess = smf_mbs_sess_find_by_tmgi((ogs_tmgi_t *)tmgi);

        if (mbs_sess && !mbs_sess->location_dependent)
            info.service_area = mbs_sess->mbs_service_area;
    }

    ogs_list_init(&list);
    ogs_list_add(&list, &info.lnode);

    return build_network_command(sess, &list);
}

/* The PDU session \p sess_id is sent the command that gives the UE the updated area. A PDU session that is gone is not told, nor is one
 * when the area cannot be given (none, or one that does not fit). Nothing of N2 goes with it: the NG-RAN node needs no information of the
 * MBS service area of a session of another MB-SMF that the UE joined. Basis: 3GPP TS 24.501 V19.9.0, clause 6.3.2.2. */
static bool send_service_area(ogs_pool_id_t sess_id, const ogs_tmgi_t *tmgi, const ogs_mbs_service_area_t *area)
{
    smf_sess_t *sess = smf_sess_find_by_id(sess_id);
    smf_n1_n2_message_transfer_param_t param;

    if (!sess)
        return false;

    memset(&param, 0, sizeof(param));
    param.state = SMF_MBS_SERVICE_AREA_UPDATE;
    param.n1smbuf = gsm_build_pdu_session_modification_command_mbs_area_update(sess, tmgi, area);
    if (!param.n1smbuf)
        return false;
    sender(sess, &param);
    return true;
}

int smf_mbs_removal_tell_context_service_area_updated(smf_mbs_ctx_cons_t *cons, const ogs_mbs_service_area_t *area)
{
    smf_mbs_cons_join_t *join = NULL;
    int told = 0;

    ogs_assert(cons);

    ogs_list_for_each(&cons->join_list, join)
        if (send_service_area(join->sess_id, &cons->tmgi, area))
            told++;
    return told;
}

static bool release_flows(smf_sess_t *sess, bool ngran)
{
    smf_n1_n2_message_transfer_param_t param;
    ogs_list_t list;

    ogs_assert(sess);

    if (!smf_mbs_assoc_flows_count(sess, SMF_MBS_ASSOC_FLOW_TO_DELETE))
        return false;

    /* The UE is told in a separate PDU SESSION MODIFICATION COMMAND that has the Authorized QoS flow descriptions with the delete operation and
     * no Received MBS container (the join stands); when the NG-RAN node did not set the flows up no N2 SM information goes with it, when it
     * has them it gets the one that releases them. Basis: 3GPP TS 23.502 V19.10.0, clause 4.3.3.2. */
    ogs_list_init(&list);
    memset(&param, 0, sizeof(param));
    param.state = SMF_MBS_QOS_FLOW_RELEASE;
    param.n1smbuf = build_network_command(sess, &list);
    if (param.n1smbuf && ngran)
        param.n2smbuf = ngap_build_pdu_session_resource_modify_request_transfer_mbs_qos(sess, &list);
    if (param.n1smbuf)
        sender(sess, &param);
    smf_mbs_assoc_flows_confirm(sess);
    return param.n1smbuf != NULL;
}

/* The QoS flows dedicated for multicast of the PDU session that are to be created, modified or deleted are told to the UE in a command of its own,
 * and to the NG-RAN node when the user plane of the PDU session is activated (a PDU session without one is given the flows as they are when it
 * is). Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.6. */
static bool tell_flows_updated(smf_sess_t *sess)
{
    smf_n1_n2_message_transfer_param_t param;
    ogs_list_t list;

    ogs_assert(sess);

    if (!smf_mbs_assoc_flows_count(sess, SMF_MBS_ASSOC_FLOW_TO_CREATE) && !smf_mbs_assoc_flows_count(sess, SMF_MBS_ASSOC_FLOW_TO_MODIFY) &&
            !smf_mbs_assoc_flows_count(sess, SMF_MBS_ASSOC_FLOW_TO_DELETE))
        return false;

    ogs_list_init(&list);
    memset(&param, 0, sizeof(param));
    param.state = SMF_MBS_QOS_FLOW_UPDATE;
    param.n1smbuf = build_network_command(sess, &list);
    if (!param.n1smbuf) {
        smf_mbs_assoc_flows_confirm(sess);
        return false;
    }
    if (sess->up_cnx_state == OpenAPI_up_cnx_state_ACTIVATED)
        param.n2smbuf = ngap_build_pdu_session_resource_modify_request_transfer_mbs_qos(sess, &list);
    sender(sess, &param);
    smf_mbs_assoc_flows_confirm(sess);
    return true;
}

bool smf_mbs_removal_tell_flows_changed(smf_sess_t *sess)
{
    return tell_flows_updated(sess);
}

int smf_mbs_removal_tell_qos_updated(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_join_t *join = NULL;
    int told = 0;

    ogs_assert(mbs_sess);

    if (!mbs_sess->tmgi)
        return 0;
    ogs_list_for_each(&mbs_sess->joined_sess_list, join) {
        smf_sess_t *sess = smf_sess_find_by_id(join->sess_id);

        if (!sess || !smf_mbs_assoc_flows_update(sess, mbs_sess->tmgi, &mbs_sess->mbs_qos_flow_list))
            continue;
        if (tell_flows_updated(sess))
            told++;
        smf_mbs_indiv_qos_changed(sess, mbs_sess);
    }
    return told;
}

int smf_mbs_removal_tell_context_qos_updated(smf_mbs_ctx_cons_t *cons)
{
    smf_mbs_cons_join_t *join = NULL;
    smf_mbs_sess_t *stand_in = NULL;
    int told = 0;

    ogs_assert(cons);

    ogs_list_for_each(&cons->join_list, join) {
        smf_sess_t *sess = smf_sess_find_by_id(join->sess_id);

        /* the stand-in session that the PDU session joined: that of its area, for a location dependent session */
        stand_in = smf_mbs_ctx_cons_joined_stand_in(cons, join->sess_id);

        if (!sess || !smf_mbs_assoc_flows_update_cons(sess, &cons->tmgi, &cons->flow_list))
            continue;
        if (tell_flows_updated(sess))
            told++;
        if (stand_in)
            smf_mbs_indiv_qos_changed(sess, stand_in);
    }
    return told;
}

bool smf_mbs_removal_release_flows(smf_sess_t *sess)
{
    return release_flows(sess, false);
}

bool smf_mbs_removal_release_flows_at_ngran(smf_sess_t *sess)
{
    return release_flows(sess, true);
}

/* A UE that is to be told when the user plane of its PDU session is next activated */
typedef struct pending_s {
    ogs_lnode_t lnode;
    ogs_pool_id_t sess_id;
    ogs_tmgi_t tmgi;
    uint8_t cause;
} pending_t;

static ogs_list_t pending_list;

static void pending_free(pending_t *pending)
{
    ogs_list_remove(&pending_list, pending);
    if (pending->tmgi.mbs_service_id)
        ogs_free(pending->tmgi.mbs_service_id);
    ogs_free(pending);
}

static void pending_add(ogs_pool_id_t sess_id, const ogs_tmgi_t *tmgi, uint8_t cause)
{
    pending_t *pending = NULL;

    if (!tmgi || !tmgi->mbs_service_id)
        return;
    ogs_list_for_each(&pending_list, pending)
        if (pending->sess_id == sess_id && ogs_strcasecmp(pending->tmgi.mbs_service_id, tmgi->mbs_service_id) == 0 &&
                memcmp(&pending->tmgi.plmn_id, &tmgi->plmn_id, OGS_PLMN_ID_LEN) == 0)
            return;
    pending = ogs_calloc(1, sizeof(*pending));
    ogs_assert(pending);
    pending->sess_id = sess_id;
    pending->tmgi.plmn_id = tmgi->plmn_id;
    pending->tmgi.mbs_service_id = ogs_strdup(tmgi->mbs_service_id);
    ogs_assert(pending->tmgi.mbs_service_id);
    pending->cause = cause;
    ogs_list_add(&pending_list, pending);
}

/* The N2 SM information that releases the QoS flows dedicated for multicast of the PDU session that are to be deleted, with the release of the
 * MBS session for the PDU session. Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.2.3. */
static ogs_pkbuf_t *build_n2(smf_sess_t *sess, const ogs_tmgi_t *tmgi)
{
    smf_mbs_nas_session_info_t info;
    ogs_list_t list;

    memset(&info, 0, sizeof(info));
    info.recognized = true;
    info.operation = SMF_MBS_NAS_OPERATION_LEAVE;
    info.mbs_sess_found = true;
    info.accepted = true;
    info.tmgi = *tmgi;

    ogs_list_init(&list);
    ogs_list_add(&list, &info.lnode);
    return ngap_build_pdu_session_resource_modify_request_transfer_mbs_qos(sess, &list);
}

static bool send_command(smf_sess_t *sess, const ogs_tmgi_t *tmgi, uint8_t cause)
{
    smf_n1_n2_message_transfer_param_t param;

    if (!tmgi || !tmgi->mbs_service_id)
        return false;

    /* The QoS flows dedicated for multicast of the PDU session go with the UE's removal: the UE is told in the command, the NG-RAN node in the
     * N2 SM information. Basis: 3GPP TS 24.501 V19.9.0, clause 6.3.2.2. */
    smf_mbs_assoc_flows_leave(sess, tmgi);

    /* The NG-RAN node is told to remove the UE from the MBS session whether the PDU session has such flows or not.
     * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.2.3. */
    memset(&param, 0, sizeof(param));
    param.state = SMF_MBS_UE_REMOVAL;
    param.n1smbuf = smf_mbs_removal_build_command(sess, tmgi, cause);
    if (!param.n1smbuf)
        return false;
    param.n2smbuf = build_n2(sess, tmgi);
    sender(sess, &param);
    smf_mbs_assoc_flows_confirm(sess);
    return true;
}

/* The PDU session is told that it is removed from the multicast MBS session of \p tmgi because the session is released. A PDU session that
 * is gone is not told. One whose user plane is not activated is not sent a message to the AMF: the SMF marks that it is to be informed, and
 * informs it with a PDU session modification at the next user plane activation. Returns true when the PDU session is told now.
 * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.2.3; 3GPP TS 24.501 V19.9.0, clause 6.3.2.2. */
static bool tell_released(ogs_pool_id_t sess_id, const ogs_tmgi_t *tmgi)
{
    smf_sess_t *sess = smf_sess_find_by_id(sess_id);

    if (!sess)
        return false;

    /* The UE is removed from the session that is released, so the subscription at the AMF to its movement in or out of the MBS service
     * area(s) of the session ends, as when the UE is removed per the policy of the operator.
     * Basis: 3GPP TS 23.247 V19.3.0, clauses 7.2.4.2.6 and 7.2.4.3.5. */
    smf_mbs_aoi_left(sess, tmgi);

    if (sess->up_cnx_state == OpenAPI_up_cnx_state_DEACTIVATED) {
        pending_add(sess_id, tmgi, SMF_MBS_NAS_CAUSE_SESSION_RELEASED);
        return false;
    }

    return send_command(sess, tmgi, SMF_MBS_NAS_CAUSE_SESSION_RELEASED);
}

bool smf_mbs_removal_tell_ue_removed(smf_sess_t *sess, const ogs_tmgi_t *tmgi, uint8_t rejection_cause)
{
    ogs_assert(sess);

    if (!tmgi || !tmgi->mbs_service_id)
        return false;

    /* A UE whose user plane is not activated is not sent a message to the AMF: it is told at the next activation.
     * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.2.3. */
    if (sess->up_cnx_state == OpenAPI_up_cnx_state_DEACTIVATED) {
        pending_add(sess->id, tmgi, rejection_cause);
        return true;
    }

    return send_command(sess, tmgi, rejection_cause);
}

int smf_mbs_removal_tell_released(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_join_t *join = NULL;
    int told = 0;

    ogs_assert(mbs_sess);

    /* the UEs are removed with the release of the MBS session, which is that of its last part */
    if (!mbs_sess->tmgi || !smf_mbs_sess_is_last_part(mbs_sess))
        return 0;

    ogs_list_for_each(&mbs_sess->joined_sess_list, join)
        if (tell_released(join->sess_id, mbs_sess->tmgi))
            told++;
    return told;
}

int smf_mbs_removal_tell_context_released(smf_mbs_ctx_cons_t *cons)
{
    smf_mbs_cons_join_t *join = NULL;
    int told = 0;

    ogs_assert(cons);

    ogs_list_for_each(&cons->join_list, join)
        if (tell_released(join->sess_id, &cons->tmgi))
            told++;
    return told;
}

int smf_mbs_removal_up_activated(smf_sess_t *sess)
{
    pending_t *pending = NULL, *next = NULL;
    int told = 0;

    ogs_assert(sess);

    ogs_list_for_each_safe(&pending_list, next, pending) {
        if (pending->sess_id != sess->id)
            continue;
        if (send_command(sess, &pending->tmgi, pending->cause))
            told++;
        pending_free(pending);
    }
    return told;
}

void smf_mbs_removal_forget(ogs_pool_id_t sess_id)
{
    pending_t *pending = NULL, *next = NULL;

    ogs_list_for_each_safe(&pending_list, next, pending)
        if (pending->sess_id == sess_id)
            pending_free(pending);
}

void smf_mbs_removal_final(void)
{
    pending_t *pending = NULL, *next = NULL;

    ogs_list_for_each_safe(&pending_list, next, pending)
        pending_free(pending);
}
