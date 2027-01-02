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

#include "mbs-legs.h"
#include "pfcp-path.h"
#include "mbs-chf.h"
#include "mbs-charging.h"
#include "mbs-restore.h"
#include "nmbsmf-handler.h"

/* The N4mb state of the session and of a leg: the fields that the leg has of the session's own */
#define LEG_SWAP(a, b, field) do { __typeof__((a)->field) t_ = (a)->field; (a)->field = (b)->field; (b)->field = t_; } while (0)

/*
 * Why: the FARs are the session's and every MB-UPF has them in its PFCP session, but each MB-UPF is told its own Apply Action: the DL
 * tunnels that the NG-RAN nodes of the AMFs of an MB-UPF give are the ones that MB-UPF forwards to, so a FAR is "MBSU" at that MB-UPF
 * alone, and "DROP" at another that has no tunnel yet. The FARs have the Apply Action of the MB-UPF in hand, and the other is in the leg.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 5.34.2.2.
 */
static void swap_apply_action(smf_mbs_sess_t *mbs_sess, smf_mbs_leg_t *leg)
{
    ogs_pfcp_far_t *far = ogs_list_first(&mbs_sess->pfcp.far_list);
    uint16_t other = leg->apply_action;

    if (!far)
        return;
    leg->apply_action = far->apply_action;
    ogs_list_for_each(&mbs_sess->pfcp.far_list, far)
        far->apply_action = other;
}

static void leg_swap(smf_mbs_sess_t *mbs_sess, smf_mbs_leg_t *leg)
{
    LEG_SWAP(mbs_sess, leg, pfcp_node);
    LEG_SWAP(mbs_sess, leg, smf_n4mb_seid_node);
    LEG_SWAP(mbs_sess, leg, smf_n4mb_seid);
    LEG_SWAP(mbs_sess, leg, upf_n4mb_seid);
    LEG_SWAP(mbs_sess, leg, c_teid);
    LEG_SWAP(mbs_sess, leg, upf_n3mb_addr);
    LEG_SWAP(mbs_sess, leg, upf_n3mb_addr6);
    LEG_SWAP(mbs_sess, leg, ll_ssm);
    LEG_SWAP(mbs_sess, leg, ingress_tun_addr_req);
    LEG_SWAP(mbs_sess, leg, ingress_tun_addr);
    LEG_SWAP(mbs_sess, leg, restoring);
    LEG_SWAP(mbs_sess, leg, relocating);
    LEG_SWAP(mbs_sess, leg, deferred_tunnel_changes);
    swap_apply_action(mbs_sess, leg);
}

void smf_mbs_sess_leg_enter(smf_mbs_sess_t *mbs_sess, smf_mbs_leg_t *leg)
{
    ogs_assert(mbs_sess);
    ogs_assert(leg);
    ogs_assert(!mbs_sess->leg);

    leg_swap(mbs_sess, leg);
    mbs_sess->leg = leg;
}

void smf_mbs_sess_leg_leave(smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);
    ogs_assert(mbs_sess->leg);

    leg_swap(mbs_sess, mbs_sess->leg);
    mbs_sess->leg = NULL;
}

static void tai_from_sbi(ogs_5gs_tai_t *tai, const ogs_tai_t *sbi_tai)
{
    memset(tai, 0, sizeof(*tai));
    tai->plmn_id = sbi_tai->plmn_id;
    if (sbi_tai->tac)
        tai->tac = ogs_uint24_from_string_hexadecimal(sbi_tai->tac);
}

/* The tracking areas of the part \p part are those of the leg */
static void leg_set_tai(smf_mbs_leg_t *leg, const smf_mbs_upf_part_t *part)
{
    int j;

    if (leg->tai)
        ogs_free(leg->tai);
    leg->tai = ogs_calloc(part->num_unit ? part->num_unit : 1, sizeof(*leg->tai));
    ogs_assert(leg->tai);
    for (j = 0; j < part->num_unit; j++)
        tai_from_sbi(&leg->tai[j], part->tai[j]);
    leg->num_tai = part->num_unit;
}

/* A leg for the MB-UPF of \p part, the last of the session's: the numbers of the others stay as they are */
static smf_mbs_leg_t *leg_make(smf_mbs_sess_t *mbs_sess, const smf_mbs_upf_part_t *part)
{
    smf_mbs_leg_t *leg = ogs_calloc(1, sizeof(*leg));
    ogs_sockaddr_t node_addr;

    ogs_assert(leg);
    leg->pfcp_node = part->node;
    leg_set_tai(leg, part);
    /* the FARs are in the state the Create FAR has them in, at every MB-UPF */
    leg->apply_action = ogs_list_first(&mbs_sess->pfcp.far_list) ?
            ((ogs_pfcp_far_t *)ogs_list_first(&mbs_sess->pfcp.far_list))->apply_action : OGS_PFCP_APPLY_ACTION_FSSM;
    leg->smf_n4mb_seid = smf_mbs_sess_seid_new(mbs_sess, &leg->smf_n4mb_seid_node, &leg->seid_key);

    /* the N3mb address of the MB-UPF until the answer to the establishment gives it, as for the session's own */
    node_addr = smf_pfcp_node_addr(leg->pfcp_node);
    if (node_addr.ogs_sa_family == AF_INET)
        ogs_assert(OGS_OK == ogs_copyaddrinfo(&leg->upf_n3mb_addr, &node_addr));
    else if (node_addr.ogs_sa_family == AF_INET6)
        ogs_assert(OGS_OK == ogs_copyaddrinfo(&leg->upf_n3mb_addr6, &node_addr));

    ogs_list_add(&mbs_sess->leg_list, leg);
    return leg;
}

int smf_mbs_sess_legs_setup(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_upf_part_t parts[SMF_MBS_MAX_UPF_PARTS];
    int num, uncovered = 0, i, made = 0;

    ogs_assert(mbs_sess);

    if (!ogs_list_empty(&mbs_sess->leg_list) || !mbs_sess->pfcp_node || !mbs_sess->mbs_service_area)
        return 0;

    /*
     * Why: an MB-UPF that serves a small part of the MBS service area leaves the rest of it to the MB-UPFs that the MB-SMF finds, which
     * each have an N4mb session, an ingress tunnel address and an N3mb tunnel of their own; the MB-UPF of the session is the first part.
     * Basis: 3GPP TS 29.571 V19.8.0, clause 5.9.4.6.
     */
    num = smf_mbs_sess_select_upf_cover(mbs_sess, parts, SMF_MBS_MAX_UPF_PARTS, &uncovered);
    for (i = 0; i < num; i++) {
        if (parts[i].node == mbs_sess->pfcp_node)
            continue;

        leg_make(mbs_sess, &parts[i]);
        made++;
    }
    smf_mbs_upf_parts_free(parts, num);

    if (made)
        ogs_info("MBS Session[%d]: %d MB-UPF(s) beside the one of the session serve the MBS service area", mbs_sess->index, made);

    return made;
}

static void leg_free(smf_mbs_leg_t *leg)
{
    if (leg->tai)
        ogs_free(leg->tai);
    if (leg->smf_n4mb_seid_node)
        smf_mbs_sess_seid_free(leg->smf_n4mb_seid_node, leg->seid_key);
    if (leg->upf_n3mb_addr)
        ogs_freeaddrinfo(leg->upf_n3mb_addr);
    if (leg->upf_n3mb_addr6)
        ogs_freeaddrinfo(leg->upf_n3mb_addr6);
    if (leg->ingress_tun_addr)
        ogs_freeaddrinfo(leg->ingress_tun_addr);
    ogs_free(leg);
}

void smf_mbs_sess_legs_final(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_leg_t *leg = NULL, *next = NULL;

    ogs_assert(mbs_sess);

    if (mbs_sess->leg)
        smf_mbs_sess_leg_leave(mbs_sess);

    ogs_list_for_each_safe(&mbs_sess->leg_list, next, leg) {
        ogs_list_remove(&mbs_sess->leg_list, leg);
        leg_free(leg);
    }
}

/* The leg of the MB-UPF \p node, NULL for none */
static smf_mbs_leg_t *leg_of_node(const smf_mbs_sess_t *mbs_sess, const ogs_pfcp_node_t *node)
{
    smf_mbs_leg_t *leg = NULL;

    ogs_list_for_each(&mbs_sess->leg_list, leg)
        if (leg->pfcp_node == node)
            return leg;
    return NULL;
}

/* Whether the tracking areas of the leg are not those of the part */
static bool leg_tai_differ(const smf_mbs_leg_t *leg, const smf_mbs_upf_part_t *part)
{
    int i, j;

    if (leg->num_tai != part->num_unit)
        return true;
    for (i = 0; i < part->num_unit; i++) {
        ogs_5gs_tai_t tai;
        bool found = false;

        tai_from_sbi(&tai, part->tai[i]);
        for (j = 0; j < leg->num_tai && !found; j++)
            found = memcmp(&leg->tai[j].plmn_id, &tai.plmn_id, OGS_PLMN_ID_LEN) == 0 && leg->tai[j].tac.v == tai.tac.v;
        if (!found)
            return true;
    }
    return false;
}

/* The N3mb DL tunnels that the MB-UPF number \p mb_upf sends to are forgotten: its N4mb session goes, and the NG-RAN nodes give their tunnel
 * again to the MB-UPF of their AMF (mbs-n3mb.c) */
static void leg_forget_tunnels(smf_mbs_sess_t *mbs_sess, int mb_upf)
{
    smf_mbs_dl_tunnel_t *tunnel = NULL, *next = NULL;

    ogs_list_for_each_safe(&mbs_sess->dl_tunnel_list, next, tunnel) {
        if (tunnel->mb_upf != mb_upf)
            continue;
        /* TS 32.279 V19.0.0 table 5.2.1.2-1: "Connection released with NG-RAN" */
        smf_mbs_chf_connection_event(mbs_sess, false, tunnel->ran_id, smf_mbs_sess_has_charging_urr(mbs_sess));
        smf_mbs_sess_dl_tunnel_remove(mbs_sess, tunnel);
    }
}

/* The leg goes from the session; the MB-UPFs after it are numbered one less, and so are the tunnels they send to */
static void leg_remove(smf_mbs_sess_t *mbs_sess, smf_mbs_leg_t *leg)
{
    smf_mbs_dl_tunnel_t *tunnel = NULL;
    int n;

    ogs_assert(!mbs_sess->leg);

    n = smf_mbs_sess_mb_upf_of_leg(mbs_sess, leg);
    ogs_assert(n > 0);
    leg_forget_tunnels(mbs_sess, n);
    ogs_list_for_each(&mbs_sess->dl_tunnel_list, tunnel)
        if (tunnel->mb_upf > n)
            tunnel->mb_upf--;
    ogs_list_remove(&mbs_sess->leg_list, leg);
    leg_free(leg);
}

/* The MB-UPF of the leg serves nothing of the MBS service area: its tunnels are forgotten, its N4mb session is deleted (the leg goes with the
 * answer), or the leg goes at once when the MB-UPF holds no session of it */
static void leg_release(smf_mbs_sess_t *mbs_sess, smf_mbs_leg_t *leg)
{
    leg_forget_tunnels(mbs_sess, smf_mbs_sess_mb_upf_of_leg(mbs_sess, leg));
    if (leg->tai)
        ogs_free(leg->tai);
    leg->tai = NULL;
    leg->num_tai = 0;
    leg->added = false;

    /*
     * Why: the PFCP session of the leg is being restored at its MB-UPF (or established in place of one that failed): the MB-UPF has not given
     * the UP F-SEID to delete it with, so the leg waits for the answer and then has it deleted (smf_mbs_sess_restoration_response()).
     * Basis: TS 29.244 V19.6.0 clause 6.3.4.1: "The PFCP Session Deletion procedure shall be used to delete an existing PFCP session between the
     * CP function and the UP function."
     */
    if ((leg->restoring || leg->relocating) && !mbs_sess->release_triggered) {
        leg->releasing = true;
        return;
    }

    if (leg->upf_n4mb_seid && !mbs_sess->release_triggered) {
        leg->releasing = true;
        if (smf_5gc_pfcp_n4mb_send_leg_deletion_request(mbs_sess, leg) == OGS_OK)
            return;
        ogs_error("MBS session mbsSessionRef[%s]: the N4mb Session Deletion Request to an MB-UPF that serves nothing of its MBS service "
                "area could not be sent", mbs_sess->mbs_session_ref ? mbs_sess->mbs_session_ref : "");
    }
    leg_remove(mbs_sess, leg);
}

int smf_mbs_sess_legs_add_for_area(smf_mbs_sess_t *mbs_sess, const ogs_mbs_service_area_t *area)
{
    smf_mbs_upf_part_t parts[SMF_MBS_MAX_UPF_PARTS];
    int num, uncovered = 0, i, asked = 0;
    bool failed = false;

    ogs_assert(mbs_sess);

    if (mbs_sess->leg || !mbs_sess->pfcp_node || !area || mbs_sess->add_pending)
        return 0;

    /*
     * Why: the MBS service area that an Update gives the session may be one that its MB-UPFs do not serve; the MB-SMF then takes the MB-UPFs
     * that serve the new area, with the same selection as the Create.
     * Basis: TS 23.247 V19.3.0 clause 7.1.3: "The selection and reselection of the MB-UPF are performed by the MB-SMF by considering MB-UPF
     * deployment. For the local Broadcast/Multicast MBS session and location dependent MBS session, the service area is taken into
     * consideration for MB-UPF selection."
     */
    num = smf_mbs_sess_select_upf_cover_of_area(mbs_sess, area, parts, SMF_MBS_MAX_UPF_PARTS, &uncovered);
    if (uncovered)
        ogs_warn("MBS Session[%d]: %d tracking area(s) of the new MBS service area are served by no MB-UPF", mbs_sess->index, uncovered);

    mbs_sess->add_failed = false;
    for (i = 0; i < num; i++) {
        smf_mbs_leg_t *leg = NULL;

        /* the MB-UPF of the session, and those that it has, serve their part already */
        if (parts[i].node == mbs_sess->pfcp_node || leg_of_node(mbs_sess, parts[i].node))
            continue;

        leg = leg_make(mbs_sess, &parts[i]);
        leg->added = true;
        if (smf_5gc_pfcp_n4mb_send_leg_establishment_request(mbs_sess, leg) == OGS_OK) {
            asked++;
            continue;
        }
        ogs_error("MBS session mbsSessionRef[%s]: the N4mb Session Establishment Request to an MB-UPF of the new MBS service area could not "
                "be sent", mbs_sess->mbs_session_ref ? mbs_sess->mbs_session_ref : "");
        failed = true;
        ogs_list_remove(&mbs_sess->leg_list, leg);
        leg_free(leg);
    }
    smf_mbs_upf_parts_free(parts, num);

    mbs_sess->add_pending = asked;
    mbs_sess->add_failed = failed;
    if (asked)
        mbs_sess->legs_added = true;
    if (failed && !asked)
        return -1;
    return asked;
}

/* Every MB-UPF that the Update asked has answered: the MB-UPFs go on with the Update when all took the session, and are dropped when one did not */
static void add_finish(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_leg_t *leg = NULL, *next = NULL;
    bool failed = mbs_sess->add_failed;

    mbs_sess->add_failed = false;
    ogs_list_for_each_safe(&mbs_sess->leg_list, next, leg) {
        if (!leg->added)
            continue;
        leg->added = false;
        /* the Update is refused, and the sessions that the MB-UPFs took are deleted again */
        if (failed)
            leg_release(mbs_sess, leg);
    }
    if (failed)
        mbs_sess->legs_added = false;
    smf_nmbsmf_mbs_session_patch_resume(mbs_sess, !failed);
}

bool smf_mbs_sess_leg_is_added(const smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    return mbs_sess->leg && mbs_sess->leg->added;
}

bool smf_mbs_sess_leg_is_releasing(const smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    return mbs_sess->leg && mbs_sess->leg->releasing;
}

void smf_mbs_sess_add_answered(smf_mbs_sess_t *mbs_sess, bool accepted)
{
    ogs_assert(mbs_sess);
    ogs_assert(smf_mbs_sess_leg_is_added(mbs_sess));

    if (!accepted)
        mbs_sess->add_failed = true;
    if (mbs_sess->add_pending > 0)
        mbs_sess->add_pending--;
    if (mbs_sess->add_pending > 0)
        return;

    /* the Update goes on with the session as it is: the leg of the answer is out of hand */
    smf_mbs_sess_leg_leave(mbs_sess);
    add_finish(mbs_sess);
}

bool smf_mbs_sess_legs_reselect(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_upf_part_t parts[SMF_MBS_MAX_UPF_PARTS];
    smf_mbs_leg_t *leg = NULL, *next = NULL;
    int num, uncovered = 0, i;
    /* the MB-UPFs that the Update added are new ones of the session */
    bool changed = mbs_sess->legs_added;

    ogs_assert(mbs_sess);

    mbs_sess->legs_added = false;
    if (mbs_sess->leg || ogs_list_empty(&mbs_sess->leg_list) || !mbs_sess->pfcp_node || !mbs_sess->mbs_service_area)
        return changed;

    /*
     * Why: the MB-UPFs of the session follow its MBS service area: each keeps the tracking areas of the new area that the selection gives it,
     * and one that serves none of them is released. With no MB-UPF associated (nothing to select from) the legs stay as they are.
     * Basis: TS 23.247 V19.3.0 clause 7.1.3: "The selection and reselection of the MB-UPF are performed by the MB-SMF by considering MB-UPF
     * deployment. For the local Broadcast/Multicast MBS session and location dependent MBS session, the service area is taken into
     * consideration for MB-UPF selection."
     */
    num = smf_mbs_sess_select_upf_cover(mbs_sess, parts, SMF_MBS_MAX_UPF_PARTS, &uncovered);
    if (num == 0)
        return changed;

    ogs_list_for_each_safe(&mbs_sess->leg_list, next, leg) {
        const smf_mbs_upf_part_t *part = NULL;

        if (leg->releasing)
            continue;
        for (i = 0; i < num && !part; i++)
            if (parts[i].node == leg->pfcp_node)
                part = &parts[i];
        if (!part) {
            ogs_info("MBS Session[%d]: an MB-UPF serves nothing of the new MBS service area; releasing its N4mb session", mbs_sess->index);
            leg_release(mbs_sess, leg);
            changed = true;
        } else if (leg_tai_differ(leg, part)) {
            leg_set_tai(leg, part);
            changed = true;
        }
    }
    smf_mbs_upf_parts_free(parts, num);

    return changed;
}

void smf_mbs_sess_leg_released(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_leg_t *leg = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(smf_mbs_sess_leg_is_releasing(mbs_sess));

    leg = mbs_sess->leg;
    smf_mbs_sess_leg_leave(mbs_sess);
    leg_remove(mbs_sess, leg);
}

int smf_mbs_sess_num_n4mb(const smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    return 1 + ogs_list_count(&mbs_sess->leg_list);
}

smf_mbs_leg_t *smf_mbs_sess_leg_find_by_seid(smf_mbs_sess_t *mbs_sess, uint64_t seid)
{
    smf_mbs_leg_t *leg = NULL;

    ogs_assert(mbs_sess);

    if (!seid || mbs_sess->leg)
        return NULL;
    ogs_list_for_each(&mbs_sess->leg_list, leg)
        if (leg->smf_n4mb_seid == seid)
            return leg;
    return NULL;
}

smf_mbs_leg_t *smf_mbs_sess_leg_of_tai(const smf_mbs_sess_t *mbs_sess, const ogs_5gs_tai_t *tai)
{
    smf_mbs_leg_t *leg = NULL;
    int i;

    ogs_assert(mbs_sess);
    ogs_assert(tai);

    ogs_list_for_each(&mbs_sess->leg_list, leg)
        for (i = 0; i < leg->num_tai; i++)
            if (memcmp(&leg->tai[i].plmn_id, &tai->plmn_id, OGS_PLMN_ID_LEN) == 0 && leg->tai[i].tac.v == tai->tac.v)
                return leg;
    return NULL;
}

int smf_mbs_sess_mb_upf_of_leg(const smf_mbs_sess_t *mbs_sess, const smf_mbs_leg_t *leg)
{
    smf_mbs_leg_t *other = NULL;
    int n = 1;

    ogs_assert(mbs_sess);

    if (!leg)
        return 0;
    ogs_list_for_each(&mbs_sess->leg_list, other) {
        if (other == leg)
            return n;
        n++;
    }
    return 0;
}

int smf_mbs_sess_mb_upf_in_hand(const smf_mbs_sess_t *mbs_sess)
{
    return smf_mbs_sess_mb_upf_of_leg(mbs_sess, mbs_sess->leg);
}

smf_mbs_leg_t *smf_mbs_sess_leg_of_mb_upf(const smf_mbs_sess_t *mbs_sess, int mb_upf)
{
    smf_mbs_leg_t *leg = NULL;
    int n = 1;

    ogs_assert(mbs_sess);

    if (mb_upf < 1)
        return NULL;
    ogs_list_for_each(&mbs_sess->leg_list, leg)
        if (n++ == mb_upf)
            return leg;
    return NULL;
}

int smf_mbs_sess_mb_upf_of_amf(const smf_mbs_sess_t *mbs_sess, const smf_mbs_amf_t *amf)
{
    ogs_assert(mbs_sess);

    /*
     * Why: an AMF (set) gets the MBS Session Information Request Transfer of one MB-UPF only, the one whose MBS service area is larger than
     * its own, so the NG-RAN nodes behind it are served by that MB-UPF: the one of the tracking area the AMF was discovered for.
     * Basis: 3GPP TS 29.571 V19.8.0, clause 5.9.4.6.
     */
    if (!amf || !amf->has_tai)
        return 0;
    return smf_mbs_sess_mb_upf_of_leg(mbs_sess, smf_mbs_sess_leg_of_tai(mbs_sess, &amf->tai));
}

ogs_pfcp_node_t *smf_mbs_sess_mb_upf_pfcp_node(const smf_mbs_sess_t *mbs_sess, int mb_upf)
{
    smf_mbs_leg_t *leg = NULL;

    ogs_assert(mbs_sess);

    if (mb_upf == smf_mbs_sess_mb_upf_in_hand(mbs_sess))
        return mbs_sess->pfcp_node;
    /* the session's own state is in the leg that is in hand */
    if (mb_upf == 0)
        return mbs_sess->leg->pfcp_node;
    leg = smf_mbs_sess_leg_of_mb_upf(mbs_sess, mb_upf);
    return leg ? leg->pfcp_node : NULL;
}

int smf_mbs_sess_mb_upfs_on_node(const smf_mbs_sess_t *mbs_sess, const ogs_pfcp_node_t *node, int *mb_upfs, int max)
{
    int n, num, found = 0;

    ogs_assert(mbs_sess);
    ogs_assert(mb_upfs || max == 0);

    num = smf_mbs_sess_num_n4mb(mbs_sess);
    for (n = 0; n < num; n++) {
        smf_mbs_leg_t *leg = smf_mbs_sess_leg_of_mb_upf(mbs_sess, n);

        /* the session of an MB-UPF that serves nothing of the area is being deleted, and is not restored */
        if (smf_mbs_sess_mb_upf_pfcp_node(mbs_sess, n) != node || (leg && leg->releasing))
            continue;
        if (found < max)
            mb_upfs[found] = n;
        found++;
    }
    return found;
}

int smf_mbs_sess_mb_upf_switch(smf_mbs_sess_t *mbs_sess, int mb_upf)
{
    int previous;

    ogs_assert(mbs_sess);

    previous = smf_mbs_sess_mb_upf_in_hand(mbs_sess);
    if (previous == mb_upf)
        return previous;
    if (mbs_sess->leg)
        smf_mbs_sess_leg_leave(mbs_sess);
    if (mb_upf > 0) {
        smf_mbs_leg_t *leg = smf_mbs_sess_leg_of_mb_upf(mbs_sess, mb_upf);

        ogs_assert(leg);
        smf_mbs_sess_leg_enter(mbs_sess, leg);
    }
    return previous;
}

bool smf_mbs_sess_restoring_any(const smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_leg_t *leg = NULL;

    ogs_assert(mbs_sess);

    /* with a leg in hand the fields of the session are the leg's, and the session's own state is in the leg: every MB-UPF is counted once */
    if (mbs_sess->restoring || mbs_sess->relocating)
        return true;
    ogs_list_for_each(&mbs_sess->leg_list, leg)
        if (leg->restoring || leg->relocating)
            return true;
    return false;
}

bool smf_mbs_sess_awaiting_up_f_seid(const smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_leg_t *leg = NULL;

    ogs_assert(mbs_sess);

    /* with a leg in hand the fields of the session are the leg's, and the session's own state is in the leg: every MB-UPF is counted once */
    if (mbs_sess->pfcp_node && !mbs_sess->upf_n4mb_seid)
        return true;
    ogs_list_for_each(&mbs_sess->leg_list, leg)
        if (leg->pfcp_node && !leg->upf_n4mb_seid)
            return true;
    return false;
}

/* One of the TAIs of the leg is served by the profile of an AMF or an SMF, whose TAIs are named: a profile that names none can be selected
 * for any TAI (TS 29.510), which says nothing of the area that the NF serves, so it is not one that a leg is chosen by. */
static bool consumer_serves_leg(ogs_sbi_nf_instance_t *nf_instance, const smf_mbs_leg_t *leg)
{
    ogs_sbi_nf_info_t *nf_info = NULL;
    int i;

    ogs_list_for_each(&nf_instance->nf_info_list, nf_info) {
        for (i = 0; i < leg->num_tai; i++) {
            ogs_5gs_tai_t tai = leg->tai[i];

            if (nf_info->nf_type == OpenAPI_nf_type_AMF && (nf_info->amf.num_of_nr_tai || nf_info->amf.num_of_nr_tai_range) &&
                    ogs_sbi_check_amf_info_tai(&nf_info->amf, &tai))
                return true;
            if (nf_info->nf_type == OpenAPI_nf_type_SMF && (nf_info->smf.num_of_nr_tai || nf_info->smf.num_of_nr_tai_range) &&
                    ogs_sbi_check_smf_info_tai(&nf_info->smf, &tai))
                return true;
        }
    }
    return false;
}

smf_mbs_leg_t *smf_mbs_sess_leg_of_consumer(const smf_mbs_sess_t *mbs_sess, const char *nf_instance_id)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;
    smf_mbs_leg_t *leg = NULL;

    ogs_assert(mbs_sess);

    if (!nf_instance_id)
        return NULL;
    nf_instance = ogs_sbi_nf_instance_find((char *)nf_instance_id);
    if (!nf_instance)
        return NULL;

    ogs_list_for_each(&mbs_sess->leg_list, leg)
        if (consumer_serves_leg(nf_instance, leg))
            return leg;
    return NULL;
}

smf_mbs_leg_t *smf_mbs_sess_leg_enter_for_consumer(smf_mbs_sess_t *mbs_sess, const char *nf_instance_id)
{
    smf_mbs_leg_t *leg = NULL;

    ogs_assert(mbs_sess);

    if (mbs_sess->leg)
        return NULL;
    leg = smf_mbs_sess_leg_of_consumer(mbs_sess, nf_instance_id);
    if (leg)
        smf_mbs_sess_leg_enter(mbs_sess, leg);
    return leg;
}

void smf_mbs_sess_n4mb_foreach(smf_mbs_sess_t *mbs_sess, bool established_only, smf_mbs_n4mb_fn fn, void *data)
{
    smf_mbs_leg_t *current = NULL, *leg = NULL, *next = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(fn);

    /* what is swapped in is the state of a leg: the session's own is in the leg */
    current = mbs_sess->leg;
    if (current)
        smf_mbs_sess_leg_leave(mbs_sess);

    fn(mbs_sess, data);

    ogs_list_for_each_safe(&mbs_sess->leg_list, next, leg) {
        if (established_only && (!leg->upf_n4mb_seid || leg->releasing))
            continue;
        smf_mbs_sess_leg_enter(mbs_sess, leg);
        fn(mbs_sess, data);
        smf_mbs_sess_leg_leave(mbs_sess);
    }

    if (current)
        smf_mbs_sess_leg_enter(mbs_sess, current);
}

void smf_mbs_leg_scope_begin(smf_mbs_leg_scope_t *scope, smf_mbs_sess_t *mbs_sess, uint64_t seid)
{
    smf_mbs_leg_t *leg = NULL;

    ogs_assert(scope);
    ogs_assert(mbs_sess);

    scope->mbs_sess_id = mbs_sess->id;
    scope->entered = false;

    leg = smf_mbs_sess_leg_find_by_seid(mbs_sess, seid);
    if (leg) {
        smf_mbs_sess_leg_enter(mbs_sess, leg);
        scope->entered = true;
    }
}

void smf_mbs_leg_scope_end(smf_mbs_leg_scope_t *scope)
{
    smf_mbs_sess_t *mbs_sess = NULL;

    ogs_assert(scope);

    if (!scope->entered)
        return;
    scope->entered = false;

    /* a handler may have released the session */
    mbs_sess = smf_mbs_sess_find_by_id(scope->mbs_sess_id);
    if (mbs_sess && mbs_sess->leg)
        smf_mbs_sess_leg_leave(mbs_sess);
}

int smf_mbs_sess_ingress_tun_addrs(const smf_mbs_sess_t *mbs_sess, ogs_sockaddr_t **addrs, int max)
{
    smf_mbs_leg_t *leg = NULL;
    ogs_sockaddr_t *addr = NULL;
    int num = 0;

    ogs_assert(mbs_sess);
    ogs_assert(addrs || max == 0);

    /* the session's own MB-UPF first: with a leg swapped in its state is in that leg */
    addr = mbs_sess->leg ? mbs_sess->leg->ingress_tun_addr : mbs_sess->ingress_tun_addr;
    if (addr) {
        if (num < max)
            addrs[num] = addr;
        num++;
    }
    ogs_list_for_each(&mbs_sess->leg_list, leg) {
        addr = leg == mbs_sess->leg ? mbs_sess->ingress_tun_addr : leg->ingress_tun_addr;
        /* an MB-UPF whose session is being deleted has no ingress tunnel address to give */
        if (!addr || leg->releasing)
            continue;
        if (num < max)
            addrs[num] = addr;
        num++;
    }

    return num;
}

OpenAPI_list_t *smf_mbs_sess_build_ingress_tun_addr_list(const smf_mbs_sess_t *mbs_sess)
{
    ogs_sockaddr_t *addrs[SMF_MBS_MAX_UPF_PARTS];
    OpenAPI_list_t *list = NULL;
    int num, i;

    ogs_assert(mbs_sess);

    num = smf_mbs_sess_ingress_tun_addrs(mbs_sess, addrs, SMF_MBS_MAX_UPF_PARTS);
    if (num > SMF_MBS_MAX_UPF_PARTS)
        num = SMF_MBS_MAX_UPF_PARTS;
    if (!num)
        return NULL;

    list = OpenAPI_list_create();
    for (i = 0; i < num; i++) {
        char buf[OGS_ADDRSTRLEN];
        char *ipv4_str = NULL, *ipv6_str = NULL;

        if (addrs[i]->ogs_sa_family == AF_INET)
            ipv4_str = ogs_strdup(OGS_ADDR(addrs[i], buf));
        else if (addrs[i]->ogs_sa_family == AF_INET6)
            ipv6_str = ogs_strdup(OGS_ADDR(addrs[i], buf));
        OpenAPI_list_add(list, OpenAPI_tunnel_address_create(ipv4_str, ipv6_str, OGS_PORT(addrs[i])));
    }

    return list;
}

void smf_mbs_sess_est_begin(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream)
{
    ogs_assert(mbs_sess);

    mbs_sess->est_pending = smf_mbs_sess_num_n4mb(mbs_sess);
    mbs_sess->est_failed = false;
    mbs_sess->est_stream_id = stream ? ogs_sbi_id_from_stream(stream) : OGS_INVALID_POOL_ID;
}

bool smf_mbs_sess_est_is_open(const smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    return mbs_sess->est_pending > 0;
}

ogs_sbi_stream_t *smf_mbs_sess_est_take_stream(smf_mbs_sess_t *mbs_sess)
{
    ogs_sbi_stream_t *stream = NULL;

    ogs_assert(mbs_sess);

    if (mbs_sess->est_stream_id >= OGS_MIN_POOL_ID && mbs_sess->est_stream_id <= OGS_MAX_POOL_ID)
        stream = ogs_sbi_stream_find_by_id(mbs_sess->est_stream_id);
    mbs_sess->est_stream_id = OGS_INVALID_POOL_ID;
    return stream;
}

static void est_any_session(smf_mbs_sess_t *mbs_sess, void *data)
{
    if (mbs_sess->upf_n4mb_seid)
        *(bool *)data = true;
}

/* The Create failed and every MB-UPF has answered: the ones that hold a session of it are told to delete it, or the session is released */
static void est_abandon(smf_mbs_sess_t *mbs_sess)
{
    bool held = false;

    smf_mbs_sess_n4mb_foreach(mbs_sess, true, est_any_session, &held);
    if (held && smf_5gc_pfcp_n4mb_send_session_deletion_request(mbs_sess) == OGS_OK)
        return;
    smf_mbs_chf_release_session(mbs_sess);
}

bool smf_mbs_sess_est_succeeded(smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    if (mbs_sess->est_pending > 0)
        mbs_sess->est_pending--;
    if (mbs_sess->est_failed) {
        if (mbs_sess->est_pending == 0)
            est_abandon(mbs_sess);
        return false;
    }
    return mbs_sess->est_pending == 0;
}

void smf_mbs_sess_est_failed(smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    mbs_sess->est_failed = true;
    mbs_sess->est_stream_id = OGS_INVALID_POOL_ID;      /* the consumer has been told */
    if (mbs_sess->est_pending > 0)
        mbs_sess->est_pending--;
    if (mbs_sess->est_pending == 0)
        est_abandon(mbs_sess);
}

bool smf_mbs_sess_del_answered(smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    if (mbs_sess->del_pending > 0)
        mbs_sess->del_pending--;
    return mbs_sess->del_pending == 0;
}

int smf_mbs_node_restarted(ogs_pfcp_node_t *node)
{
    smf_mbs_sess_t *mbs_sess = NULL, *next = NULL;
    int sent = 0;

    ogs_assert(node);

    ogs_list_for_each_safe(&smf_self()->smf_mbs_sess_list, next, mbs_sess) {
        int mb_upfs[SMF_MBS_MAX_UPF_PARTS + 1];
        int num, k;
        bool lost = false;

        num = smf_mbs_sess_mb_upfs_on_node(mbs_sess, node, mb_upfs, SMF_MBS_MAX_UPF_PARTS + 1);
        if (num == 0)
            continue;

        if (mbs_sess->release_triggered) {
            /* Already being torn down via an explicit release in flight -- don't double-release. */
            continue;
        }

        /*
         * Why: an MB-UPF that has not answered the establishment of its N4mb session holds no PFCP session of the MBS session to restore: the
         * request that is on its way is sent again until the MB-UPF answers it, or fails, and the Create goes on with the answer. The
         * specification gives no step for an MBS session whose PFCP session is not established yet: this is the choice of this implementation.
         */
        {
            int kept = 0;

            for (k = 0; k < num && k < SMF_MBS_MAX_UPF_PARTS + 1; k++) {
                int previous = smf_mbs_sess_mb_upf_switch(mbs_sess, mb_upfs[k]);
                bool establishing = !mbs_sess->upf_n4mb_seid && !mbs_sess->restoring && !mbs_sess->relocating;

                smf_mbs_sess_mb_upf_switch(mbs_sess, previous);
                if (!establishing)
                    mb_upfs[kept++] = mb_upfs[k];
            }
            num = kept;
            if (num == 0)
                continue;
        }

        /*
         * Why: each MB-UPF that restarted has lost the PFCP sessions it held, and the PFCP session of each MB-UPF of an MBS session is restored
         * at its own MB-UPF, with the state of that MB-UPF (its SEIDs, its addresses, the DL tunnels it sends to).
         * Basis: 3GPP TS 23.527 V19.5.0, clause 8.2.2.
         * The multicast ones and a restoration that cannot be started are released, as before: nothing is left to tell the UPF (no
         * valid N4mb session exists there), and the TMGI/SSM become free again. */
        if (ogs_strcasecmp(mbs_sess->service_type, "BROADCAST") != 0)
            lost = true;
        for (k = 0; k < num && k < SMF_MBS_MAX_UPF_PARTS + 1 && !lost; k++) {
            int previous = smf_mbs_sess_mb_upf_switch(mbs_sess, mb_upfs[k]);
            int rv = smf_mbs_sess_restore_n4mb(mbs_sess);

            smf_mbs_sess_mb_upf_switch(mbs_sess, previous);
            if (rv == OGS_OK)
                sent++;
            else
                lost = true;
        }

        if (lost)
            smf_mbs_sess_release_lost(mbs_sess);
    }

    return sent;
}
