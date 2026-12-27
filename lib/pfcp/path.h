/*
 * Copyright (C) 2019-2025 by Sukchan Lee <acetcom@gmail.com>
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

#if !defined(OGS_PFCP_INSIDE) && !defined(OGS_PFCP_COMPILATION)
#error "This header cannot be included directly."
#endif

#ifndef OGS_PFCP_PATH_H
#define OGS_PFCP_PATH_H

#ifdef __cplusplus
extern "C" {
#endif

#define OGS_SETUP_PFCP_SERVER \
    do { \
        ogs_pfcp_node_t *pfcp_node = NULL; \
        \
        ogs_pfcp_self()->pfcp_sock = \
            ogs_socknode_sock_first(&ogs_pfcp_self()->pfcp_list); \
        ogs_pfcp_self()->pfcp_sock6 = \
            ogs_socknode_sock_first(&ogs_pfcp_self()->pfcp_list6); \
        \
        ogs_assert(ogs_pfcp_self()->pfcp_sock || ogs_pfcp_self()->pfcp_sock6); \
        \
        if (ogs_pfcp_self()->pfcp_sock) \
            ogs_pfcp_self()->pfcp_addr = \
                &ogs_pfcp_self()->pfcp_sock->local_addr; \
        if (ogs_pfcp_self()->pfcp_sock6) \
            ogs_pfcp_self()->pfcp_addr6 = \
                &ogs_pfcp_self()->pfcp_sock6->local_addr; \
        \
        ogs_assert(ogs_pfcp_self()->pfcp_addr || ogs_pfcp_self()->pfcp_addr6); \
        \
        ogs_list_for_each(&ogs_pfcp_self()->pfcp_peer_list, pfcp_node) \
            pfcp_node_fsm_init(pfcp_node, true); \
        \
    } while(0)

typedef struct ogs_pfcp_xact_s ogs_pfcp_xact_t;

ogs_sock_t *ogs_pfcp_server(ogs_socknode_t *node);
int ogs_pfcp_sendto(ogs_pfcp_node_t *node, ogs_pkbuf_t *pkbuf);

ogs_pkbuf_t *ogs_pfcp_recvfrom(ogs_socket_t fd, ogs_sockaddr_t *from);

ogs_pkbuf_t *ogs_pfcp_handle_echo_req(ogs_pkbuf_t *pkt);

int ogs_pfcp_send_heartbeat_request(ogs_pfcp_node_t *node,
        void (*cb)(ogs_pfcp_xact_t *xact, void *data));
int ogs_pfcp_send_heartbeat_response(ogs_pfcp_xact_t *xact);

int ogs_pfcp_cp_send_association_setup_request(ogs_pfcp_node_t *node,
        void (*cb)(ogs_pfcp_xact_t *xact, void *data));
int ogs_pfcp_cp_send_association_setup_response(ogs_pfcp_xact_t *xact,
        uint8_t cause);

int ogs_pfcp_up_send_association_setup_request(ogs_pfcp_node_t *node,
        void (*cb)(ogs_pfcp_xact_t *xact, void *data));
int ogs_pfcp_up_send_association_setup_response(ogs_pfcp_xact_t *xact,
        uint8_t cause);
int ogs_pfcp_up_send_association_update_response(ogs_pfcp_xact_t *xact,
        uint8_t cause);
int ogs_pfcp_up_send_association_release_response(ogs_pfcp_xact_t *xact,
        uint8_t cause);

void ogs_pfcp_send_gtpu(ogs_pfcp_pdr_t *pdr, ogs_pkbuf_t *sendbuf);
void ogs_pfcp_send_buffered_gtpu(ogs_pfcp_pdr_t *pdr);

/*
 * A UP function whose downlink G-PDUs of some tunnels do not go out of the GTP-U socket (the CN-TL sends the packets of a TN stream in Ethernet
 * frames) sets a hook: it gets the G-PDU, with its GTP-U header, and the TEID of the tunnel, and returns true when it has sent the packet or keeps
 * a copy for later; the packet is then freed by ogs_pfcp_send_gtpu(). false: the G-PDU goes out of the GTP-U socket.
 */
typedef bool (*ogs_pfcp_gtpu_send_hook_f)(ogs_pfcp_pdr_t *pdr, ogs_pkbuf_t *sendbuf, uint32_t teid);
void ogs_pfcp_set_gtpu_send_hook(ogs_pfcp_gtpu_send_hook_f hook);

/* The downlink G-PDU of an MBS session's FAR: one copy to the low layer SSM for FSSM and one to each remote GTP-U
 * peer for MBSU. Takes the packet, which has its GTP-U header (ogs_gtp2_encapsulate_header()); the TEID of each
 * destination is written when its copy is sent. */
void ogs_pfcp_send_g_pdu_mbs(ogs_pfcp_pdr_t *pdr, ogs_pkbuf_t *sendbuf);

int ogs_pfcp_send_end_marker(ogs_pfcp_pdr_t *pdr);

void ogs_pfcp_send_error_message(
    ogs_pfcp_xact_t *xact, uint64_t seid, uint8_t type,
    uint8_t cause_value, uint16_t offending_ie_value);

/* A Session Establishment or Session Modification Response that rejects the request because the PDR with this ID failed
 * to be created or modified: the Failed Rule ID IE names the PDR (TS 29.244 Table 7.5.3.1-1) */
void ogs_pfcp_send_error_message_failed_pdr(
    ogs_pfcp_xact_t *xact, uint64_t seid, uint8_t type,
    uint8_t cause_value, uint16_t failed_pdr_id);

#ifdef __cplusplus
}
#endif

#endif /* OGS_PFCP_PATH_H */
