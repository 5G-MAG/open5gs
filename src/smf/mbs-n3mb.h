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

#ifndef SMF_MBS_N3MB_H
#define SMF_MBS_N3MB_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The N2 MBS Session Management containers an AMF returns for a broadcast MBS session (TS 29.518 V18.14.0 table
 * 6.5.6.2.3-1 n2MbsSmInfoList, 6.5.6.2.6-1 and 6.5.6.2.4-1 for the ContextUpdate answer and the notification) and
 * what the MB-SMF takes from them. */

/* The MBS Session Setup or Modification Response Transfer (TS 38.413 clause 9.3.5.5): the shared NG-U unicast tunnel
 * the NG-RAN node offers, if it does ("MBS Session TNL Information NG-RAN | O"). For a location dependent session
 * the item of the Area Session ID. Returns false when the container cannot be decoded; *has_tunnel is false when it
 * carries no unicast tunnel (multicast transport: nothing to give). */
bool smf_mbs_n3mb_parse_response_transfer(ogs_pkbuf_t *pkbuf, bool has_area_session_id, uint16_t area_session_id,
        bool *has_tunnel, ogs_ip_t *addr, uint32_t *teid);

/* The MBS Session Release Response Transfer (clause 9.3.5.14): the DL tunnel of the NG-RAN node towards which the
 * delivery is to stop ("MBS Session TNL Information NG-RAN | O"), same reading as the Response Transfer above.
 * Returns false when the container cannot be decoded; *has_tunnel is false when it names none. */
bool smf_mbs_n3mb_parse_release_response_transfer(ogs_pkbuf_t *pkbuf, bool has_area_session_id,
        uint16_t area_session_id, bool *has_tunnel, ogs_ip_t *addr, uint32_t *teid);

/* The MBS Session Setup or Modification Failure Transfer (clause 9.3.5.6): its Cause as group and value
 * ("Cause | M"). Returns false when the container cannot be decoded. */
bool smf_mbs_n3mb_parse_failure_transfer(ogs_pkbuf_t *pkbuf, int *group, long *value);

/* The MBS Distribution Setup or Release Request Transfer (TS 38.413 clauses 9.3.5.7 and 9.3.5.10) of an NG-RAN node for
 * a multicast MBS session, by \p type: the shared NG-U unicast tunnel it has, *has_tunnel false for multicast transport, and
 * the TAI MBS Support List, if any, in *node_tais, which the caller frees. Returns false when the container cannot be read. */
bool smf_mbs_n3mb_parse_distribution_request_transfer(ogs_pkbuf_t *pkbuf, OpenAPI_ngap_ie_type_e type,
        bool *has_tunnel, ogs_ip_t *addr, uint32_t *teid, ogs_mbs_service_area_t **node_tais);

/* The N3mb DL tunnel that the NG-RAN node \p ran_id has now for a multicast MBS session, none when \p addr is NULL. The
 * change is recorded for the MB-UPF. Returns the number of changes (0 or 1). */
int smf_mbs_sess_take_shared_tunnel(smf_mbs_sess_t *mbs_sess, const char *ran_id, const ogs_ip_t *addr, uint32_t teid,
        smf_mbs_tunnel_changes_t *tunnel_changes);

/* Removes the DL tunnels of the NG-RAN nodes that have no shared delivery of the multicast MBS session any more. Returns
 * how many, recorded in \p tunnel_changes for the MB-UPF. */
int smf_mbs_sess_remove_tunnels_without_shared_delivery(
        smf_mbs_sess_t *mbs_sess, smf_mbs_tunnel_changes_t *tunnel_changes);

/* The N19mb DL tunnel of a UPF that delivers the multicast MBS session to its PDU sessions (TS 23.247 V19.3.0 clause 7.2.1.3
 * step 11c), taken in or removed as those of the NG-RAN nodes. The first returns its tunnel, the second whether it was there. */
smf_mbs_dl_tunnel_t *smf_mbs_sess_take_upf_tunnel(smf_mbs_sess_t *mbs_sess, const ogs_ip_t *addr, uint32_t teid,
        smf_mbs_tunnel_changes_t *tunnel_changes);
bool smf_mbs_sess_remove_upf_tunnel(smf_mbs_sess_t *mbs_sess, const ogs_ip_t *addr, uint32_t teid,
        smf_mbs_tunnel_changes_t *tunnel_changes);

/* Whether a node before in the list has the same DL tunnel (and MBS Unicast Parameters ID): the MB-UPF is given it once */
bool smf_mbs_dl_tunnel_is_repeated(smf_mbs_sess_t *mbs_sess, const smf_mbs_dl_tunnel_t *tunnel);

/* The MB-UPF did not take the DL tunnel with the MBS Unicast Parameters ID: the tunnel and the shared delivery of its NG-RAN
 * nodes are forgotten. Returns false when there is none. */
bool smf_mbs_sess_forget_refused_tunnel(smf_mbs_sess_t *mbs_sess, uint16_t unicast_params_id);

/* One answer of the MB-SMF to a Broadcast Session Transport Request Transfer container of an NG-RAN node: the
 * Broadcast Session Transport Response Transfer, or the Failure Transfer (failure true); ran_id is the one of the
 * request's entry (owned by the message), transfer is owned by the answer. TS 29.518 V18.14.0 table 6.5.6.2.4-1:
 * "n2MbsSmInfoList | array(N2MbsSmInfo) | O | 1..10" (the OpenAPI maxItems of the notification and of its response is
 * 10): one answer for each container, so at most 10. */
#define SMF_MBS_MAX_TRANSPORT_ANSWERS OGS_SBI_MAX_NUM_OF_N2_MBS_SM_INFO
typedef struct smf_mbs_transport_answer_s {
    OpenAPI_global_ran_node_id_t *ran_id;
    ogs_pkbuf_t *transfer;
    bool failure;
} smf_mbs_transport_answer_t;

/* TS 29.518 V18.14.0 clause 5.6.2.5 step 2a: for each Broadcast Session Transport Request Transfer container of the
 * notification the answer, and the DL tunnel the request offers is taken in (recorded in tunnel_changes, for
 * smf_mbs_sess_send_tunnel_changes()). Returns the number of answers. Returns -1, with nothing taken in and no
 * answer, when the list has more entries than table 6.5.6.2.4-1 allows ("n2MbsSmInfoList | array(N2MbsSmInfo) | O |
 * 1..10", SMF_MBS_MAX_TRANSPORT_ANSWERS) or more request containers than max_answers: no container is left without
 * its answer. */
int smf_mbs_sess_answer_transport_requests(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf,
        OpenAPI_list_t *n2_mbs_sm_info_list,
        ogs_sbi_message_t *recvmsg, smf_mbs_tunnel_changes_t *tunnel_changes, smf_mbs_transport_answer_t *answers,
        int max_answers);

/* The text that names an NG-RAN node in the answer of an AMF: its GlobalRanNodeId as JSON, or "(none)" */
char *smf_mbs_ran_id_text(OpenAPI_global_ran_node_id_t *ran_id);

/* What the answer of an AMF says, taken in: the completion of the start or of the update (and so the start of the
 * session, reported to the subscribers once every AMF has completed it), the N3mb DL tunnels, the failures. Used for
 * the 201 of a ContextCreate, the 200 of a ContextUpdate and a ContextStatusNotify. Returns the number of tunnels
 * that were added, changed or taken away; changes (if not NULL) tells which, for the MB-UPF to be told. */
int smf_mbs_sess_take_amf_answer(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf,
        OpenAPI_operation_status_e operation_status, OpenAPI_list_t *n2_mbs_sm_info_list, ogs_sbi_message_t *recvmsg,
        smf_mbs_tunnel_changes_t *changes);

/* Tells the MB-UPF of the changes of the N3mb DL tunnels: one N4mb Session Modification Request for each, the first
 * one that gives a tunnel setting the MBSU flag in the Apply Action of the FARs, the last one that takes the last
 * tunnel away clearing it. Returns the number of requests that could not be sent. */
int smf_mbs_sess_send_tunnel_changes(smf_mbs_sess_t *mbs_sess, const smf_mbs_tunnel_changes_t *changes);

/* The N4mb session is established: tells the MB-UPF of the DL tunnels that its Create FARs did not give, and of those that went or
 * changed since then */
void smf_mbs_upf_send_missing_tunnels(smf_mbs_upf_t *upf);

/* Gives the FARs of the flows that \p flows added, or with NULL all of them, the DL tunnels of the MB-UPF that did not fit in the
 * request that gave them the others */
void smf_mbs_upf_send_other_tunnels(smf_mbs_upf_t *upf, const smf_mbs_flow_change_t *flows);

/* The AMF of the NG-RAN node, or a UPF, has another MB-UPF: the one that sent to \p tunnel stops and the other one starts. Up to
 * two changes are recorded in \p tunnel_changes. */
void smf_mbs_sess_move_tunnel(smf_mbs_sess_t *mbs_sess, smf_mbs_dl_tunnel_t *tunnel, smf_mbs_tunnel_changes_t *tunnel_changes);

/* TS 29.244 V18.10.0 clause 5.34.2.2: the Apply Action of the FARs is "DROP" "if only unicast transport is used over
 * N3mb or N19mb and N3mb/N19mb DL F-TEIDs are not known yet". When the MB-UPF gave the session no low layer SSM, the
 * FARs that asked for it (FSSM) become DROP. Returns true when they changed, and the MB-UPF is then to be told. */
bool smf_mbs_sess_drop_until_dl_tunnels(smf_mbs_upf_t *upf);

/* A multicast MBS session that is inactive: its FARs drop at the MB-UPF, whatever their Apply Action at the MB-SMF */
bool smf_mbs_sess_forwarding_stopped(const smf_mbs_sess_t *mbs_sess);

/* Tells the MB-UPF of the Apply Action of every FAR of the session, once more if the MB-UPF refuses it, and to delete the DL
 * tunnels of a session that is inactive, or gives them again, when it does not keep them. Returns what the sending returns. */
int smf_mbs_sess_send_apply_action(smf_mbs_upf_t *upf);

/* The MB-UPF has refused that, with \p tunnels also about the DL tunnels: it is sent once more */
void smf_mbs_sess_apply_action_refused(smf_mbs_upf_t *upf, bool tunnels);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_N3MB_H */
