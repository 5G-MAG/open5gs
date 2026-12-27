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

/*
 * upf.smf_set.advertise of the configuration: the features of the UP Function Features IE that the UPF advertises for the SMF sets, of sset and mpas.
 * The UPF with SSET or MPAS shall support the UE IP address allocation in the UP function (TS 29.244 clause 5.21.1), which this UPF does not,
 * so it advertises neither by default; it serves the SMFs that say SSET or MPAS in either case.
 */
int upf_smf_set_parse_config(ogs_yaml_iter_t *iter);

/*
 * The SMFs of an SMF set with one PFCP association (the SSET feature, clause 5.22.2): the Node ID of the association is the FQDN of the set, and each
 * SMF of the set that sends a request is a PFCP entity of the set: a node of its own (the sset_parent of the node is the association), through which
 * its requests come and the answers and the reports to it go.
 */
ogs_pfcp_node_t *upf_smf_set_root(ogs_pfcp_node_t *node);       /* the association of the set of an entity, else the node itself */
bool upf_smf_set_is_sset(ogs_pfcp_node_t *node);                /* the node, or its association, has the SSET feature */
ogs_pfcp_node_t *upf_smf_set_sset_parent_of(const ogs_sockaddr_t *from);    /* the association with the SSET feature that has the SMF at \p from in its set */
ogs_pfcp_node_t *upf_smf_set_entity_find(ogs_pfcp_node_t *parent, const ogs_sockaddr_t *addr);

/* The (MB-)SMFs of a set are the PFCP associations that gave the same SMF Set ID with the MPAS feature, and the SMFs of an SSET association. */
bool upf_smf_set_same(const ogs_pfcp_node_t *a, const ogs_pfcp_node_t *b);

/*
 * Another PFCP entity of the set of \p node: with the MPAS feature, the association that is up at the preferred alternative address (PPE) that \p node
 * gave, else the one at another alternative address, else any; with the SSET feature, the \p nth entity in the order of clause 5.22.2 (the preferred
 * alternative addresses, the other alternative addresses, the SMFs of the set that the UPF knows, the addresses of the FQDN of the set). NULL when there
 * is none (or \p node is in no set).
 */
ogs_pfcp_node_t *upf_smf_set_pick(ogs_pfcp_node_t *node);
ogs_pfcp_node_t *upf_smf_set_pick_nth(ogs_pfcp_node_t *node, int nth);

/*
 * The request that moves a session, of the Session Report Response that answers it (before the transaction is committed), or NULL if the
 * response answers another request. \p move_answered follows the redirection of the SMF (the cause Redirection Requested with the address of
 * the entity to contact): true when the request went to the entity; false: the context of the request is released.
 */
void *upf_smf_set_move_of(const ogs_pfcp_xact_t *xact);
bool upf_smf_set_move_answered(void *move, uint8_t cause, const ogs_pfcp_session_report_response_t *rsp, ogs_pfcp_node_t *answering);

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

/* The CP F-SEID of a PFCP Session Modification Request: the SMF that gives it controls the session from now on; false (with the cause) when it is refused */
bool upf_smf_set_session_modified(upf_sess_t *sess, ogs_pfcp_node_t *node, const ogs_pfcp_tlv_f_seid_t *cp_f_seid,
        uint8_t *cause_value, uint16_t *offending_ie_value);

/* The answer of the (MB-)SMF to the Session Report Request that moved a session: the CP F-SEID is the one of the new controller of the session */
void upf_smf_set_session_taken_over(upf_sess_t *sess, ogs_pfcp_node_t *node, const ogs_pfcp_session_report_response_t *rsp);
void upf_smf_set_mbs_session_taken_over(upf_mbs_sess_t *mbs_sess, ogs_pfcp_node_t *node, const ogs_pfcp_session_report_response_t *rsp);

#ifdef __cplusplus
}
#endif

#endif /* UPF_SMF_SET_H */
