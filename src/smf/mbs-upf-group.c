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


#include "mbs-upf-group.h"
#include "mbs-activity.h"
#include "mbs-chf.h"
#include "mbs-context-update.h"
#include "mbs-individual.h"
#include "mbs-n3mb.h"
#include "mbs-pcf.h"
#include "mbs-restore.h"
#include "mbs-sbi.h"
#include "mbs-subsc.h"
#include "mbs-subsc-context.h"
#include "mbs-upf.h"
#include "n4mb-handler.h"
#include "nmbsmf-handler.h"
#include "pfcp-path.h"
#include "sbi-path.h"

/* === The N4mb sessions === */

bool smf_mbs_upf_is_pending(const smf_mbs_upf_t *upf)
{
    ogs_assert(upf);

    return upf->establishing || upf->restoring || upf->relocating;
}

bool smf_mbs_upf_is_ready(const smf_mbs_upf_t *upf)
{
    ogs_assert(upf);

    return upf->upf_n4mb_seid && !smf_mbs_upf_is_pending(upf) && !upf->deleting;
}

bool smf_mbs_sess_upfs_are_ready(const smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_upf_t *upf = NULL;

    ogs_assert(mbs_sess);

    ogs_list_for_each(&mbs_sess->upf_list, upf)
        if (!upf->deleting && !smf_mbs_upf_is_ready(upf))
            return false;
    return true;
}

bool smf_mbs_sess_upfs_are_pending(const smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_upf_t *upf = NULL;

    ogs_assert(mbs_sess);

    ogs_list_for_each(&mbs_sess->upf_list, upf)
        if (!upf->deleting && smf_mbs_upf_is_pending(upf))
            return true;
    return false;
}

smf_mbs_upf_t *smf_mbs_sess_upf_of_node(const smf_mbs_sess_t *mbs_sess, const ogs_pfcp_node_t *node)
{
    smf_mbs_upf_t *upf = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(node);

    ogs_list_for_each(&mbs_sess->upf_list, upf)
        if (upf->pfcp_node == node && !upf->deleting)
            return upf;
    return NULL;
}

void smf_mbs_sess_establish_upfs(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream)
{
    smf_mbs_upf_t *upf = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(stream);

    smf_mbs_sess_part_added(mbs_sess);
    ogs_list_for_each(&mbs_sess->upf_list, upf) {
        upf->establishing = true;
        if (smf_5gc_pfcp_n4mb_send_session_establishment_request(upf, 0, stream) != OGS_OK) {
            /* the MBS session may be gone after this */
            smf_n4mb_handle_session_establishment_failure(upf, stream);
            return;
        }
    }
}

int smf_mbs_sess_modify_upfs(smf_mbs_sess_t *mbs_sess, const smf_n4mb_modification_t *mod)
{
    smf_mbs_upf_t *upf = NULL;
    int failures = 0;

    ogs_assert(mbs_sess);
    ogs_assert(mod);

    ogs_list_for_each(&mbs_sess->upf_list, upf)
        if (!upf->deleting && !smf_mbs_upf_is_pending(upf) &&
                smf_5gc_pfcp_n4mb_send_session_modification_request(upf, mod) != OGS_OK)
            failures++;
    return failures;
}

void smf_mbs_sess_send_apply_actions(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_upf_t *upf = NULL;

    ogs_assert(mbs_sess);

    ogs_list_for_each(&mbs_sess->upf_list, upf)
        if (!upf->deleting && !smf_mbs_upf_is_pending(upf))
            smf_mbs_sess_send_apply_action(upf);
}

bool smf_mbs_sess_delete_upfs(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_upf_t *upf = NULL;
    bool waiting = false;

    ogs_assert(mbs_sess);

    if (mbs_sess->upf_patch_json)
        smf_nmbsmf_mbs_session_patch_resume(mbs_sess, false);
    ogs_list_for_each(&mbs_sess->upf_list, upf) {
        /* without the UP F-SEID it cannot be deleted: the answer to the establishment goes on with the release */
        if (!upf->deleting && !smf_mbs_upf_is_pending(upf) && upf->pfcp_node && upf->upf_n4mb_seid)
            upf->deleting = smf_5gc_pfcp_n4mb_send_session_deletion_request(upf) == OGS_OK;
        if (upf->deleting || smf_mbs_upf_is_pending(upf))
            waiting = true;
    }
    return waiting;
}

void smf_mbs_upf_deleted(smf_mbs_upf_t *upf)
{
    smf_mbs_sess_t *mbs_sess = NULL;

    ogs_assert(upf);
    mbs_sess = upf->mbs_sess;

    if (!mbs_sess->release_triggered) {
        /* the MBS session goes on with the others */
        smf_mbs_upf_remove(upf);
        return;
    }
    upf->deleting = false;
    upf->upf_n4mb_seid = 0;
    /* a release that waits for the PCF deletes the N4mb sessions when the PCF has answered */
    if (!mbs_sess->pcf_pending)
        smf_nmbsmf_mbs_session_release_n4mb(mbs_sess);
}

/* === A new MBS service area === */

static int num_of_live(const smf_mbs_sess_t *mbs_sess, const smf_mbs_upf_t *but, ogs_pfcp_node_t **nodes);
static smf_mbs_upf_t *add_upf(smf_mbs_sess_t *mbs_sess, ogs_pfcp_node_t *node);
static bool upfs_changed(smf_mbs_sess_t *mbs_sess, const smf_mbs_upf_t *first, smf_mbs_upf_t *const *dropped, int num_of_dropped,
        bool added, bool ingress_changed, bool tell_broadcast);

int smf_mbs_sess_add_upfs(smf_mbs_sess_t *mbs_sess, const ogs_mbs_service_area_t *area)
{
    ogs_pfcp_node_t *kept[SMF_MBS_MAX_NUM_OF_UPF], *nodes[SMF_MBS_MAX_NUM_OF_UPF];
    smf_mbs_upf_t *upf = NULL;
    int i, num;

    ogs_assert(mbs_sess);

    num = smf_mbs_select_upfs(mbs_sess, area, kept, num_of_live(mbs_sess, NULL, kept), NULL, nodes);
    for (i = 0; i < num; i++) {
        upf = add_upf(mbs_sess, nodes[i]);
        if (!upf) {
            smf_mbs_sess_drop_added_upfs(mbs_sess);
            return -1;
        }
    }
    return num;
}

static smf_mbs_upf_t *add_upf(smf_mbs_sess_t *mbs_sess, ogs_pfcp_node_t *node)
{
    smf_mbs_upf_t *upf = smf_mbs_upf_add(mbs_sess);

    smf_mbs_upf_set_node(upf, node);
    upf->added = true;
    upf->usage_total_volume = mbs_sess->usage_total_volume;
    upf->usage_downlink_volume = mbs_sess->usage_downlink_volume;
    if (smf_5gc_pfcp_n4mb_send_session_establishment_request(upf, 0, NULL) != OGS_OK) {
        smf_mbs_upf_remove(upf);
        return NULL;
    }
    upf->establishing = true;
    return upf;
}

void smf_mbs_upf_added(smf_mbs_upf_t *upf, bool accepted)
{
    smf_mbs_sess_t *mbs_sess = NULL;
    smf_mbs_upf_t *other = NULL;

    ogs_assert(upf);
    mbs_sess = upf->mbs_sess;

    if (mbs_sess->release_triggered) {
        upf->deleting = false;
        if (!mbs_sess->pcf_pending)
            smf_nmbsmf_mbs_session_release_n4mb(mbs_sess);
        return;
    }
    if (upf->deleting) {
        /* another MB-UPF refused the MBS session, or the Update was given up */
        smf_mbs_upf_delete(upf);
        return;
    }
    if (!mbs_sess->upf_patch_json) {
        /* it takes a part of the area of one that failed */
        if (accepted) {
            smf_mbs_sess_serve_area(mbs_sess, true);
            smf_mbs_pcf_report_failures(mbs_sess);
        } else {
            smf_mbs_upf_delete(upf);
            smf_mbs_sess_release_lost(mbs_sess);
        }
        return;
    }
    if (accepted) {
        ogs_list_for_each(&mbs_sess->upf_list, other)
            if (other->added && other->establishing)
                return;
    }
    smf_nmbsmf_mbs_session_patch_resume(mbs_sess, accepted);
}

void smf_mbs_sess_drop_added_upfs(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_upf_t *upf = NULL, *next = NULL;

    ogs_assert(mbs_sess);

    ogs_list_for_each_safe(&mbs_sess->upf_list, next, upf)
        if (upf->added && !upf->deleting)
            smf_mbs_upf_delete(upf);
}

void smf_mbs_upf_delete(smf_mbs_upf_t *upf)
{
    ogs_assert(upf);

    upf->deleting = true;
    smf_mbs_sess_set_first_upf(upf->mbs_sess);
    if (smf_mbs_upf_is_pending(upf))
        return;     /* the answer has the UP F-SEID to delete it with */
    if (!upf->upf_n4mb_seid || smf_5gc_pfcp_n4mb_send_session_deletion_request(upf) != OGS_OK)
        smf_mbs_upf_remove(upf);
}

/* [Implementation-defined] Jaime (UPV): an MB-UPF whose TAIs of the MBS service area the others serve too leaves the MBS session,
 * the one that serves the fewest first: no clause tells which MB-UPFs a changed area keeps. */
static smf_mbs_upf_t *not_needed(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_upf_t *upf = NULL, *selected = NULL;
    int fewest = 0;

    ogs_list_for_each(&mbs_sess->upf_list, upf) {
        ogs_pfcp_node_t *others[SMF_MBS_MAX_NUM_OF_UPF];
        int num = num_of_live(mbs_sess, upf, others), n;

        if (upf->deleting || !num || smf_mbs_upf_num_of_own_tais(mbs_sess, upf->pfcp_node, others, num))
            continue;
        n = smf_mbs_upf_num_of_own_tais(mbs_sess, upf->pfcp_node, NULL, 0);
        if (!selected || n <= fewest) {
            selected = upf;
            fewest = n;
        }
    }
    return selected;
}

bool smf_mbs_sess_serve_area(smf_mbs_sess_t *mbs_sess, bool tell_broadcast)
{
    smf_mbs_upf_t *upf = NULL, *next = NULL, *first = NULL;
    smf_mbs_upf_t *dropped[SMF_MBS_MAX_NUM_OF_UPF];
    bool added = false, ingress_changed = false;
    int num = 0;

    ogs_assert(mbs_sess);

    first = mbs_sess->upf;
    ogs_list_for_each_safe(&mbs_sess->upf_list, next, upf) {
        if (upf->added && !upf->establishing && !upf->deleting) {
            upf->added = false;
            added = true;
            ingress_changed |= upf->ingress_tun_addr != NULL;
        }
    }
    while (num < SMF_MBS_MAX_NUM_OF_UPF && (upf = not_needed(mbs_sess))) {
        /* no AMF and no tunnel is given to it any more */
        upf->deleting = true;
        smf_mbs_sess_set_first_upf(mbs_sess);
        ingress_changed |= upf->ingress_tun_addr != NULL;
        dropped[num++] = upf;
    }
    return upfs_changed(mbs_sess, first, dropped, num, added, ingress_changed, tell_broadcast);
}

int smf_mbs_upf_replace(smf_mbs_upf_t *upf)
{
    ogs_pfcp_node_t *others[SMF_MBS_MAX_NUM_OF_UPF], *nodes[SMF_MBS_MAX_NUM_OF_UPF];
    smf_mbs_sess_t *mbs_sess = NULL;
    smf_mbs_upf_t *first = NULL;
    int i, num;

    ogs_assert(upf);
    mbs_sess = upf->mbs_sess;

    num = smf_mbs_select_upfs(mbs_sess, mbs_sess->mbs_service_area, others, num_of_live(mbs_sess, upf, others), upf->pfcp_node,
            nodes);
    if (num < 0)
        return OGS_RETRY;
    if (!num) {
        /* the others serve all of the area: nothing is asked of the one that failed */
        ogs_info("MBS Session mbsSessionRef[%s]: its other MB-UPFs serve it without the one that failed", mbs_sess->mbs_session_ref);
        first = mbs_sess->upf;
        upf->restoring = upf->relocating = false;
        upf->upf_n4mb_seid = 0;
        upf->deleting = true;
        smf_mbs_sess_set_first_upf(mbs_sess);
        upfs_changed(mbs_sess, first, &upf, 1, false, upf->ingress_tun_addr != NULL, true);
        return OGS_OK;
    }
    if (smf_mbs_sess_relocate_n4mb(upf, nodes[0]) != OGS_OK)
        return OGS_ERROR;
    for (i = 1; i < num; i++)
        if (!add_upf(mbs_sess, nodes[i]))
            return OGS_ERROR;
    return OGS_OK;
}

/* The MBS session has more MB-UPFs, or goes on without the \p dropped ones. Returns whether an AMF has another one. */
static bool upfs_changed(smf_mbs_sess_t *mbs_sess, const smf_mbs_upf_t *first, smf_mbs_upf_t *const *dropped, int num_of_dropped,
        bool added, bool ingress_changed, bool tell_broadcast)
{
    bool changed = smf_mbs_sess_assign_upfs(mbs_sess, tell_broadcast);
    int i;

    if (first != mbs_sess->upf)
        smf_mbs_sess_first_upf_changed(mbs_sess);
    for (i = 0; i < num_of_dropped; i++) {
        /* TS 32.279 V19.0.0 table 5.2.1.2-1: "Connection released with UPF" */
        smf_mbs_chf_session_event(mbs_sess, SMF_MBS_CHF_TRIGGER_UPF_RELEASED);
        smf_mbs_upf_delete(dropped[i]);
    }
    if (ingress_changed)
        smf_mbs_sess_report_ingress_tunnel_change(mbs_sess);
    if (added)
        smf_mbs_sess_discover_amfs(mbs_sess);
    return changed;
}

/* The MB-UPFs that serve the MBS session, but for \p but */
static int num_of_live(const smf_mbs_sess_t *mbs_sess, const smf_mbs_upf_t *but, ogs_pfcp_node_t **nodes)
{
    smf_mbs_upf_t *upf = NULL;
    int num = 0;

    ogs_list_for_each(&mbs_sess->upf_list, upf)
        if (upf != but && !upf->deleting && num < SMF_MBS_MAX_NUM_OF_UPF)
            nodes[num++] = upf->pfcp_node;
    return num;
}

void smf_mbs_sess_first_upf_changed(smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    /* TS 23.527 V19.5.0 clause 8.2.3: "the MB-SMF shall update the SMF handling the multicast MBS session, or location
     * dependent component of the MBS session, about the new N19mb LL SSM address and C-TEID by sending an
     * Nmbsmf_MBSSession_ContextStatusNotify request" */
    smf_mbs_context_report(mbs_sess, SMF_MBS_CONTEXT_EVENT(MULT_TRANS_ADD_CHANGE), NULL);
    /* those of the PDU sessions of this SMF: "the SMF shall update the UPF terminating the N19mb tunnel about the
     * new LL SSM address and C-TEID" (the same clause) */
    smf_mbs_individual_multicast_changed(mbs_sess);
}

/* === The AMFs and the NG-RAN nodes of each one === */

static smf_mbs_upf_t *select_for_amf(const smf_mbs_sess_t *mbs_sess, const char *amf_instance_id, smf_mbs_upf_t *current);

smf_mbs_upf_t *smf_mbs_sess_upf_of_amf(const smf_mbs_sess_t *mbs_sess, const char *amf_instance_id)
{
    smf_mbs_amf_t *amf = NULL;
    smf_mbs_shared_node_t *node = NULL;

    ogs_assert(mbs_sess);

    if (amf_instance_id) {
        ogs_list_for_each(&mbs_sess->amf_list, amf)
            if (amf->nf_instance_id && strcmp(amf->nf_instance_id, amf_instance_id) == 0)
                return amf->upf;
        ogs_list_for_each(&mbs_sess->shared_node_list, node)
            if (strcmp(node->amf_instance_id, amf_instance_id) == 0)
                return node->upf;
    }
    return select_for_amf(mbs_sess, amf_instance_id, NULL);
}

/* [Implementation-defined] Jaime (UPV): TS 29.571 V19.8.0 clause 5.9.4.6 NOTE 2 has the area of an MB-UPF larger than that of
 * an AMF (set), which gets only one N2 information: when no MB-UPF serves all the TAIs that an AMF has in the MBS service area,
 * its NG-RAN nodes get the one that serves the most of them. */
static smf_mbs_upf_t *select_for_amf(const smf_mbs_sess_t *mbs_sess, const char *amf_instance_id, smf_mbs_upf_t *current)
{
    ogs_sbi_nf_instance_t *amf = NULL;
    smf_mbs_upf_t *upf = NULL, *best = NULL;
    int most = 0;

    if (ogs_list_count(&mbs_sess->upf_list) > 1 && amf_instance_id)
        amf = ogs_sbi_nf_instance_find((char *)amf_instance_id);
    if (current && current->deleting)
        current = NULL;
    if (!amf)
        return current ? current : mbs_sess->upf;

    ogs_list_for_each(&mbs_sess->upf_list, upf) {
        int n = 0;

        if (upf->deleting || upf->establishing || upf->added)
            continue;
        n = smf_mbs_upf_num_of_tais(mbs_sess, upf->pfcp_node, amf);
        if (n > most || (n && n == most && upf == current)) {
            most = n;
            best = upf;
        }
    }
    if (most < smf_mbs_upf_num_of_tais(mbs_sess, NULL, amf))
        ogs_error("MBS session mbsSessionRef[%s]: the AMF instance [%s] serves TAIs of several MB-UPFs, and gets the one that "
                "serves [%d] of them", mbs_sess->mbs_session_ref, amf_instance_id, most);
    if (best)
        return best;
    return current ? current : mbs_sess->upf;
}

smf_mbs_upf_t *smf_mbs_sess_upf_of_ran(const smf_mbs_sess_t *mbs_sess, const char *ran_id)
{
    smf_mbs_shared_node_t *node = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(ran_id);

    ogs_list_for_each(&mbs_sess->shared_node_list, node)
        if (strcmp(node->ran_id, ran_id) == 0)
            return node->upf;
    return mbs_sess->upf;
}

static bool assign_broadcast_amfs(smf_mbs_sess_t *mbs_sess, bool tell);
static void tell_broadcast_amf(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf, bool service_area, bool n2_info_changed);
static bool assign_multicast_amfs(smf_mbs_sess_t *mbs_sess);
static void assign_tunnels(smf_mbs_sess_t *mbs_sess);

bool smf_mbs_sess_assign_upfs(smf_mbs_sess_t *mbs_sess, bool tell_broadcast)
{
    bool changed = false;

    ogs_assert(mbs_sess);

    changed = assign_broadcast_amfs(mbs_sess, tell_broadcast);
    changed |= assign_multicast_amfs(mbs_sess);
    assign_tunnels(mbs_sess);
    return changed;
}

static bool assign_broadcast_amfs(smf_mbs_sess_t *mbs_sess, bool tell)
{
    smf_mbs_amf_t *amf = NULL;
    bool changed = false;

    ogs_list_for_each(&mbs_sess->amf_list, amf) {
        smf_mbs_upf_t *upf = select_for_amf(mbs_sess, amf->nf_instance_id, amf->upf);

        if (upf == amf->upf)
            continue;
        amf->upf = upf;
        changed = true;
        if (amf->leaving)
            continue;
        if (!amf->mbs_context_ref) {
            amf->n2_info_changed = true;
            continue;
        }
        if (!tell)
            continue;
        tell_broadcast_amf(mbs_sess, amf, false, true);
    }
    return changed;
}

static void tell_broadcast_amf(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf, bool service_area, bool n2_info_changed)
{
    smf_namf_context_update_param_t param;

    memset(&param, 0, sizeof(param));
    param.amf = amf;
    param.service_area = service_area;
    param.n2_info_changed = n2_info_changed;
    if (smf_sbi_send_mbs_broadcast_context_update(mbs_sess, &param) != OGS_OK)
        ogs_error("Failed to send MBS Broadcast ContextUpdate for mbsContextRef[%s]", amf->mbs_context_ref);
}

static bool assign_multicast_amfs(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_shared_node_t *node = NULL, *other = NULL;
    bool changed = false;

    ogs_list_for_each(&mbs_sess->shared_node_list, node) {
        smf_mbs_upf_t *upf = select_for_amf(mbs_sess, node->amf_instance_id, node->upf);

        if (upf == node->upf)
            continue;
        /* every NG-RAN node of the AMF, so that it is told once */
        ogs_list_for_each(&mbs_sess->shared_node_list, other)
            if (strcmp(other->amf_instance_id, node->amf_instance_id) == 0)
                other->upf = upf;
        changed = true;
        smf_sbi_send_mbs_multicast_tunnel_update(mbs_sess, node->amf_instance_id);
    }
    return changed;
}

static void assign_tunnels(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_dl_tunnel_t *tunnel = NULL, *next = NULL;
    smf_mbs_tunnel_changes_t changes;

    memset(&changes, 0, sizeof(changes));
    ogs_list_for_each_safe(&mbs_sess->dl_tunnel_list, next, tunnel) {
        smf_mbs_amf_t *amf = tunnel->amf_id ? smf_mbs_sess_amf_find(mbs_sess, tunnel->amf_id) : NULL;
        smf_mbs_upf_t *upf = tunnel->n19mb ? mbs_sess->upf : amf ? amf->upf :
            smf_mbs_sess_upf_of_ran(mbs_sess, tunnel->ran_id);

        /* its NG-RAN node may have the MBS session still, and gives the tunnel again to the AMF that comes next */
        if (upf == tunnel->upf || (tunnel->amf_id && !amf && tunnel->upf && !tunnel->upf->deleting))
            continue;
        if (changes.count + 2 > SMF_MBS_MAX_TUNNEL_CHANGES) {
            smf_mbs_sess_send_tunnel_changes(mbs_sess, &changes);
            changes.count = 0;
        }
        smf_mbs_sess_move_tunnel(mbs_sess, tunnel, &changes);
    }
    if (changes.count)
        smf_mbs_sess_send_tunnel_changes(mbs_sess, &changes);
}

void smf_mbs_upf_tell_amfs(smf_mbs_upf_t *upf)
{
    smf_mbs_sess_t *mbs_sess = NULL;
    smf_mbs_amf_t *amf = NULL;
    const char *ids[SMF_MBS_MAX_SHARED_AMFS];
    int i, num;

    ogs_assert(upf);
    mbs_sess = upf->mbs_sess;

    ogs_list_for_each(&mbs_sess->amf_list, amf)
        if (amf->upf == upf && amf->mbs_context_ref && !amf->leaving)
            tell_broadcast_amf(mbs_sess, amf, false, true);
    num = ogs_min(smf_mbs_sess_shared_amf_instances(mbs_sess, ids, OGS_ARRAY_SIZE(ids)), (int)OGS_ARRAY_SIZE(ids));
    for (i = 0; i < num; i++)
        if (smf_mbs_sess_upf_of_amf(mbs_sess, ids[i]) == upf)
            smf_sbi_send_mbs_multicast_tunnel_update(mbs_sess, ids[i]);
}

void smf_mbs_sess_amf_known(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf)
{
    smf_mbs_upf_t *upf = NULL;
    bool area_changed = false, n2_info_changed = false;

    ogs_assert(mbs_sess);
    ogs_assert(amf);

    if (amf->mbs_context_ref) {
        area_changed = amf->area_changed;
        n2_info_changed = amf->n2_info_changed;
        amf->area_changed = amf->n2_info_changed = false;
    }
    upf = amf->upf;
    smf_mbs_sess_assign_upfs(mbs_sess, true);
    if (amf->upf != upf)
        n2_info_changed = false;        /* told with the MB-UPF */
    if (area_changed || n2_info_changed)
        tell_broadcast_amf(mbs_sess, amf, area_changed, n2_info_changed);
}

/* === The AMFs of a multicast MBS session === */

static void amfs_discovered(uint32_t key, ogs_sbi_message_t *message, const char *location);

void smf_mbs_sess_discover_amfs(smf_mbs_sess_t *mbs_sess)
{
    ogs_sbi_discovery_option_t *option = NULL;

    ogs_assert(mbs_sess);

    if (ogs_list_count(&mbs_sess->upf_list) < 2 || strcmp(mbs_sess->service_type, "MULTICAST"))
        return;
    option = ogs_sbi_discovery_option_new();
    ogs_assert(option);
    ogs_sbi_discovery_option_add_service_names(option, OpenAPI_service_name_namf_mbs_comm);
    if (!smf_mbs_sbi_discover(OpenAPI_nf_type_AMF, option, amfs_discovered, mbs_sess->id))
        ogs_error("MBS session mbsSessionRef[%s]: its AMFs cannot be discovered, and the first of its MB-UPFs serves those whose "
                "TAIs are not known", mbs_sess->mbs_session_ref);
}

static void amfs_discovered(uint32_t key, ogs_sbi_message_t *message, const char *location)
{
    smf_mbs_sess_t *mbs_sess = smf_mbs_sess_find_by_id(key);

    if (!message || !message->SearchResult)
        ogs_warn("The NRF gives no AMFs of the multicast MBS sessions");
    else if (mbs_sess && !mbs_sess->release_triggered)
        smf_mbs_sess_assign_upfs(mbs_sess, true);
}
