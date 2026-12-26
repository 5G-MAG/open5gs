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

#include "mbs-n19mb.h"
#include "mbs-context-update.h"
#include "mbs-n3mb.h"

static smf_mbs_n19mb_t *find(smf_mbs_sess_t *mbs_sess, ogs_pfcp_node_t *upf)
{
    smf_mbs_n19mb_t *n19mb = NULL;

    ogs_list_for_each(&mbs_sess->n19mb_list, n19mb)
        if (n19mb->upf == upf)
            return n19mb;
    return NULL;
}

smf_mbs_n19mb_t *smf_mbs_n19mb_find(smf_mbs_sess_t *mbs_sess, ogs_pfcp_node_t *upf)
{
    smf_mbs_n19mb_t *n19mb = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(upf);

    n19mb = find(mbs_sess, upf);
    return n19mb && n19mb->told && !n19mb->forgotten ? n19mb : NULL;
}

static void n19mb_remove(smf_mbs_sess_t *mbs_sess, smf_mbs_n19mb_t *n19mb)
{
    ogs_list_remove(&mbs_sess->n19mb_list, &n19mb->lnode);
    ogs_free(n19mb);
}

/* The MB-SMF of the MBS session gets the tunnel, or knows that it ends */
static void tell_mb_smf(smf_mbs_sess_t *mbs_sess, smf_mbs_n19mb_t *n19mb, bool start)
{
    smf_mbs_tunnel_changes_t changes;
    ogs_ip_t addr;

    /* the MBS session that is being released ends with all its tunnels */
    if (mbs_sess->release_triggered || ogs_pfcp_f_teid_to_ip(&n19mb->f_teid, &addr) != OGS_OK)
        return;

    ogs_info("MBS Session[%d]: the N19mb DL tunnel TEID[0x%x] of a UPF %s", mbs_sess->index, n19mb->f_teid.teid,
            start ? "starts" : "ends");
    if (mbs_sess->context_copy_id) {
        n19mb->told = smf_mbs_context_update_send(mbs_sess,
                start ? OpenAPI_context_update_action_START : OpenAPI_context_update_action_TERMINATE,
                &addr, n19mb->f_teid.teid);
        return;
    }

    memset(&changes, 0, sizeof(changes));
    if (start)
        smf_mbs_sess_take_upf_tunnel(mbs_sess, &addr, n19mb->f_teid.teid, &changes);
    else
        smf_mbs_sess_remove_upf_tunnel(mbs_sess, &addr, n19mb->f_teid.teid, &changes);
    if (changes.count)
        smf_mbs_sess_send_tunnel_changes(mbs_sess, &changes);
    n19mb->told = true;
}

static bool is_same_tunnel(const ogs_pfcp_f_teid_t *a, const ogs_pfcp_f_teid_t *b)
{
    ogs_ip_t addr_a, addr_b;

    return a->teid == b->teid && ogs_pfcp_f_teid_to_ip((ogs_pfcp_f_teid_t *)a, &addr_a) == OGS_OK &&
        ogs_pfcp_f_teid_to_ip((ogs_pfcp_f_teid_t *)b, &addr_b) == OGS_OK && !memcmp(&addr_a, &addr_b, sizeof(addr_a));
}

void smf_mbs_n19mb_take(smf_mbs_sess_t *mbs_sess, ogs_pfcp_node_t *upf, const ogs_pfcp_mbs_n4_information_t *info)
{
    smf_mbs_n19mb_t *n19mb = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(upf);
    ogs_assert(info);

    n19mb = find(mbs_sess, upf);
    if (info->flags.n19mb_dl_tunnel_removal) {
        if (n19mb) {
            tell_mb_smf(mbs_sess, n19mb, false);
            n19mb_remove(mbs_sess, n19mb);
        }
        return;
    }
    if (!info->n19mb_dl_tunnel_len)
        return;

    if (n19mb && !is_same_tunnel(&n19mb->f_teid, &info->n19mb_dl_tunnel)) {
        /* the one that the UPF had before */
        tell_mb_smf(mbs_sess, n19mb, false);
        n19mb->told = false;
    }
    if (!n19mb) {
        n19mb = ogs_calloc(1, sizeof(*n19mb));
        ogs_assert(n19mb);
        n19mb->upf = upf;
        ogs_list_add(&mbs_sess->n19mb_list, &n19mb->lnode);
    }
    n19mb->f_teid = info->n19mb_dl_tunnel;
    n19mb->f_teid_len = info->n19mb_dl_tunnel_len;
    n19mb->forgotten = false;
    /* also without NN19DT: the MB-SMF may not have the tunnel yet. One in this process tells the MB-UPF only of a change. */
    if (!n19mb->told || info->flags.new_n19mb_dl_tunnel || !mbs_sess->context_copy_id)
        tell_mb_smf(mbs_sess, n19mb, true);
}

void smf_mbs_n19mb_forget(smf_mbs_sess_t *mbs_sess, ogs_pfcp_node_t *upf)
{
    smf_mbs_n19mb_t *n19mb = NULL;

    ogs_assert(upf);

    if (!mbs_sess) {
        ogs_list_for_each(&smf_self()->smf_mbs_sess_list, mbs_sess)
            smf_mbs_n19mb_forget(mbs_sess, upf);
        return;
    }
    n19mb = find(mbs_sess, upf);
    if (n19mb)
        n19mb->forgotten = true;
}

void smf_mbs_n19mb_refused(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_n19mb_t *n19mb = NULL;

    ogs_assert(mbs_sess);

    ogs_list_for_each(&mbs_sess->n19mb_list, n19mb)
        n19mb->told = false;
}

void smf_mbs_n19mb_lost(smf_mbs_sess_t *mbs_sess, const ogs_ip_t *addr, uint32_t teid)
{
    smf_mbs_n19mb_t *n19mb = NULL, *next = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(addr);

    ogs_list_for_each_safe(&mbs_sess->n19mb_list, next, n19mb) {
        ogs_ip_t own;

        if (n19mb->f_teid.teid == teid && ogs_pfcp_f_teid_to_ip(&n19mb->f_teid, &own) == OGS_OK &&
                ((addr->ipv4 && own.ipv4 && addr->addr == own.addr) ||
                 (addr->ipv6 && own.ipv6 && !memcmp(addr->addr6, own.addr6, OGS_IPV6_LEN))))
            n19mb_remove(mbs_sess, n19mb);
    }
}

void smf_mbs_n19mb_remove_all(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_n19mb_t *n19mb = NULL, *next = NULL;

    ogs_assert(mbs_sess);

    ogs_list_for_each_safe(&mbs_sess->n19mb_list, next, n19mb)
        n19mb_remove(mbs_sess, n19mb);
}
