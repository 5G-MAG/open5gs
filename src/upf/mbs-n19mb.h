/*
 * MBS sessions whose data the UPF receives from the MB-UPF over N19mb for the PDU sessions that are associated with them
 * (5GC Individual MBS traffic delivery, TS 29.244 V19.6.0 clause 5.34.3.2).
 */

#ifndef UPF_MBS_N19MB_H
#define UPF_MBS_N19MB_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* An MBS session (or an MBS session and Area Session ID of a location dependent MBS service) that the UPF receives */
typedef struct upf_n19mb_s {
    ogs_pfcp_object_t   obj;            /* the first member: the object of the TEID of the N19mb DL tunnel, OGS_PFCP_OBJ_MBS_N19MB_TYPE */
    ogs_lnode_t         lnode;          /* in the list of all */

    uint8_t             id[OGS_PFCP_MAX_MBS_SESSION_ID_LEN];    /* MBS Session Identifier, as the SMF sent it */
    int                 id_len;
    bool                area_session_id_presence;
    uint16_t            area_session_id;

    /* The N19mb DL tunnel, when unicast transport is used: the TEID is one for all the PFCP sessions */
    ogs_pool_id_t       *teid_node;
    uint32_t            teid_raw;       /* the number of the pool */
    uint32_t            teid;           /* the TEID of the F-TEID, 0 if there is no tunnel */

    /* The low layer SSM the UPF has joined, when multicast transport is used: the packets are those with the C-TEID */
    struct {
        bool            joined;
        int             family;
        uint8_t         group[OGS_IPV6_LEN];
        uint8_t         source[OGS_IPV6_LEN];
        uint32_t        c_teid;
        ogs_sock_t      *sock;
        ogs_poll_t      *poll;
    } mc;

    ogs_list_t          assoc_list;     /* the PFCP sessions that are associated, upf_n19mb_assoc_t */
} upf_n19mb_t;

/* The MBS data that arrives for the MBS session, by the multicast group it has joined */
void upf_n19mb_mc_recv_cb(short when, ogs_socket_t fd, void *data);

/* The association of a PFCP session with an MBS session */
typedef struct upf_n19mb_assoc_s {
    ogs_lnode_t         n19mb_node;     /* in the list of the MBS session */
    ogs_lnode_t         sess_node;      /* in the list of the PFCP session */
    upf_n19mb_t         *n19mb;
    upf_sess_t          *sess;
} upf_n19mb_assoc_t;

/*
 * Brings the association of the PFCP session with MBS sessions in line with its DL PDRs that carry an MBS Session Identifier, after
 * a Session Establishment or Modification Request has been handled, and the MBS Session N4 Control Information IEs of the request.
 * The MBS Session N4 Information IEs for the response are left in the PFCP session. Returns the cause value.
 */
uint8_t upf_n19mb_sess_sync(upf_sess_t *sess,
        ogs_pfcp_tlv_mbs_session_n4_control_information_t *ctrl, int num_of_ctrl, uint16_t *offending_ie_value);

/* Ends all the associations of the PFCP session (a Session Deletion), N19DTR is left for the MBS sessions that the last one was */
void upf_n19mb_sess_remove(upf_sess_t *sess);

/* The MBS Session N4 Information IEs of the response: what the PFCP session holds for it; it is forgotten once the message is built */
void upf_n19mb_sess_fill_info(upf_sess_t *sess, ogs_pfcp_tlv_mbs_session_n4_information_t *message, int max);
void upf_n19mb_sess_clear_info(upf_sess_t *sess);

/* Whether the DL PDR receives the MBS session */
bool upf_n19mb_pdr_receives(const upf_n19mb_t *n19mb, const ogs_pfcp_pdr_t *pdr);

void upf_n19mb_final(void);

#ifdef __cplusplus
}
#endif

#endif /* UPF_MBS_N19MB_H */
