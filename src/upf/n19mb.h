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

#ifndef UPF_N19MB_H
#define UPF_N19MB_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * 5GC Individual MBS traffic delivery at the UPF (TS 29.244 V19.6.0 clause 5.34.3.2): the data of a multicast MBS session, or
 * of the part of a location dependent one, received once over N19mb and replicated to the PDU sessions associated with it.
 */
typedef struct upf_n19mb_s {
    ogs_lnode_t lnode;

    ogs_pfcp_mbs_ref_t ref;

    /* unicast transport: the N19mb DL tunnel */
    ogs_pool_id_t *teid_node;
    ogs_pfcp_f_teid_t f_teid;       /* the TEID in host byte order */
    int f_teid_len;                 /* 0: no tunnel */

    /* multicast transport: the low layer SSM of the MB-UPF, joined */
    ogs_pfcp_multicast_transport_information_t multicast;
    ogs_sock_t *sock;
    ogs_poll_t *poll;

    ogs_list_t sess_list;           /* the associated PDU sessions */
} upf_n19mb_t;

/* What the response to an N4 request says of the MBS sessions */
typedef struct upf_n19mb_answer_s {
    int num;
    ogs_pfcp_mbs_n4_information_t info[OGS_PFCP_MAX_MBS_SESSION_N4];
} upf_n19mb_answer_t;

void upf_n19mb_init(void);
void upf_n19mb_final(void);

upf_n19mb_t *upf_n19mb_find(const ogs_pfcp_mbs_ref_t *ref);

/*
 * The MBS sessions that a Session Establishment or Modification Request of \p sess associates it with: checks the request and
 * makes ready the reception over N19mb, before the PDU session is changed. Returns the cause; when it is not
 * OGS_PFCP_CAUSE_REQUEST_ACCEPTED, nothing has changed. upf_n19mb_update() has to follow.
 */
uint8_t upf_n19mb_prepare(upf_sess_t *sess,
        ogs_pfcp_tlv_mbs_session_n4_control_information_t *control, ogs_pfcp_tlv_create_pdr_t *create_pdr,
        upf_n19mb_answer_t *answer, uint16_t *offending_ie_value);

/* The PDRs of \p sess have changed: it is associated with the MBS sessions of its PDRs, and no more with the others. The
 * tunnel of an MBS session without associated PDU sessions is removed. \p answer may be NULL. */
void upf_n19mb_update(upf_sess_t *sess, upf_n19mb_answer_t *answer);

/* \p sess is deleted. \p answer may be NULL. */
void upf_n19mb_release(upf_sess_t *sess, upf_n19mb_answer_t *answer);

/* A G-PDU without its GTP-U header, received at a local F-TEID: returns false, and the packet is still of the caller, when it
 * is not of an N19mb DL tunnel */
bool upf_n19mb_receive(ogs_gtp2_header_desc_t *header_desc, ogs_pkbuf_t *pkbuf);

/* The data of the MBS session for each associated PDU session. Takes the packet. */
void upf_n19mb_deliver(upf_n19mb_t *n19mb, ogs_gtp2_header_desc_t *header_desc, ogs_pkbuf_t *pkbuf);

#ifdef __cplusplus
}
#endif

#endif /* UPF_N19MB_H */
