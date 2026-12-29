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

#include "mbs-shared-amf.h"
#include "mbs-restore.h"
#include "sbi-path.h"

static int move_nodes(smf_mbs_sess_t *mbs_sess, const char *from, const char *to);

int smf_mbs_shared_amf_lost(const char *nf_instance_id)
{
    smf_mbs_sess_t *mbs_sess = NULL;
    int moved = 0;

    ogs_assert(nf_instance_id);

    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, mbs_sess) {
        smf_mbs_shared_node_t *node = NULL;
        const char *alternative = NULL;

        ogs_list_for_each(&mbs_sess->shared_node_list, node)
            if (strcmp(node->amf_instance_id, nf_instance_id) == 0)
                break;
        if (!node)
            continue;

        if (node->amf_set.known)
            alternative = smf_mbs_alternative_amf(&node->amf_set, nf_instance_id, NULL);
        if (!alternative) {
            ogs_warn("MBS session mbsSessionRef[%s]: the AMF instance [%s] of its shared delivery is gone, and no other AMF of "
                    "its set is known", mbs_sess->mbs_session_ref, nf_instance_id);
            continue;
        }
        moved += move_nodes(mbs_sess, nf_instance_id, alternative);
    }
    return moved;
}

/* TS 23.527 V19.5.0 clause 8.4.1.2: "The MB-SMF sends an Namf_MBSCommunication_N2MessageTransfer Request to an alternative AMF
 * (AMF1 in this example) of the same AMF set including the list of NG RAN Node IDs known by the MB-SMF to have established
 * shared delivery through the failed AMF (AMF2)." */
bool smf_mbs_n2_transfer_unanswered(smf_mbs_sess_t *mbs_sess, ogs_sbi_xact_t *xact)
{
    const char *alternative = NULL;
    char *failed = NULL;
    ogs_sbi_request_t *request = NULL;
    smf_mbs_amf_set_t set;
    smf_mbs_shared_node_t *node = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(xact);

    failed = xact->discovery_option ? xact->discovery_option->target_nf_instance_id : NULL;
    /* [Implementation-defined] Jaime (UPV): One alternative AMF is tried for a request. The next request finds the NG-RAN nodes
     * with it, and tries another one if it fails too. */
    if (!failed || !xact->request || xact->state || mbs_sess->release_triggered)
        return false;

    if (!smf_mbs_amf_set_of(failed, &set)) {
        ogs_list_for_each(&mbs_sess->shared_node_list, node)
            if (strcmp(node->amf_instance_id, failed) == 0 && node->amf_set.known)
                set = node->amf_set;
    }
    alternative = set.known ? smf_mbs_alternative_amf(&set, failed, NULL) : NULL;
    if (!alternative) {
        ogs_error("MBS session mbsSessionRef[%s]: the AMF instance [%s] is not available for the N2MessageTransfer, and no "
                "other AMF of its set is known", mbs_sess->mbs_session_ref, failed);
        return false;
    }

    move_nodes(mbs_sess, failed, alternative);
    request = xact->request;
    xact->request = NULL;
    return smf_sbi_resend_mbs_n2_message_transfer(mbs_sess, request, alternative) == OGS_OK;
}

/* The NG-RAN nodes of the AMF instance \p from are of the instance \p to */
static int move_nodes(smf_mbs_sess_t *mbs_sess, const char *from, const char *to)
{
    smf_mbs_shared_node_t *node = NULL, *next = NULL;
    int moved = 0;

    ogs_list_for_each_safe(&mbs_sess->shared_node_list, next, node) {
        if (strcmp(node->amf_instance_id, from) != 0)
            continue;
        moved++;
        if (smf_mbs_sess_shared_node_find(mbs_sess, to, node->ran_id)) {
            smf_mbs_sess_shared_node_remove(mbs_sess, node);
            continue;
        }
        ogs_free(node->amf_instance_id);
        node->amf_instance_id = ogs_strdup(to);
        ogs_assert(node->amf_instance_id);
    }
    if (moved)
        ogs_warn("MBS session mbsSessionRef[%s]: the requests to %d NG-RAN nodes of the AMF instance [%s] go through [%s]",
                mbs_sess->mbs_session_ref, moved, from, to);
    return moved;
}
