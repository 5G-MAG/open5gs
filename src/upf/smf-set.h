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

/*
 * The PFCP associations with the (MB-)SMFs, and the PFCP sessions that an (MB-)SMF set controls (TS 29.244 V19.6.0 clause
 * 5.22.3, the MPAS feature: upf.smf_set).
 *
 * [Not implemented] Jaime (UPV): the features SSET (clause 5.22.2, one association for the whole set) and RESPS (clause 5.22.4,
 * requests for many PFCP sessions at once), both optional: MPAS alone already lets another SMF of the set go on with them.
 */

#ifndef UPF_SMF_SET_H
#define UPF_SMF_SET_H

#include "ogs-pfcp.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct upf_sess_s upf_sess_t;
typedef struct upf_mbs_sess_s upf_mbs_sess_t;

/* Of a PFCP session */
typedef struct upf_smf_control_s {
    bool moved;             /* to another SMF of the set, that has yet to take it over */
    uint8_t change_reason;  /* the SMF Change Reason, 0 for none */
    ogs_pfcp_node_t *from;  /* the SMF that it comes from, whose alternatives are asked */
#define UPF_MAX_NUM_OF_TRIED_SMF 16
    ogs_pfcp_node_t *tried[UPF_MAX_NUM_OF_TRIED_SMF];   /* the SMFs that have not taken it over */
    int num_of_tried;
} upf_smf_control_t;

/* What a PFCP Session Modification Request or a PFCP Session Report Response changes of who controls the PFCP session */
typedef struct upf_smf_change_s {
    ogs_pfcp_node_t *node;  /* NULL for the same */
    bool has_f_seid;
    ogs_pfcp_f_seid_t f_seid;   /* its SEID in host order */
} upf_smf_change_t;

/* === Associations === */

/* What an SMF tells of itself in an association that is \p new, or later: then the IEs that are not present change nothing.
 * \p alternative has OGS_PFCP_MAX_NUM_OF_ALTERNATIVE_SMF elements. */
void upf_smf_set_learn(ogs_pfcp_node_t *node, bool new, const ogs_pfcp_tlv_cp_function_features_t *features,
        const ogs_pfcp_tlv_smf_set_id_t *smf_set_id, const ogs_pfcp_tlv_alternative_smf_ip_address_t *alternative);
void upf_smf_set_handle_association_update_request(ogs_pfcp_node_t *node, ogs_pfcp_xact_t *xact,
        const ogs_pfcp_association_update_request_t *req, bool associated);
int upf_smf_set_send_association_release_response(ogs_pfcp_xact_t *xact);

/* The association with \p node is released, or the node does not answer any more: another SMF of its set gets its PFCP sessions.
 * Returns whether the sessions of \p node are to be deleted. */
bool upf_smf_set_association_released(ogs_pfcp_node_t *node);
bool upf_smf_set_association_failed(ogs_pfcp_node_t *node);

/* === PFCP sessions === (of the two sessions, one is NULL) */

/* Reads the CP F-SEID and the Node ID that came for the PFCP session. Returns the PFCP cause. */
uint8_t upf_smf_set_check_change(upf_sess_t *sess, upf_mbs_sess_t *mbs_sess,
        const ogs_pfcp_tlv_f_seid_t *cp_f_seid, const ogs_pfcp_tlv_node_id_t *node_id, upf_smf_change_t *change,
        uint16_t *offending_ie_value);
void upf_smf_set_apply_change(upf_sess_t *sess, upf_mbs_sess_t *mbs_sess, const upf_smf_change_t *change);

/* The IEs that a PFCP Session Report Request has for an SMF that has yet to take the PFCP session over; \p n4buf is freed */
ogs_pkbuf_t *upf_smf_set_add_old_f_seid(upf_sess_t *sess, upf_mbs_sess_t *mbs_sess, ogs_pkbuf_t *n4buf);
/* The node whose request a PFCP Session Report Response answers: the SMF may have forwarded it to another one of its set */
ogs_pfcp_node_t *upf_smf_set_node_of_report(ogs_pfcp_node_t *from, const ogs_pfcp_header_t *h);
/* Before the transaction \p xact ends. Returns whether the report goes to another SMF. */
bool upf_smf_set_handle_report_response(upf_sess_t *sess, upf_mbs_sess_t *mbs_sess, ogs_pfcp_node_t *from,
        ogs_pfcp_xact_t *xact, const ogs_pfcp_session_report_response_t *rsp);
bool upf_smf_set_report_not_answered(upf_sess_t *sess, upf_mbs_sess_t *mbs_sess, ogs_pfcp_xact_t *xact);

#ifdef __cplusplus
}
#endif

#endif /* UPF_SMF_SET_H */
