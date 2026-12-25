/*
 * The UPF and the MB-UPF in front of an (MB-)SMF set whose (MB-)SMFs each have their own PFCP association (the MPAS feature): when an
 * association is released, or its (MB-)SMF is lost, the PFCP sessions that it served go to another (MB-)SMF of the set, the UPF
 * telling that (MB-)SMF with a Session Report Request (TS 29.244 V19.6.0 clauses 5.22.3 and 6.2.8.3).
 */

#ifndef UPF_SMF_SET_H
#define UPF_SMF_SET_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The SMF Change Reason IE (clause 8.2.267): the octet of the bits */
#define UPF_SMF_CHANGE_REASON_NONE      0x00
#define UPF_SMF_CHANGE_REASON_MPSNR     0x01    /* the UP function moves the session because the SMF does not respond */
#define UPF_SMF_CHANGE_REASON_MPSSF     0x02    /* because of the SMF failure */
#define UPF_SMF_CHANGE_REASON_MPSAI     0x04    /* as the SMF instructed */

/* The (MB-)SMFs of a set are the PFCP associations that gave the same SMF Set ID with the MPAS feature. */
bool upf_smf_set_same(const ogs_pfcp_node_t *a, const ogs_pfcp_node_t *b);

/*
 * Another PFCP association of the set of \p node that is up: the one at the preferred alternative address (PPE) that \p node gave, else the
 * one at another alternative address, else any. NULL when there is none (or \p node is in no set).
 */
ogs_pfcp_node_t *upf_smf_set_pick(ogs_pfcp_node_t *node);

/*
 * The PFCP sessions and the MBS sessions that \p node controls go to \p to, each with a Session Report Request. Returns the number of
 * requests sent.
 */
int upf_smf_set_move_sessions(ogs_pfcp_node_t *node, ogs_pfcp_node_t *to, uint8_t reason);

/*
 * The PFCP Association Release Request of \p node (the UP function always accepts it): the sessions go to another (MB-)SMF of the set,
 * or, with none, they are deleted; the information of the association is deleted.
 */
void upf_smf_set_association_released(ogs_pfcp_node_t *node);

/* The heartbeats of \p node fail: its sessions go to another (MB-)SMF of its set if there is one */
void upf_smf_set_node_lost(ogs_pfcp_node_t *node);

/* The answer of the (MB-)SMF to the Session Report Request that moved a session: the CP F-SEID is the one of the new controller of the session */
void upf_smf_set_session_taken_over(upf_sess_t *sess, ogs_pfcp_node_t *node, const ogs_pfcp_session_report_response_t *rsp);
void upf_smf_set_mbs_session_taken_over(upf_mbs_sess_t *mbs_sess, ogs_pfcp_node_t *node, const ogs_pfcp_session_report_response_t *rsp);

#ifdef __cplusplus
}
#endif

#endif /* UPF_SMF_SET_H */
