/*
 * Copyright (C) 2019-2024 by Sukchan Lee <acetcom@gmail.com>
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

#include "ogs-pfcp.h"

bool ogs_pfcp_handle_heartbeat_request(
        ogs_pfcp_node_t *node, ogs_pfcp_xact_t *xact,
        ogs_pfcp_heartbeat_request_t *req)
{
    int rv;
    ogs_assert(node);
    ogs_assert(xact);
    ogs_assert(req);

    if (req->recovery_time_stamp.presence == 0) {
        ogs_error("No Recovery Time Stamp");
        return false;
    }

    if (node->remote_recovery == 0 ||
        node->remote_recovery == req->recovery_time_stamp.u32) {
    } else if (node->remote_recovery < req->recovery_time_stamp.u32) {
        ogs_error("Remote PFCP restarted [%u<%u] in Heartbeat REQ",
            node->remote_recovery, req->recovery_time_stamp.u32);
        node->restoration_required = true;
    } else if (node->remote_recovery > req->recovery_time_stamp.u32) {
        ogs_error("Invalid Recovery Time Stamp [%u>%u] in Heartbeat REQ",
        node->remote_recovery, req->recovery_time_stamp.u32);
    }

    node->remote_recovery = req->recovery_time_stamp.u32;

    rv = ogs_pfcp_send_heartbeat_response(xact);
    if (rv != OGS_OK) {
        ogs_error("ogs_pfcp_send_heartbeat_response() failed");
        return false;
    }

    return true;
}

bool ogs_pfcp_handle_heartbeat_response(
        ogs_pfcp_node_t *node, ogs_pfcp_xact_t *xact,
        ogs_pfcp_heartbeat_response_t *rsp)
{
    ogs_assert(node);
    ogs_assert(xact);
    ogs_assert(rsp);

    ogs_pfcp_xact_commit(xact);

    if (rsp->recovery_time_stamp.presence == 0) {
        ogs_error("No Recovery Time Stamp");
        return false;
    }

    if (node->remote_recovery == 0 ||
        node->remote_recovery == rsp->recovery_time_stamp.u32) {
    } else if (node->remote_recovery < rsp->recovery_time_stamp.u32) {
        ogs_error("Remote PFCP restarted [%u<%u] in Heartbeat RSP",
            node->remote_recovery, rsp->recovery_time_stamp.u32);
        node->restoration_required = true;
    } else if (node->remote_recovery > rsp->recovery_time_stamp.u32) {
        ogs_error("Invalid Recovery Time Stamp [%u>%u] in Heartbeat RSP",
        node->remote_recovery, rsp->recovery_time_stamp.u32);
    }

    node->remote_recovery = rsp->recovery_time_stamp.u32;

    ogs_timer_start(node->t_no_heartbeat,
            ogs_local_conf()->time.message.pfcp.no_heartbeat_duration);

    return true;
}

bool ogs_pfcp_cp_handle_association_setup_request(
        ogs_pfcp_node_t *node, ogs_pfcp_xact_t *xact,
        ogs_pfcp_association_setup_request_t *req)
{
    ogs_assert(xact);
    ogs_assert(node);
    ogs_assert(req);

    ogs_pfcp_cp_send_association_setup_response(
            xact, OGS_PFCP_CAUSE_REQUEST_ACCEPTED);

    if (req->up_function_features.presence) {
        if (req->up_function_features.data && req->up_function_features.len) {
            node->up_function_features_len =
                ogs_min(req->up_function_features.len,
                        sizeof(node->up_function_features));
            memcpy(&node->up_function_features, req->up_function_features.data,
                    node->up_function_features_len);
        }
    }

    if (node->up_function_features.ftup == 0)
        ogs_warn("F-TEID allocation/release not supported with peer %s",
                ogs_sockaddr_to_string_static(node->addr_list));

    return true;
}

bool ogs_pfcp_cp_handle_association_setup_response(
        ogs_pfcp_node_t *node, ogs_pfcp_xact_t *xact,
        ogs_pfcp_association_setup_response_t *rsp)
{
    ogs_assert(xact);
    ogs_pfcp_xact_commit(xact);

    ogs_assert(node);
    ogs_assert(rsp);

    if (rsp->up_function_features.presence) {
        if (rsp->up_function_features.data && rsp->up_function_features.len) {
            node->up_function_features_len =
                ogs_min(rsp->up_function_features.len,
                        sizeof(node->up_function_features));
            memcpy(&node->up_function_features, rsp->up_function_features.data,
                    node->up_function_features_len);
        }
    }

    if (node->up_function_features.ftup == 0)
        ogs_warn("F-TEID allocation/release not supported with peer %s",
                ogs_sockaddr_to_string_static(node->addr_list));

    return true;
}

/*
 * The association keeps what the CP function says of the (MB-)SMF set it is in, to find the other associations of the set.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 5.22.3.
 */
static void store_smf_set_id(ogs_pfcp_node_t *node, const ogs_pfcp_tlv_smf_set_id_t *smf_set_id)
{
    memset(node->smf_set_id, 0, sizeof(node->smf_set_id));
    if (smf_set_id->presence && smf_set_id->data &&
            smf_set_id->len > 1 &&              /* a spare octet, then the FQDN */
            smf_set_id->len - 1 < sizeof(node->smf_set_id)) {
        if (ogs_fqdn_parse(node->smf_set_id,
                (const char *)smf_set_id->data + 1, smf_set_id->len - 1) < 0)
            memset(node->smf_set_id, 0, sizeof(node->smf_set_id));
    }
}

static void store_cp_function_set(ogs_pfcp_node_t *node,
        const ogs_pfcp_tlv_cp_function_features_t *features,
        const ogs_pfcp_tlv_smf_set_id_t *smf_set_id)
{
    ogs_assert(node);

    memset(&node->cp_function_features, 0, sizeof(node->cp_function_features));
    if (features->presence)
        node->cp_function_features.octet5 = features->u8;

    store_smf_set_id(node, smf_set_id);

    /* the Node ID of an association with the SSET feature is the FQDN that represents the SMF set
     * Basis: 3GPP TS 29.244 V19.6.0, clause 5.22.2. */
    if (node->cp_function_features.sset && !node->smf_set_id[0] &&
            node->node_id.type == OGS_PFCP_NODE_ID_FQDN) {
        if (ogs_fqdn_parse(node->smf_set_id, node->node_id.fqdn,
                strlen(node->node_id.fqdn)) < 0)
            memset(node->smf_set_id, 0, sizeof(node->smf_set_id));
    }
}

/*
 * The association keeps the alternative PFCP entities of the (MB-)SMF: each Alternative SMF IP Address IE has an IPv4 and/or an IPv6 address
 * and the PPE flag (a preferred entity) for both. The list that the CP function gives replaces the one it gave before.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 8.2.129.
 */
static void store_alternative_smf(ogs_pfcp_node_t *node,
        const ogs_pfcp_tlv_alternative_smf_ip_address_t *ies, int num)
{
    int i;

    ogs_assert(node);

    node->num_of_alt_smf = 0;
    for (i = 0; i < num; i++) {
        const uint8_t *d = ies[i].data;
        bool v6, v4, ppe;
        int pos = 1;

        if (!ies[i].presence || !d || ies[i].len < 1)
            continue;
        v6 = d[0] & 0x01;
        v4 = d[0] & 0x02;
        ppe = d[0] & 0x04;

        if (v4 && ies[i].len >= pos + OGS_IPV4_LEN && node->num_of_alt_smf < OGS_PFCP_MAX_ALT_SMF) {
            memset(&node->alt_smf[node->num_of_alt_smf], 0, sizeof(node->alt_smf[0]));
            node->alt_smf[node->num_of_alt_smf].ip.ipv4 = 1;
            node->alt_smf[node->num_of_alt_smf].ip.len = OGS_IPV4_LEN;
            memcpy(&node->alt_smf[node->num_of_alt_smf].ip.addr, d + pos, OGS_IPV4_LEN);
            node->alt_smf[node->num_of_alt_smf].ppe = ppe;
            node->num_of_alt_smf++;
        }
        if (v4)
            pos += OGS_IPV4_LEN;
        if (v6 && ies[i].len >= pos + OGS_IPV6_LEN && node->num_of_alt_smf < OGS_PFCP_MAX_ALT_SMF) {
            memset(&node->alt_smf[node->num_of_alt_smf], 0, sizeof(node->alt_smf[0]));
            node->alt_smf[node->num_of_alt_smf].ip.ipv6 = 1;
            node->alt_smf[node->num_of_alt_smf].ip.len = OGS_IPV6_LEN;
            memcpy(node->alt_smf[node->num_of_alt_smf].ip.addr6, d + pos, OGS_IPV6_LEN);
            node->alt_smf[node->num_of_alt_smf].ppe = ppe;
            node->num_of_alt_smf++;
        }
    }
}

bool ogs_pfcp_up_handle_association_setup_request(
        ogs_pfcp_node_t *node, ogs_pfcp_xact_t *xact,
        ogs_pfcp_association_setup_request_t *req)
{
    ogs_assert(xact);
    ogs_pfcp_up_send_association_setup_response(
            xact, OGS_PFCP_CAUSE_REQUEST_ACCEPTED);

    store_cp_function_set(node, &req->cp_function_features, &req->smf_set_id);
    store_alternative_smf(node, req->alternative_smf_ip_address, OGS_ARRAY_SIZE(req->alternative_smf_ip_address));

    if (req->cp_function_features.presence) {
        ogs_pfcp_self()->cp_function_features.octet5 =
            req->cp_function_features.u8;
    }

    return true;
}

bool ogs_pfcp_up_handle_association_setup_response(
        ogs_pfcp_node_t *node, ogs_pfcp_xact_t *xact,
        ogs_pfcp_association_setup_response_t *rsp)
{
    ogs_assert(xact);
    ogs_pfcp_xact_commit(xact);

    store_cp_function_set(node, &rsp->cp_function_features, &rsp->smf_set_id);
    store_alternative_smf(node, &rsp->alternative_smf_ip_address, 1);

    if (rsp->cp_function_features.presence) {
        ogs_pfcp_self()->cp_function_features.octet5 =
            rsp->cp_function_features.u8;
    }

    return true;
}

/*
 * An SMF of a set moves its SMF Set ID, or gives its alternative PFCP entities, in a PFCP Association Update Request: the PFCP sessions it
 * serves stay, and the new SMF Set ID is the one that the UP function uses from then on to reselect an SMF for them. What the request
 * does not give is kept as it was.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 5.22.3.
 */
bool ogs_pfcp_up_handle_association_update_request(
        ogs_pfcp_node_t *node, ogs_pfcp_xact_t *xact,
        ogs_pfcp_association_update_request_t *req)
{
    int i;
    bool has_alternatives = false;

    ogs_assert(node);
    ogs_assert(xact);

    if (req->cp_function_features.presence)
        node->cp_function_features.octet5 = req->cp_function_features.u8;

    if (req->smf_set_id.presence)
        store_smf_set_id(node, &req->smf_set_id);

    for (i = 0; i < OGS_ARRAY_SIZE(req->alternative_smf_ip_address); i++)
        if (req->alternative_smf_ip_address[i].presence)
            has_alternatives = true;
    if (has_alternatives)
        store_alternative_smf(node, req->alternative_smf_ip_address, OGS_ARRAY_SIZE(req->alternative_smf_ip_address));

    ogs_pfcp_up_send_association_update_response(xact, OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    return true;
}

/* Whether the Outer Header Removal of the PDR has the GTP-U Extension Header Deletion field (octet 6) and it asks for the PDU Session Container.
 * Why: the container of an incoming packet is not stored for the packet that goes on when the SMF asks for it to be deleted.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 8.2.64. */
static bool pdr_deletes_pdu_session_container(const ogs_pfcp_pdr_t *pdr)
{
    return pdr->outer_header_removal_len >=
                (int)(offsetof(ogs_pfcp_outer_header_removal_t, gtpu_extheader_deletion) + 1) &&
           (pdr->outer_header_removal.gtpu_extheader_deletion & OGS_PFCP_PDU_SESSION_CONTAINER_TO_BE_DELETED);
}

bool ogs_pfcp_up_handle_pdr(
        ogs_pfcp_pdr_t *pdr, uint8_t type, int len,
        ogs_gtp2_header_desc_t *recvhdr, ogs_pkbuf_t *sendbuf,
        ogs_pfcp_user_plane_report_t *report)
{
    ogs_pfcp_far_t *far = NULL;

    ogs_gtp2_header_desc_t sendhdr;
    bool buffering;

    ogs_assert(sendbuf);
    ogs_assert(type);
    ogs_assert(pdr);
    ogs_assert(report);

    far = pdr->far;
    ogs_assert(far);

    buffering = false;

    memset(report, 0, sizeof(*report));

    if ((pdr->src_if == OGS_PFCP_INTERFACE_CORE &&
         pdr->src_if_type_presence == true &&
         pdr->src_if_type ==
             OGS_PFCP_3GPP_INTERFACE_TYPE_N9_FOR_ROAMING) ||
        (far->dst_if == OGS_PFCP_INTERFACE_CORE &&
         far->dst_if_type_presence == true &&
         far->dst_if_type ==
             OGS_PFCP_3GPP_INTERFACE_TYPE_N9_FOR_ROAMING)) {
    /*
     * <Home Routed Roaming>
     * - VPLMN
     * o DL
     *  PDR->src : Core/N9-for-roaming
     *  FAT->dst : Access/N3
     * o UL
     *  PDR->src : Access/N3
     *  FAT->dst : Core/N9-for-roaming
     * - HPLMN
     * o DL
     *  PDR->src : Core/N6
     *  FAT->dst : Access/N9-for-roaming
     * o UL
     *  PDR->src : Access/N9-for-roaming
     *  FAT->dst : Core/N6
     */

    /*
     * For Home Routed Roaming, when the UPF is located in the VPLMN,
     * only the TEID in the GTP header is modified. Since the TEID
     * can only exist in the Outer Header Creator during the Activation
     * process, it is not filled in at this stage.
     *
     * The TEID might be determined later due to buffering, so it is
     * filled in during the GPDU transmission stage.
     */
        ogs_pkbuf_push(sendbuf, len);

    } else {
    /*
     * <Normal>
     * o DL
     *  PDR->src : Core/N6
     *  FAT->dst : Access/N3
     * o UL
     *  PDR->src : Access/N3
     *  FAT->dst : Core/N6
     * o CP2UP
     *  PDR->src : CP-function
     *  FAT->dst : Access/N3
     * o UP2CP
     *  PDR->src : Access/N3
     *  FAT->dst : CP-function
     *
     * <Indirect>
     *  PDR->src : Access/UL-Forwarding
     *  FAT->dst : Access/DL-Forwarding
     */
        memset(&sendhdr, 0, sizeof(sendhdr));

        sendhdr.type = type;
        sendhdr.teid = far->outer_header_creation.teid;

        if (pdr->qer && pdr->qer->qfi) {
            sendhdr.pdu_type =
                OGS_GTP2_EXTENSION_HEADER_PDU_TYPE_DL_PDU_SESSION_INFORMATION;
            sendhdr.qos_flow_identifier = pdr->qer->qfi;
            /* IQFISN: "the MB-UPF shall insert the DL MBS QFI Sequence Number in the PDU Session Container";
             * a number per MBS QoS flow (TS 23.247 cl. 6.8: "the MB-UPF transmits the MBS data with the sequence
             * number for each MBS QoS Flow"), counting the packets of the flow */
            if (pdr->qer->insert_mbs_qfi_sn) {
                sendhdr.mbs_sequence_number_presence = true;
                sendhdr.mbs_sequence_number = pdr->qer->mbs_qfi_sn++;
            }
            /* PDU Set marking (TS 29.244 V19.6.0 clause 5.38.3): the PDU Set information of this packet, which the UPF has left in the QER */
            if (pdr->qer->pdu_set_marking && pdr->qer->pdu_set_mark.presence) {
                sendhdr.pdu_set.presence = true;
                sendhdr.pdu_set.end_pdu = pdr->qer->pdu_set_mark.end_pdu;
                sendhdr.pdu_set.pssn = pdr->qer->pdu_set_mark.pssn;
                sendhdr.pdu_set.psi = pdr->qer->pdu_set_mark.psi;
                sendhdr.pdu_set.psn = pdr->qer->pdu_set_mark.psn;
                sendhdr.pdu_set.pssize_presence = pdr->qer->pdu_set_mark.pssize_presence;
                sendhdr.pdu_set.pssize = pdr->qer->pdu_set_mark.pssize;
                pdr->qer->pdu_set_mark.presence = false;
            }
        } else if (pdr->src_if == OGS_PFCP_INTERFACE_ACCESS &&
                far->dst_if == OGS_PFCP_INTERFACE_ACCESS &&
                recvhdr->qos_flow_identifier &&
                !pdr_deletes_pdu_session_container(pdr)) {
/*
 * HR Indirect Forwarding (source gNB -> V-UPF -> target gNB)
 *
 * Context:
 * - Home-Routed roaming: the V-UPF is controlled by the V-SMF, which
 *   typically does not provision QER/QFI for the indirect path.
 * - During Xn/N2 handover the source gNB may forward remaining DL data
 *   to the core using UL PDU Session Information (PSC PDU type = UL).
 *
 * Goal:
 * - Preserve the PDU Session Container across the V-UPF hop and deliver
 *   it to the target gNB with PDU type = DL while keeping the same QFI.
 *
 * What we do here:
 * - If this PDR has no QER/QFI and the path is Access->Access, derive
 *   PSC fields from the received header (recvhdr).
 * - Force sendhdr.pdu_type = DL PDU Session Information.
 * - Copy recvhdr->qos_flow_identifier into sendhdr.qos_flow_identifier.
 * - The encapsulation routine will build a fresh GTP-U header and
 *   generate the PSC extension from sendhdr fields. This converts UL
 *   PSC to DL PSC and preserves the QFI for the target gNB.
 *
 * Why this is needed in HR:
 * - With OHR+OHC, the incoming GTP-U (extensions included) is removed
 *   and a new one is created. Without recreating PSC from sendhdr.*, the
 *   extension header would be lost when QER is absent on the V-UPF.
 */
            sendhdr.pdu_type =
                OGS_GTP2_EXTENSION_HEADER_PDU_TYPE_DL_PDU_SESSION_INFORMATION;
            sendhdr.qos_flow_identifier = recvhdr->qos_flow_identifier;
        }

        /* MBS data over N19mb keeps the QFI of its flow, unless a QER names the QFI of the associated flow, and its sequence number.
         * Basis: 3GPP TS 29.244 V19.6.0, clause 5.34.3.2. */
        if (pdr->mbs.presence && recvhdr && !pdr_deletes_pdu_session_container(pdr)) {
            if (!sendhdr.qos_flow_identifier && recvhdr->qos_flow_identifier) {
                sendhdr.pdu_type =
                    OGS_GTP2_EXTENSION_HEADER_PDU_TYPE_DL_PDU_SESSION_INFORMATION;
                sendhdr.qos_flow_identifier = recvhdr->qos_flow_identifier;
            }
            if (sendhdr.qos_flow_identifier && recvhdr->mbs_sequence_number_presence) {
                sendhdr.mbs_sequence_number_presence = true;
                sendhdr.mbs_sequence_number = recvhdr->mbs_sequence_number;
            }
        }

        /* A data forwarding tunnel through the UPF carries the MBS QFI SN of the packet on unchanged, as the N19mb path does.
         * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.3.5. */
        if (pdr->src_if == OGS_PFCP_INTERFACE_ACCESS &&
                far->dst_if == OGS_PFCP_INTERFACE_ACCESS &&
                recvhdr && recvhdr->mbs_sequence_number_presence &&
                sendhdr.qos_flow_identifier &&
                !sendhdr.mbs_sequence_number_presence &&
                !pdr_deletes_pdu_session_container(pdr)) {
            sendhdr.mbs_sequence_number_presence = true;
            sendhdr.mbs_sequence_number = recvhdr->mbs_sequence_number;
        }

        if (recvhdr) {
            /*
             * Issue #2584
             * Discussion #2477
             *
             * Forward PDCP Number via Indirect Tunnel during Handover
             */
            if (recvhdr->pdcp_number_presence == true) {
                sendhdr.pdcp_number_presence = recvhdr->pdcp_number_presence;
                sendhdr.pdcp_number = recvhdr->pdcp_number;
            }

            if (recvhdr->udp.presence == true) {
                sendhdr.udp.presence = recvhdr->udp.presence;
                sendhdr.udp.port = recvhdr->udp.port;
            }
        }

        ogs_gtp2_encapsulate_header(&sendhdr, sendbuf);

        ogs_trace("ENCAP GTP-U[%d], TEID[0x%x]", sendhdr.type, sendhdr.teid);
    }

    /* MBSU: a remote GTP-U peer is a destination of the FAR as the low layer SSM node is */
    if (!far->gnode && !((far->apply_action & OGS_PFCP_APPLY_ACTION_MBSU) &&
                         !ogs_list_empty(&far->mbs_unicast_list))) {

        buffering = true;

    } else {
        if (far->apply_action & OGS_PFCP_APPLY_ACTION_FORW) {

            ogs_pfcp_send_gtpu(pdr, sendbuf);

        } else if (far->apply_action & OGS_PFCP_APPLY_ACTION_BUFF) {

            buffering = true;

        } else if (far->apply_action &
                (OGS_PFCP_APPLY_ACTION_FSSM | OGS_PFCP_APPLY_ACTION_MBSU)) {
            /* Forward packet: to the low layer SSM (FSSM) and to the remote GTP-U peers (MBSU) */
            ogs_pfcp_send_g_pdu_mbs(pdr, sendbuf);
        } else {
            ogs_error("Not implemented = %d", far->apply_action);
            ogs_pkbuf_free(sendbuf);
        }
    }

    if (buffering == true) {

        if (far->num_of_buffered_gtpu == 0) {
            /* Only the first time a packet is buffered,
             * it reports downlink notifications. */
            report->type.downlink_data_report = 1;
        }

        if (far->num_of_buffered_gtpu < OGS_MAX_NUM_OF_GTPU_BUFFER) {
            far->buffered_gtpu_pdr_id[far->num_of_buffered_gtpu] = pdr->id;
            far->buffered_gtpu[far->num_of_buffered_gtpu++] = sendbuf;
        } else {
            ogs_pkbuf_free(sendbuf);
        }
    }

    return true;
}

bool ogs_pfcp_up_handle_error_indication(
        ogs_pfcp_far_t *far, ogs_pfcp_user_plane_report_t *report)
{
    uint16_t len;

    ogs_assert(far);
    ogs_assert(far->hash.f_teid.len);

    ogs_assert(report);

    memset(report, 0, sizeof(*report));

    /* Remove TEID size, Only use ADDR size */
    len = far->hash.f_teid.len - 4;

    report->error_indication.remote_f_teid_len = 5 + len;
    report->error_indication.remote_f_teid.teid =
        htobe32(far->hash.f_teid.key.teid);
    if (len == OGS_IPV4_LEN) {
        report->error_indication.remote_f_teid.ipv4 = 1;
        memcpy(&report->error_indication.remote_f_teid.addr,
            far->hash.f_teid.key.addr,
            ogs_min(sizeof(report->error_indication.remote_f_teid.addr), len));
    } else if (len == OGS_IPV6_LEN) {
        report->error_indication.remote_f_teid.ipv6 = 1;
        memcpy(report->error_indication.remote_f_teid.addr6,
            far->hash.f_teid.key.addr,
            ogs_min(sizeof(report->error_indication.remote_f_teid.addr6), len));
    } else {
        ogs_error("Invalid Length [%d]", len);
        return false;
    }

    report->type.error_indication_report = 1;

    return true;
}

/* The Protocol Description IE of the PDI of a PDR (TS 29.244 V19.6.0 table 7.5.2.2-7): what the UP function needs to identify PDU Sets */
static void handle_protocol_description(
        ogs_pfcp_pdr_t *pdr, ogs_pfcp_tlv_protocol_description_t *message)
{
    int i;

    memset(&pdr->protocol_description, 0, sizeof(pdr->protocol_description));
    if (!message->presence)
        return;

    pdr->protocol_description.presence = true;
    if (message->transport_protocol.presence && message->transport_protocol.len >= 1)
        pdr->protocol_description.transport_protocol = ((uint8_t *)message->transport_protocol.data)[0] & 0x0f;
    /* several RTP Header Extension Information IEs may be present: the first one is the one for PDU Set identification (note 4) */
    if (message->rtp_header_extension_information.presence &&
            message->rtp_header_extension_information.rtp_header_extension_type.presence &&
            message->rtp_header_extension_information.rtp_header_extension_type.len >= 1 &&
            message->rtp_header_extension_information.rtp_header_extension_id.presence &&
            message->rtp_header_extension_information.rtp_header_extension_id.len >= 1) {
        pdr->protocol_description.rtp_he_type =
            ((uint8_t *)message->rtp_header_extension_information.rtp_header_extension_type.data)[0];
        pdr->protocol_description.rtp_he_id =
            ((uint8_t *)message->rtp_header_extension_information.rtp_header_extension_id.data)[0];
    }
    if (message->rtp_payload_information.presence) {
        for (i = 0; i < OGS_ARRAY_SIZE(message->rtp_payload_information.rtp_payload_type); i++) {
            if (!message->rtp_payload_information.rtp_payload_type[i].presence)
                break;
            if (message->rtp_payload_information.rtp_payload_type[i].len >= 1)
                pdr->protocol_description.payload_type[pdr->protocol_description.num_of_payload_type++] =
                    ((uint8_t *)message->rtp_payload_information.rtp_payload_type[i].data)[0] & 0x7f;
        }
        if (message->rtp_payload_information.rtp_payload_format.presence &&
                message->rtp_payload_information.rtp_payload_format.len >= 1)
            pdr->protocol_description.payload_format =
                ((uint8_t *)message->rtp_payload_information.rtp_payload_format.data)[0];
    }
}

/*
 * The Flow Descriptions of the SDF Filters of a PDI can be compiled. Nothing is changed: a request that is
 * refused for one has to leave the PFCP session as it was. Returns OGS_OK, or OGS_ERROR for the first filter
 * whose Flow Description is not valid (TS 29.244 cl. 7.6.8: semantically incorrect).
 */
int ogs_pfcp_check_sdf_filters(const ogs_pfcp_tlv_pdi_t *pdi)
{
    int i, len;

    ogs_assert(pdi);

    for (i = 0; i < OGS_MAX_NUM_OF_FLOW_IN_PDR; i++) {
        ogs_pfcp_sdf_filter_t sdf_filter;
        ogs_ipfw_rule_t ipfw;
        char *flow_description;
        int rv;

        if (pdi->sdf_filter[i].presence == 0)
            break;

        len = ogs_pfcp_parse_sdf_filter(&sdf_filter, (ogs_tlv_octet_t *)&pdi->sdf_filter[i]);
        if (pdi->sdf_filter[i].len != len || !sdf_filter.fd)
            continue;   /* the handlers skip these */

        flow_description = ogs_calloc(1, sdf_filter.flow_description_len + 1);
        ogs_assert(flow_description);
        ogs_cpystrn(flow_description, sdf_filter.flow_description, sdf_filter.flow_description_len + 1);
        rv = ogs_ipfw_compile_rule(&ipfw, flow_description);
        ogs_free(flow_description);
        if (rv != OGS_OK)
            return OGS_ERROR;
    }

    return OGS_OK;
}

/*
 * The IP Multicast Addressing Info IEs of a request are valid when each address and each source specific address of them decodes
 * (the flags of the IE and its length agree).
 * Basis: 3GPP TS 29.244 V19.6.0, clause 8.2.137.
 */
static int check_ip_multicast_addressing_info(
        const ogs_pfcp_tlv_ip_multicast_addressing_info_within_pfcp_session_establishment_request_t *info,
        uint8_t *cause_value, uint16_t *offending_ie_value)
{
    int i, j;
    ogs_pfcp_decoded_ip_multicast_address_t group;
    ogs_pfcp_decoded_source_ip_address_t source;

    for (i = 0; i < OGS_PFCP_MAX_NUM_OF_IP_MULTICAST_FLOW; i++) {
        if (!info[i].presence)
            continue;

        if (info[i].ip_multicast_address.presence &&
            ogs_pfcp_parse_ip_multicast_address(
                &group, &info[i].ip_multicast_address) < 0) {
            *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
            *offending_ie_value = OGS_PFCP_IP_MULTICAST_ADDRESS_TYPE;
            return OGS_ERROR;
        }

        for (j = 0; j < OGS_PFCP_MAX_NUM_OF_IP_MULTICAST_SOURCE; j++) {
            if (info[i].source_ip_address[j].presence &&
                ogs_pfcp_parse_source_ip_address(
                    &source, &info[i].source_ip_address[j]) < 0) {
                *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
                *offending_ie_value = OGS_PFCP_SOURCE_IP_ADDRESS_TYPE;
                return OGS_ERROR;
            }
        }
    }

    return OGS_OK;
}

/*
 * The Activate Predefined Rules IEs of a Create PDR or an Update PDR IE name pre-defined PDRs that have to be configured in the UP
 * function: a name that is not configured refuses the request.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 5.19.
 */
static int check_activate_predefined_rules(
        const ogs_pfcp_tlv_activate_predefined_rules_t *ies, int num_of_ies,
        uint8_t *cause_value, uint16_t *offending_ie_value)
{
    int i;

    for (i = 0; i < num_of_ies; i++) {
        char *name = NULL;
        bool found;

        if (!ies[i].presence)
            continue;

        name = ogs_strndup(ies[i].data, ies[i].len);
        ogs_assert(name);
        found = ogs_pfcp_predefined_pdr_find(name) != NULL;
        if (!found)
            ogs_error("The pre-defined PDR [%s] is not configured", name);
        ogs_free(name);

        if (!found) {
            *cause_value = OGS_PFCP_CAUSE_RULE_CREATION_MODIFICATION_FAILURE;
            *offending_ie_value = OGS_PFCP_ACTIVATE_PREDEFINED_RULES_TYPE;
            return OGS_ERROR;
        }
    }

    return OGS_OK;
}

/* The pre-defined PDRs that a PDR activates are the ones of the IEs of the request; a Create PDR IE has the whole list */
static void store_activate_predefined_rules(ogs_pfcp_pdr_t *pdr,
        const ogs_pfcp_tlv_activate_predefined_rules_t *ies, int num_of_ies)
{
    int i;

    for (i = 0; i < num_of_ies; i++) {
        char *name = NULL;

        if (!ies[i].presence)
            continue;

        name = ogs_strndup(ies[i].data, ies[i].len);
        ogs_assert(name);
        if (!ogs_pfcp_pdr_activate_predefined_rules(pdr, name))
            ogs_warn("PDR[%d] does not take the pre-defined PDR [%s]", pdr->id, name);
        ogs_free(name);
    }
}

/*
 * The IP multicast address(es) of a request replace the ones the PDR had, no part of the earlier ones stays; each IE of the request
 * is one flow of the PDR, with its source specific addresses. The addresses are kept in the slots of the structures of
 * the types (an IPv6 address apart from an IPv4 address), as the encoders read them. The IEs are valid (check_ip_multicast_addressing_info()).
 * Basis: 3GPP TS 29.244 V19.6.0, clause 7.5.4.2.
 */
static void store_ip_multicast_addressing_info(ogs_pfcp_pdr_t *pdr,
        const ogs_pfcp_tlv_ip_multicast_addressing_info_within_pfcp_session_establishment_request_t *info)
{
    int i, j;
    bool replaced = false;

    ogs_assert(pdr);
    ogs_assert(info);

    for (i = 0; i < OGS_PFCP_MAX_NUM_OF_IP_MULTICAST_FLOW; i++) {
        ogs_pfcp_ip_multicast_addressing_info_t *flow = NULL;

        if (!info[i].presence)
            continue;

        if (!replaced) {
            ogs_pfcp_pdr_clear_ip_multicast_addressing_info(pdr);
            replaced = true;
        }

        flow = ogs_pfcp_pdr_add_ip_multicast_addressing_info(pdr);
        if (!flow)
            return;

        if (info[i].ip_multicast_address.presence) {
            ogs_pfcp_decoded_ip_multicast_address_t group;
            ogs_pfcp_ip_multicast_address_t *address =
                &flow->ip_multicast_address;

            if (ogs_pfcp_parse_ip_multicast_address(
                    &group, &info[i].ip_multicast_address) < 0)
                continue;

            address->a = group.any;
            address->r = group.range;
            if (group.start.ipv4) {
                address->v4 = 1;
                address->s_ipv4_addr = group.start.addr;
            }
            if (group.start.ipv6) {
                address->v6 = 1;
                memcpy(address->s_ipv6_addr, group.start.addr6, OGS_IPV6_LEN);
            }
            if (group.range && group.end.ipv4)
                address->e_ipv4_addr = group.end.addr;
            if (group.range && group.end.ipv6)
                memcpy(address->e_ipv6_addr, group.end.addr6, OGS_IPV6_LEN);

            flow->ip_multicast_address_len = info[i].ip_multicast_address.len;
        }

        for (j = 0; j < OGS_PFCP_MAX_NUM_OF_IP_MULTICAST_SOURCE; j++) {
            ogs_pfcp_decoded_source_ip_address_t source;
            ogs_pfcp_source_ip_address_t *address = NULL;

            if (!info[i].source_ip_address[j].presence)
                continue;

            if (ogs_pfcp_parse_source_ip_address(
                    &source, &info[i].source_ip_address[j]) < 0)
                continue;

            address = &flow->source_ip_address[
                        flow->num_of_source_ip_address].addr;
            if (source.addr.ipv4) {
                address->v4 = 1;
                address->ipv4_addr = source.addr.addr;
            }
            if (source.addr.ipv6) {
                address->v6 = 1;
                memcpy(address->ipv6_addr, source.addr.addr6, OGS_IPV6_LEN);
            }
            if (source.has_mask_prefix_len) {
                address->mpl = 1;
                address->mask_prefix_len = source.mask_prefix_len;
            }

            flow->source_ip_address[
                flow->num_of_source_ip_address].len =
                    info[i].source_ip_address[j].len;
            flow->num_of_source_ip_address++;
        }
    }
}

ogs_pfcp_pdr_t *ogs_pfcp_handle_create_pdr(ogs_pfcp_sess_t *sess,
        ogs_pfcp_tlv_create_pdr_t *message,
        ogs_pfcp_sereq_flags_t *sereq_flags,
        uint8_t *cause_value, uint16_t *offending_ie_value)
{
    ogs_pfcp_pdr_t *pdr = NULL;
    ogs_pfcp_far_t *far = NULL;
    ogs_pfcp_urr_t *urr = NULL;
    ogs_pfcp_qer_t *qer = NULL;
    int i, len;
    int rv;

    ogs_assert(sess);
    ogs_assert(message);

    if (message->presence == 0)
        return NULL;

    if (message->pdr_id.presence == 0) {
        ogs_error("No PDR-ID");
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
        *offending_ie_value = OGS_PFCP_PDR_ID_TYPE;
        return NULL;
    }

    if (message->far_id.presence == 0) {
        ogs_error("No FAR-ID");
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
        *offending_ie_value = OGS_PFCP_FAR_ID_TYPE;
        return NULL;
    }

    if (message->pdi.presence == 0) {
        ogs_error("No PDI in PDR");
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
        *offending_ie_value = OGS_PFCP_PDI_TYPE;
        return NULL;
    }

    if (message->pdi.source_interface.presence == 0) {
        ogs_error("No Source Interface in PDI");
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
        *offending_ie_value = OGS_PFCP_SOURCE_INTERFACE_TYPE;
        return NULL;
    }

    if (check_ip_multicast_addressing_info(
            message->pdi.ip_multicast_addressing_info,
            cause_value, offending_ie_value) != OGS_OK ||
        check_ip_multicast_addressing_info(
            message->ip_multicast_addressing_info,
            cause_value, offending_ie_value) != OGS_OK) {
        ogs_error("The IP Multicast Addressing Info of the PDR is not valid");
        return NULL;
    }

    if (message->pdi.local_f_teid.presence) {
        ogs_pfcp_f_teid_t f_teid;

        memcpy(&f_teid, message->pdi.local_f_teid.data,
                ogs_min(sizeof(f_teid), message->pdi.local_f_teid.len));
        if (f_teid.ipv4 == 0 && f_teid.ipv6 == 0) {
            ogs_error("One of the IPv4 and IPv6 flags should be 1 "
                        "in the local F-TEID");
            *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
            *offending_ie_value = OGS_PFCP_F_TEID_TYPE;
            return NULL;
        }

        if (f_teid.ch == 0) {
            if (sereq_flags && sereq_flags->restoration_indication == 1) {
                f_teid.teid = be32toh(f_teid.teid);
                if (ogs_pfcp_object_find_by_teid(f_teid.teid)) {
                    ogs_error("TEID:%x had already been allocated", f_teid.teid);
                    *cause_value = OGS_PFCP_CAUSE_INVALID_F_TEID_ALLOCATION_OPTION;
                    *offending_ie_value = OGS_PFCP_F_TEID_TYPE;
                    return NULL;
                }
            }
        }
    }

    for (i = 0; i < OGS_ARRAY_SIZE(message->urr_id); i++) {
        if (message->urr_id[i].presence) {
            if (!(message->urr_id[i].u32 > 0 &&
                    message->urr_id[i].u32 <= OGS_MAX_NUM_OF_URR)) {
                ogs_error("Invalid URR-ID %u (valid range: 1..%d) "
                        "in PFCP message",
                        message->urr_id[i].u32, OGS_MAX_NUM_OF_URR);
                *cause_value = OGS_PFCP_CAUSE_NO_RESOURCES_AVAILABLE;
                *offending_ie_value = OGS_PFCP_URR_ID_TYPE;
                return NULL;
            }
        }
    }

    if (check_activate_predefined_rules(message->activate_predefined_rules,
            OGS_ARRAY_SIZE(message->activate_predefined_rules),
            cause_value, offending_ie_value) != OGS_OK)
        return NULL;

    pdr = ogs_pfcp_pdr_find_or_add(sess, message->pdr_id.u16);
    if (!pdr) {
        ogs_error("ogs_pfcp_pdr_find_or_add() failed");
        *cause_value = OGS_PFCP_CAUSE_NO_RESOURCES_AVAILABLE;
        *offending_ie_value = OGS_PFCP_PDR_ID_TYPE;
        return NULL;
    }

    while (pdr->num_of_predefined_rules)
        ogs_pfcp_pdr_deactivate_predefined_rules(pdr, pdr->predefined_rules_name[0]);
    store_activate_predefined_rules(pdr,
            message->activate_predefined_rules,
            OGS_ARRAY_SIZE(message->activate_predefined_rules));

    if (message->precedence.presence) {
        ogs_pfcp_pdr_reorder_by_precedence(pdr, message->precedence.u32);
        pdr->precedence = message->precedence.u32;
    }

    pdr->src_if = message->pdi.source_interface.u8;

    if (message->pdi.source_interface_type.presence) {
        pdr->src_if_type_presence = true;
        pdr->src_if_type = message->pdi.source_interface_type.u8;
    }

    /* PRIUEAI bit 1, PRIN19I bit 2, PRIN6I bit 3, DCARONI bit 4 of the Packet Replication and Detection Carry-On Information */
    memset(&pdr->carry_on, 0, sizeof(pdr->carry_on));
    if (message->packet_replication_and_detection_carry_on_information.presence &&
        message->packet_replication_and_detection_carry_on_information.len >= 1) {
        uint8_t flags = *((uint8_t *)message->packet_replication_and_detection_carry_on_information.data);

        pdr->carry_on.presence = true;
        pdr->carry_on.priueai = flags & 0x01;
        pdr->carry_on.prin19i = flags & 0x02;
        pdr->carry_on.prin6i = flags & 0x04;
        pdr->carry_on.dcaroni = flags & 0x08;
    }

    ogs_pfcp_rule_remove_all(pdr);

    for (i = 0; i < ogs_min(OGS_ARRAY_SIZE(message->pdi.sdf_filter),
                OGS_MAX_NUM_OF_FLOW_IN_PDR); i++) {
        ogs_pfcp_sdf_filter_t sdf_filter;
        ogs_pfcp_rule_t *rule = NULL;
        ogs_pfcp_rule_t *oppsite_direction_rule = NULL;

        if (message->pdi.sdf_filter[i].presence == 0)
            break;

        len = ogs_pfcp_parse_sdf_filter(
                &sdf_filter, &message->pdi.sdf_filter[i]);
        if (message->pdi.sdf_filter[i].len != len) {
            ogs_error("Invalid SDF Filter");
            ogs_pfcp_mpx_free(sdf_filter.mpx, sdf_filter.num_of_mpx);
            break;
        }

        /* Check Previous SDF Filter ID */
        if (sdf_filter.bid) {
            oppsite_direction_rule = ogs_pfcp_rule_find_by_sdf_filter_id(
                        sess, sdf_filter.sdf_filter_id);
        }

        if (!oppsite_direction_rule && !sdf_filter.fd) {
            ogs_error("Not Supported SDF Filter [Flags:0x%x, Len:%d]",
                    sdf_filter.flags, message->pdi.sdf_filter[i].len);
            ogs_log_hexdump(OGS_LOG_ERROR,
                    message->pdi.sdf_filter[i].data,
                    message->pdi.sdf_filter[i].len);
            ogs_pfcp_mpx_free(sdf_filter.mpx, sdf_filter.num_of_mpx);
            continue;
        }

        rule = ogs_pfcp_rule_add(pdr);
        ogs_assert(rule);

        /* Set All Flags (SMMII, BID, FL, SPI, TTC, FD) */
        rule->flags = sdf_filter.flags;
        /* the rule owns the (S)RTP Multiplexed Media Identification Information of the filter */
        rule->num_of_mpx = sdf_filter.num_of_mpx;
        rule->mpx = sdf_filter.mpx;
        sdf_filter.mpx = NULL;

        if (oppsite_direction_rule) {
            /* Copy oppsite direction rule and Swap */
            memcpy(&rule->ipfw, &oppsite_direction_rule->ipfw,
                    sizeof(rule->ipfw));
            ogs_ipfw_rule_swap(&rule->ipfw);
        }

        /* If BID, Store SDF Filter ID */
        if (rule->bid)
            rule->sdf_filter_id = sdf_filter.sdf_filter_id;

        /* If FD, Apply Flow-Description to the RULE */
        if (rule->fd) {
            char *flow_description = NULL;

            flow_description = ogs_calloc(
                    1, sdf_filter.flow_description_len+1);
            ogs_assert(flow_description);
            ogs_cpystrn(flow_description,
                    sdf_filter.flow_description,
                    sdf_filter.flow_description_len+1);

            rv = ogs_ipfw_compile_rule(&rule->ipfw, flow_description);

            /* A semantically invalid value refuses the request (TS 29.244 V19.6.0 clause 7.6.8) */
            if (rv != OGS_OK) {
                ogs_error("Invalid Flow Description in the SDF Filter [%s]",
                        flow_description);
                ogs_free(flow_description);
                ogs_pfcp_rule_remove(rule);
                *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
                *offending_ie_value = OGS_PFCP_SDF_FILTER_TYPE;
                return NULL;
            }

            ogs_free(flow_description);
/*
 *
 * TS29.244 Ch 5.2.1A.2A
 *
 * The UP function shall apply the SDF filter based on the Source Interface
 * of the PDR as follows (see also clause 8.2.5):
 *
 * - when the Source Interface is CORE, this indicates that the filter is
 *   for downlink data flow, so the UP function shall apply
 *   the Flow Description as is;
 *
 * - when the Source Interface is ACCESS, this indicates that the filter is
 *   for uplink data flow, so the UP function shall swap the source and
 *   destination address/port in the Flow Description;
 *
 * - when the Source Interface is CP-function or SGi-LAN,
 *   the UP function shall use the Flow Description as is.
 *
 *
 * Refer to lib/ipfw/ogs-ipfw.h
 * Issue #338
 *
 * <DOWNLINK>
 * GX : permit out from <P-CSCF_RTP_IP> <P-CSCF_RTP_PORT> to <UE_IP> <UE_PORT>
 * RULE : Source <P-CSCF_RTP_IP> <P-CSCF_RTP_PORT> Destination <UE_IP> <UE_PORT>
 *
 * <UPLINK>
 * GX : permit out from <P-CSCF_RTP_IP> <P-CSCF_RTP_PORT> to <UE_IP> <UE_PORT>
 * RULE : Source <UE_IP> <UE_PORT> Destination <P-CSCF_RTP_IP> <P-CSCF_RTP_PORT>
 */

            /* Uplink data flow */
            if (pdr->src_if == OGS_PFCP_INTERFACE_ACCESS)
                ogs_ipfw_rule_swap(&rule->ipfw);
        }
    }

    if (pdr->dnn) {
        ogs_free(pdr->dnn);
        pdr->dnn = NULL;
    }

    if (message->pdi.network_instance.presence) {
        char dnn[OGS_MAX_DNN_LEN+1];

        if (ogs_fqdn_parse(dnn, message->pdi.network_instance.data,
            ogs_min(message->pdi.network_instance.len, OGS_MAX_DNN_LEN)) > 0) {
            pdr->dnn = ogs_strdup(dnn);
            ogs_assert(pdr->dnn);
        } else {
            ogs_error("Invalid pdi.network_instance [%d]",
                    message->pdi.network_instance.len);
            ogs_log_hexdump(OGS_LOG_ERROR,
                    message->pdi.network_instance.data,
                    message->pdi.network_instance.len);
        }
    }

    pdr->chid = false;
    pdr->choose_id = 0;

    memset(&pdr->f_teid, 0, sizeof(pdr->f_teid));
    pdr->f_teid_len = 0;

    if (message->pdi.local_f_teid.presence) {
        if (!message->pdi.local_f_teid.len) {
            ogs_error("No F-TEID LEN");
            *cause_value = OGS_PFCP_CAUSE_INVALID_LENGTH;
            *offending_ie_value = OGS_PFCP_F_TEID_TYPE;
            return NULL;
        }
        pdr->f_teid_len =
            ogs_min(message->pdi.local_f_teid.len, sizeof(pdr->f_teid));
        memcpy(&pdr->f_teid, message->pdi.local_f_teid.data, pdr->f_teid_len);

        if (!pdr->f_teid.ipv4 && !pdr->f_teid.ipv6) {
            ogs_error("Invalid F-TEID ");
            *cause_value = OGS_PFCP_CAUSE_INVALID_F_TEID_ALLOCATION_OPTION;
            *offending_ie_value = OGS_PFCP_F_TEID_TYPE;
            return NULL;
        }

        pdr->f_teid.teid = be32toh(pdr->f_teid.teid);
    }

    pdr->qfi = 0;

    if (message->pdi.qfi.presence) {
        pdr->qfi = message->pdi.qfi.u8;
    }

    /* The PDR of a PFCP session associated with an MBS session names it in its PDI, whose data it receives over N19mb.
     * Basis: 3GPP TS 29.244 V19.6.0, clause 5.34.3.2. */
    memset(&pdr->mbs, 0, sizeof(pdr->mbs));

    if (message->pdi.mbs_session_identifier.presence) {
        ogs_pfcp_mbs_session_identifier_t mbs_session_identifier;

        if (message->pdi.mbs_session_identifier.len > sizeof(pdr->mbs.id) ||
            ogs_pfcp_parse_mbs_session_identifier(&mbs_session_identifier, &message->pdi.mbs_session_identifier) < 0) {
            ogs_error("Invalid MBS Session Identifier in PDI");
            *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
            *offending_ie_value = OGS_PFCP_MBS_SESSION_IDENTIFIER_TYPE;
            return NULL;
        }
        if (message->pdi.area_session_id.presence && message->pdi.area_session_id.len != sizeof(pdr->mbs.area_session_id)) {
            ogs_error("Invalid Area Session ID in PDI");
            *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
            *offending_ie_value = OGS_PFCP_AREA_SESSION_ID_TYPE;
            return NULL;
        }

        pdr->mbs.presence = true;
        pdr->mbs.id_len = message->pdi.mbs_session_identifier.len;
        memcpy(pdr->mbs.id, message->pdi.mbs_session_identifier.data, pdr->mbs.id_len);
        if (message->pdi.area_session_id.presence) {
            pdr->mbs.area_session_id_presence = true;
            memcpy(&pdr->mbs.area_session_id, message->pdi.area_session_id.data, sizeof(pdr->mbs.area_session_id));
            pdr->mbs.area_session_id = be16toh(pdr->mbs.area_session_id);
        }
    }

    handle_protocol_description(pdr, &message->pdi.protocol_description);

    memset(&pdr->ue_ip_addr, 0, sizeof(pdr->ue_ip_addr));
    pdr->ue_ip_addr_len = 0;

    if (message->pdi.ue_ip_address.presence) {
        pdr->ue_ip_addr_len =
            ogs_min(message->pdi.ue_ip_address.len, sizeof(pdr->ue_ip_addr));
        memcpy(&pdr->ue_ip_addr, message->pdi.ue_ip_address.data,
                pdr->ue_ip_addr_len);
    }

    for (i = 0; i < OGS_MAX_NUM_OF_FRAMED_ROUTES_IN_PDI; i++) {
        if (!pdr->ipv4_framed_routes || !pdr->ipv4_framed_routes[i])
            break;
        ogs_free(pdr->ipv4_framed_routes[i]);
        pdr->ipv4_framed_routes[i] = NULL;
    }

    for (i = 0; i < OGS_MAX_NUM_OF_FRAMED_ROUTES_IN_PDI; i++) {
        if (!pdr->ipv6_framed_routes || !pdr->ipv6_framed_routes[i])
            break;
        ogs_free(pdr->ipv6_framed_routes[i]);
        pdr->ipv6_framed_routes[i] = NULL;
    }

    for (i = 0; i < OGS_MAX_NUM_OF_FRAMED_ROUTES_IN_PDI; i++) {
        char *route;

        if (!message->pdi.framed_route[i].presence)
            break;

        if (!pdr->ipv4_framed_routes) {
            pdr->ipv4_framed_routes = ogs_calloc(
                    OGS_MAX_NUM_OF_FRAMED_ROUTES_IN_PDI, sizeof(pdr->ipv4_framed_routes[0]));
            ogs_assert(pdr->ipv4_framed_routes);
        }
        route = ogs_malloc(message->pdi.framed_route[i].len + 1);
        ogs_assert(route);
        memcpy(route, message->pdi.framed_route[i].data,
               message->pdi.framed_route[i].len);
        route[message->pdi.framed_route[i].len] = '\0';
        pdr->ipv4_framed_routes[i] = route;
    }

    for (i = 0; i < OGS_MAX_NUM_OF_FRAMED_ROUTES_IN_PDI; i++) {
        char *route;

        if (!message->pdi.framed_ipv6_route[i].presence)
            break;

        if (!pdr->ipv6_framed_routes) {
            pdr->ipv6_framed_routes = ogs_calloc(
                    OGS_MAX_NUM_OF_FRAMED_ROUTES_IN_PDI, sizeof(pdr->ipv6_framed_routes[0]));
            ogs_assert(pdr->ipv6_framed_routes);
        }
        route = ogs_malloc(message->pdi.framed_ipv6_route[i].len + 1);
        ogs_assert(route);
        memcpy(route, message->pdi.framed_ipv6_route[i].data,
               message->pdi.framed_ipv6_route[i].len);
        route[message->pdi.framed_ipv6_route[i].len] = '\0';
        pdr->ipv6_framed_routes[i] = route;
    }

    memset(&pdr->outer_header_removal, 0, sizeof(pdr->outer_header_removal));
    pdr->outer_header_removal_len = 0;

    if (message->outer_header_removal.presence) {
        pdr->outer_header_removal_len =
            ogs_min(message->outer_header_removal.len,
                    sizeof(pdr->outer_header_removal));
        memcpy(&pdr->outer_header_removal, message->outer_header_removal.data,
                pdr->outer_header_removal_len);
    }

    pdr->far = NULL;

    if (message->far_id.presence) {
        far = ogs_pfcp_far_find_or_add(sess, message->far_id.u32);
        if (!far) {
            ogs_error("ogs_pfcp_far_find_or_add() failed");
            *cause_value = OGS_PFCP_CAUSE_NO_RESOURCES_AVAILABLE;
            *offending_ie_value = OGS_PFCP_FAR_ID_TYPE;
            return NULL;
        }
        ogs_pfcp_pdr_associate_far(pdr, far);
    }

    for (i = 0; i < OGS_ARRAY_SIZE(pdr->urr); i++)
        pdr->urr[i] = NULL;
    pdr->num_of_urr = 0;
    for (i = 0; i < OGS_ARRAY_SIZE(message->urr_id); i++) {
        if (message->urr_id[i].presence) {
            urr = ogs_pfcp_urr_find_or_add(sess, message->urr_id[i].u32);
            if (!urr) {
                ogs_error("ogs_pfcp_urr_find_or_add() failed");
                *cause_value = OGS_PFCP_CAUSE_NO_RESOURCES_AVAILABLE;
                *offending_ie_value = OGS_PFCP_URR_ID_TYPE;
                return NULL;
            }
            ogs_pfcp_pdr_associate_urr(pdr,urr);
        }
    }

    pdr->qer = NULL;
    ogs_pfcp_pdr_clear_more_qers(pdr);

    /* The QER IDs are the list of the QERs of the PDR, as many as the IEs: no number is set, the session holds the QERs that they name.
     * Basis: 3GPP TS 29.244 V19.6.0, clause 7.5.2.2. */
    for (i = 0; i < OGS_ARRAY_SIZE(message->qer_id); i++) {
        if (!message->qer_id[i].presence)
            continue;
        qer = ogs_pfcp_qer_find_or_add(sess, message->qer_id[i].u32);
        if (!qer) {
            ogs_error("ogs_pfcp_qer_find_or_add() failed");
            *cause_value = OGS_PFCP_CAUSE_NO_RESOURCES_AVAILABLE;
            *offending_ie_value = OGS_PFCP_QER_ID_TYPE;
            return NULL;
        }
        if (!pdr->qer)
            ogs_pfcp_pdr_associate_qer(pdr, qer);
        else
            ogs_pfcp_pdr_associate_more_qer(pdr, qer);
    }

    /*
     * IP Multicast Addressing Info: the IEs of the PDI are for a DL PDR, those of the Create PDR IE for an UL PDR that controls the IGMP
     * and MLD traffic.
     * Basis: 3GPP TS 29.244 V19.6.0, clause 7.5.2.2.
     */
    store_ip_multicast_addressing_info(
            pdr, message->pdi.ip_multicast_addressing_info);
    store_ip_multicast_addressing_info(
            pdr, message->ip_multicast_addressing_info);

    return pdr;
}

ogs_pfcp_pdr_t *ogs_pfcp_handle_created_pdr(ogs_pfcp_sess_t *sess,
        ogs_pfcp_tlv_created_pdr_t *message,
        uint8_t *cause_value, uint16_t *offending_ie_value)
{
    ogs_pfcp_pdr_t *pdr = NULL;

    ogs_assert(sess);
    ogs_assert(message);

    if (message->presence == 0)
        return NULL;

    if (message->pdr_id.presence == 0) {
        ogs_error("No PDR-ID");
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
        *offending_ie_value = OGS_PFCP_PDR_ID_TYPE;
        return NULL;
    }

    pdr = ogs_pfcp_pdr_find(sess, message->pdr_id.u16);
    if (!pdr) {
        ogs_error("Cannot find PDR-ID[%d] in PDR", message->pdr_id.u16);
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
        *offending_ie_value = OGS_PFCP_PDR_ID_TYPE;
        return NULL;
    }

    if (message->local_f_teid.presence) {
        ogs_pfcp_f_teid_t f_teid;

        memcpy(&f_teid, message->local_f_teid.data,
                ogs_min(sizeof(f_teid), message->local_f_teid.len));
        if (f_teid.ipv4 == 0 && f_teid.ipv6 == 0) {
            ogs_error("One of the IPv4 and IPv6 flags should be 1 "
                        "in the local F-TEID");
            *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
            *offending_ie_value = OGS_PFCP_F_TEID_TYPE;

            return NULL;
        }

        pdr->f_teid_len = message->local_f_teid.len;
        memcpy(&pdr->f_teid, message->local_f_teid.data,
                ogs_min(sizeof(pdr->f_teid), pdr->f_teid_len));
        ogs_assert(pdr->f_teid.ipv4 || pdr->f_teid.ipv6);
        pdr->f_teid.teid = be32toh(pdr->f_teid.teid);
    }

    return pdr;
}

ogs_pfcp_pdr_t *ogs_pfcp_handle_update_pdr(ogs_pfcp_sess_t *sess,
        ogs_pfcp_tlv_update_pdr_t *message,
        uint8_t *cause_value, uint16_t *offending_ie_value)
{
    ogs_pfcp_pdr_t *pdr = NULL;
    int i, len;
    int rv;

    ogs_assert(message);
    ogs_assert(sess);

    if (message->presence == 0)
        return NULL;

    if (message->pdr_id.presence == 0) {
        ogs_error("No PDR-ID");
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
        *offending_ie_value = OGS_PFCP_PDR_ID_TYPE;
        return NULL;
    }

    pdr = ogs_pfcp_pdr_find(sess, message->pdr_id.u16);
    if (!pdr) {
        ogs_error("Cannot find PDR-ID[%d] in PDR", message->pdr_id.u16);
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
        *offending_ie_value = OGS_PFCP_PDR_ID_TYPE;
        return NULL;
    }

    if (check_ip_multicast_addressing_info(
            message->ip_multicast_addressing_info,
            cause_value, offending_ie_value) != OGS_OK) {
        ogs_error("The IP Multicast Addressing Info of the PDR is not valid");
        return NULL;
    }

    if (check_activate_predefined_rules(message->activate_predefined_rules,
            OGS_ARRAY_SIZE(message->activate_predefined_rules),
            cause_value, offending_ie_value) != OGS_OK)
        return NULL;

    /*
     * The CP function updates the use of the pre-defined PDRs that the PDR has by the Deactivate Predefined Rules and the Activate
     * Predefined Rules IEs.
     * Basis: 3GPP TS 29.244 V19.6.0, clause 5.19.
     */
    for (i = 0; i < OGS_ARRAY_SIZE(message->deactivate_predefined_rules); i++) {
        char *name = NULL;

        if (!message->deactivate_predefined_rules[i].presence)
            continue;
        name = ogs_strndup(message->deactivate_predefined_rules[i].data,
                message->deactivate_predefined_rules[i].len);
        ogs_assert(name);
        ogs_pfcp_pdr_deactivate_predefined_rules(pdr, name);
        ogs_free(name);
    }
    store_activate_predefined_rules(pdr,
            message->activate_predefined_rules,
            OGS_ARRAY_SIZE(message->activate_predefined_rules));

    if (message->pdi.presence) {
        if (message->pdi.source_interface.presence == 0) {
            ogs_error("No Source Interface in PDI");
            *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
            *offending_ie_value = OGS_PFCP_SOURCE_INTERFACE_TYPE;
            return NULL;
        }

        if (message->pdi.local_f_teid.presence) {
            ogs_pfcp_f_teid_t f_teid;

            memcpy(&f_teid, message->pdi.local_f_teid.data,
                    ogs_min(sizeof(f_teid), message->pdi.local_f_teid.len));
            if (f_teid.ipv4 == 0 && f_teid.ipv6 == 0) {
                ogs_error("One of the IPv4 and IPv6 flags should be 1 "
                            "in the local F-TEID");
                *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
                *offending_ie_value = OGS_PFCP_F_TEID_TYPE;
                return NULL;
            }
        }

        pdr->src_if = message->pdi.source_interface.u8;

        if (message->pdi.source_interface_type.presence) {
            pdr->src_if_type_presence = true;
            pdr->src_if_type = message->pdi.source_interface_type.u8;
        }

        ogs_pfcp_rule_remove_all(pdr);

        for (i = 0; i < ogs_min(OGS_ARRAY_SIZE(message->pdi.sdf_filter),
                    OGS_MAX_NUM_OF_FLOW_IN_PDR); i++) {
            ogs_pfcp_sdf_filter_t sdf_filter;
            ogs_pfcp_rule_t *rule = NULL;
            ogs_pfcp_rule_t *oppsite_direction_rule = NULL;

            if (message->pdi.sdf_filter[i].presence == 0)
                break;

            len = ogs_pfcp_parse_sdf_filter(
                    &sdf_filter, &message->pdi.sdf_filter[i]);
            if (message->pdi.sdf_filter[i].len != len) {
                ogs_error("Invalid SDF Filter");
                ogs_pfcp_mpx_free(sdf_filter.mpx, sdf_filter.num_of_mpx);
                break;
            }

            /* Check Previous SDF Filter ID */
            if (sdf_filter.bid) {
                oppsite_direction_rule = ogs_pfcp_rule_find_by_sdf_filter_id(
                            sess, sdf_filter.sdf_filter_id);

            }

            if (!oppsite_direction_rule && !sdf_filter.fd) {
                ogs_error("Not Supported SDF Filter [Flags:0x%x, Len:%d]",
                        sdf_filter.flags, message->pdi.sdf_filter[i].len);
                ogs_log_hexdump(OGS_LOG_ERROR,
                        message->pdi.sdf_filter[i].data,
                        message->pdi.sdf_filter[i].len);
                ogs_pfcp_mpx_free(sdf_filter.mpx, sdf_filter.num_of_mpx);
                continue;
            }

            rule = ogs_pfcp_rule_add(pdr);
            ogs_assert(rule);

            /* Set All Flags (SMMII, BID, FL, SPI, TTC, FD) */
            rule->flags = sdf_filter.flags;
            /* the rule owns the (S)RTP Multiplexed Media Identification Information of the filter */
            rule->num_of_mpx = sdf_filter.num_of_mpx;
            rule->mpx = sdf_filter.mpx;
            sdf_filter.mpx = NULL;

            if (oppsite_direction_rule) {
                /* Copy oppsite direction rule and Swap */
                memcpy(&rule->ipfw, &oppsite_direction_rule->ipfw,
                        sizeof(rule->ipfw));
                ogs_ipfw_rule_swap(&rule->ipfw);
            }

            /* If BID, Store SDF Filter ID */
            if (rule->bid)
                rule->sdf_filter_id = sdf_filter.sdf_filter_id;

            /* If FD, Apply Flow-Description to the RULE */
            if (rule->fd) {
                char *flow_description = NULL;

                flow_description = ogs_calloc(
                        1, sdf_filter.flow_description_len+1);
                ogs_assert(flow_description);
                ogs_cpystrn(flow_description,
                        sdf_filter.flow_description,
                        sdf_filter.flow_description_len+1);

                rv = ogs_ipfw_compile_rule(&rule->ipfw, flow_description);

                /* A semantically invalid value refuses the request (TS 29.244 V19.6.0 clause 7.6.8) */
                if (rv != OGS_OK) {
                    ogs_error("Invalid Flow Description in the SDF Filter [%s]",
                            flow_description);
                    ogs_free(flow_description);
                    ogs_pfcp_rule_remove(rule);
                    *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
                    *offending_ie_value = OGS_PFCP_SDF_FILTER_TYPE;
                    return NULL;
                }

                ogs_free(flow_description);
    /*
     *
     * TS29.244 Ch 5.2.1A.2A
     *
     * The UP function shall apply the SDF filter based on the Source Interface
     * of the PDR as follows (see also clause 8.2.5):
     *
     * - when the Source Interface is CORE, this indicates that the filter is
     *   for downlink data flow, so the UP function shall apply
     *   the Flow Description as is;
     *
     * - when the Source Interface is ACCESS, this indicates that the filter is
     *   for uplink data flow, so the UP function shall swap the source and
     *   destination address/port in the Flow Description;
     *
     * - when the Source Interface is CP-function or SGi-LAN,
     *   the UP function shall use the Flow Description as is.
     *
     *
     * Refer to lib/ipfw/ogs-ipfw.h
     * Issue #338
     *
     * <DOWNLINK>
     * GX : permit out from <P-CSCF_RTP_IP> <P-CSCF_RTP_PORT> to <UE_IP> <UE_PORT>
     * RULE : Source <P-CSCF_RTP_IP> <P-CSCF_RTP_PORT> Destination <UE_IP> <UE_PORT>
     *
     * <UPLINK>
     * GX : permit out from <P-CSCF_RTP_IP> <P-CSCF_RTP_PORT> to <UE_IP> <UE_PORT>
     * RULE : Source <UE_IP> <UE_PORT> Destination <P-CSCF_RTP_IP> <P-CSCF_RTP_PORT>
     */

                /* Uplink data flow */
                if (pdr->src_if == OGS_PFCP_INTERFACE_ACCESS)
                    ogs_ipfw_rule_swap(&rule->ipfw);
            }
        }

        if (message->pdi.network_instance.presence) {
            char dnn[OGS_MAX_DNN_LEN+1];

            if (ogs_fqdn_parse(dnn, message->pdi.network_instance.data,
                ogs_min(message->pdi.network_instance.len,
                    OGS_MAX_DNN_LEN)) > 0) {
                if (pdr->dnn)
                    ogs_free(pdr->dnn);
                pdr->dnn = ogs_strdup(dnn);
                ogs_assert(pdr->dnn);
            } else {
                ogs_error("Invalid pdi.network_instance [%d]",
                        message->pdi.network_instance.len);
                ogs_log_hexdump(OGS_LOG_ERROR,
                        message->pdi.network_instance.data,
                        message->pdi.network_instance.len);
            }
        }

        if (message->pdi.local_f_teid.presence) {
            pdr->f_teid_len = message->pdi.local_f_teid.len;
            memcpy(&pdr->f_teid, message->pdi.local_f_teid.data,
                    ogs_min(sizeof(pdr->f_teid), pdr->f_teid_len));
            pdr->f_teid.teid = be32toh(pdr->f_teid.teid);
        }

        if (message->pdi.qfi.presence) {
            pdr->qfi = message->pdi.qfi.u8;
        }

        if (message->pdi.protocol_description.presence)
            handle_protocol_description(pdr, &message->pdi.protocol_description);
    }

    if (message->outer_header_removal.presence) {
        pdr->outer_header_removal_len =
            ogs_min(message->outer_header_removal.len,
                    sizeof(pdr->outer_header_removal));
        memcpy(&pdr->outer_header_removal, message->outer_header_removal.data,
                pdr->outer_header_removal_len);
    }

    store_ip_multicast_addressing_info(
            pdr, message->ip_multicast_addressing_info);

    /* TS 29.244 V19.6.0 table 7.5.4.2-1: “This IE shall be present if it needs to be changed” (FAR ID). The Create FAR of a new
     * one is read after the Update PDRs. */
    if (message->far_id.presence) {
        ogs_pfcp_far_t *far = ogs_pfcp_far_find_or_add(sess, message->far_id.u32);

        if (!far) {
            ogs_error("ogs_pfcp_far_find_or_add() failed");
            *cause_value = OGS_PFCP_CAUSE_NO_RESOURCES_AVAILABLE;
            *offending_ie_value = OGS_PFCP_FAR_ID_TYPE;
            return NULL;
        }
        ogs_pfcp_pdr_associate_far(pdr, far);
    }

    /* TS 29.244 table 7.5.4.2-1: URR IDs in the Update PDR replace the URRs of the PDR */
    if (message->urr_id[0].presence) {
        ogs_pfcp_urr_t *urr = NULL;

        for (i = 0; i < OGS_ARRAY_SIZE(pdr->urr); i++)
            pdr->urr[i] = NULL;
        pdr->num_of_urr = 0;
        for (i = 0; i < OGS_ARRAY_SIZE(message->urr_id); i++) {
            if (!message->urr_id[i].presence)
                break;
            if (!(message->urr_id[i].u32 > 0 &&
                    message->urr_id[i].u32 <= OGS_MAX_NUM_OF_URR)) {
                ogs_error("Invalid URR-ID[%d]", message->urr_id[i].u32);
                *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
                *offending_ie_value = OGS_PFCP_URR_ID_TYPE;
                return NULL;
            }
            urr = ogs_pfcp_urr_find_or_add(sess, message->urr_id[i].u32);
            if (!urr) {
                ogs_error("ogs_pfcp_urr_find_or_add() failed");
                *cause_value = OGS_PFCP_CAUSE_NO_RESOURCES_AVAILABLE;
                *offending_ie_value = OGS_PFCP_URR_ID_TYPE;
                return NULL;
            }
            ogs_pfcp_pdr_associate_urr(pdr, urr);
        }
    }

    /* TS 29.244 V19.6.0 table 7.5.4.2-1: “When present, this IE shall contain the list of all the QER IDs to be associated to the PDR.”
     * The Create QER of a new one is read after the Update PDRs. */
    if (message->qer_id[0].presence) {
        pdr->qer = NULL;
        ogs_pfcp_pdr_clear_more_qers(pdr);
        for (i = 0; i < OGS_ARRAY_SIZE(message->qer_id) && message->qer_id[i].presence; i++) {
            ogs_pfcp_qer_t *qer = ogs_pfcp_qer_find_or_add(sess, message->qer_id[i].u32);

            if (!qer) {
                ogs_error("ogs_pfcp_qer_find_or_add() failed");
                *cause_value = OGS_PFCP_CAUSE_NO_RESOURCES_AVAILABLE;
                *offending_ie_value = OGS_PFCP_QER_ID_TYPE;
                return NULL;
            }
            if (!pdr->qer)
                ogs_pfcp_pdr_associate_qer(pdr, qer);
            else
                ogs_pfcp_pdr_associate_more_qer(pdr, qer);
        }
    }

    if (message->precedence.presence)
        ogs_pfcp_pdr_reorder_by_precedence(pdr, message->precedence.u32);

    return pdr;
}

bool ogs_pfcp_handle_remove_pdr(ogs_pfcp_sess_t *sess,
        ogs_pfcp_tlv_remove_pdr_t *message,
        uint8_t *cause_value, uint16_t *offending_ie_value)
{
    ogs_pfcp_pdr_t *pdr = NULL;

    ogs_assert(sess);
    ogs_assert(message);

    if (message->presence == 0)
        return false;

    if (message->pdr_id.presence == 0) {
        ogs_error("No PDR-ID");
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
        *offending_ie_value = OGS_PFCP_PDR_ID_TYPE;
        return false;
    }

    pdr = ogs_pfcp_pdr_find(sess, message->pdr_id.u16);
    if (!pdr) {
        ogs_warn("Unknown PDR-ID[%d] in Remove PDR (already removed?)",
                message->pdr_id.u16);
        return true;
    }

    ogs_pfcp_pdr_remove(pdr);

    return true;
}

ogs_pfcp_far_t *ogs_pfcp_handle_create_far(ogs_pfcp_sess_t *sess,
        ogs_pfcp_tlv_create_far_t *message,
        uint8_t *cause_value, uint16_t *offending_ie_value)
{
    ogs_pfcp_far_t *far = NULL;
    int i;

    ogs_assert(message);
    ogs_assert(sess);

    if (message->presence == 0)
        return NULL;

    if (message->far_id.presence == 0) {
        ogs_error("No FAR-ID");
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
        *offending_ie_value = OGS_PFCP_FAR_ID_TYPE;
        return NULL;
    }

    far = ogs_pfcp_far_find_or_add(sess, message->far_id.u32);
    if (!far) {
        ogs_error("Cannot allocate FAR-ID[%d]", message->far_id.u32);
        *cause_value = OGS_PFCP_CAUSE_NO_RESOURCES_AVAILABLE;
        *offending_ie_value = OGS_PFCP_FAR_ID_TYPE;
        return NULL;
    }

    if (message->apply_action.presence == 0) {
        ogs_error("No Apply Action");
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
        *offending_ie_value = OGS_PFCP_APPLY_ACTION_TYPE;
        return NULL;
    }

    far->apply_action = message->apply_action.u16;

    far->dst_if = 0;
    far->dst_if_type_presence = false;
    memset(&far->outer_header_creation, 0, sizeof(far->outer_header_creation));
    far->outer_header_creation_len = 0;

    if (far->dnn) {
        ogs_free(far->dnn);
        far->dnn = NULL;
    }

    if (message->forwarding_parameters.presence) {
        if (message->forwarding_parameters.destination_interface.presence) {
            far->dst_if =
                message->forwarding_parameters.destination_interface.u8;
        }

        if (message->forwarding_parameters.destination_interface_type.
                presence) {
            far->dst_if_type_presence = true;
            far->dst_if_type = message->forwarding_parameters.
                destination_interface_type.u8;
        }

        if (message->forwarding_parameters.network_instance.presence) {
            char dnn[OGS_MAX_DNN_LEN+1];

            if (ogs_fqdn_parse(dnn,
                message->forwarding_parameters.network_instance.data,
                ogs_min(message->forwarding_parameters.network_instance.len,
                    OGS_MAX_DNN_LEN)) > 0) {
                far->dnn = ogs_strdup(dnn);
                ogs_assert(far->dnn);
            } else {
                ogs_error("Invalid forwarding_parameters.network_instance");
            }
        }

        if (message->forwarding_parameters.outer_header_creation.presence) {
            ogs_pfcp_tlv_outer_header_creation_t *outer_header_creation =
                &message->forwarding_parameters.outer_header_creation;

            if (!outer_header_creation->data ||
                    outer_header_creation->len == 0) {
                ogs_error("Invalid Outer Header Creation [data:%p,len:%d]",
                        outer_header_creation->data,
                        outer_header_creation->len);
                *cause_value = OGS_PFCP_CAUSE_INVALID_LENGTH;
                *offending_ie_value = OGS_PFCP_OUTER_HEADER_CREATION_TYPE;
                return NULL;
            }

            memcpy(&far->outer_header_creation, outer_header_creation->data,
                    ogs_min(sizeof(far->outer_header_creation),
                            outer_header_creation->len));
            far->outer_header_creation.teid =
                    be32toh(far->outer_header_creation.teid);
        }
    }

    far->transport_level_marking = false;
    far->tos = far->tos_mask = 0;
    far->mbs_multicast_parameters = message->mbs_multicast_parameters.presence;

    ogs_pfcp_mbs_unicast_remove_all(far);
    for (i = 0; i < OGS_ARRAY_SIZE(message->add_mbs_unicast_parameters) &&
            message->add_mbs_unicast_parameters[i].presence; i++) {
        if (ogs_pfcp_handle_add_mbs_unicast_parameters(far, &message->add_mbs_unicast_parameters[i],
                    cause_value, offending_ie_value) == NULL)
            return NULL;
    }

    if (message->mbs_multicast_parameters.presence) {
        // TODO (borieher): Keep adding the optional and conditional IEs
        if (message->mbs_multicast_parameters.destination_interface.presence) {
            far->dst_if =
                message->mbs_multicast_parameters.destination_interface.u8;
        }

        /* TS 29.244 cl. 8.2.12: the DSCP in the first octet, the mask (0xFC) in the second */
        if (message->mbs_multicast_parameters.transport_level_marking.presence) {
            const uint8_t *tlm = message->mbs_multicast_parameters.transport_level_marking.data;

            if (message->mbs_multicast_parameters.transport_level_marking.len != 2) {
                ogs_error("Transport Level Marking length %u",
                        message->mbs_multicast_parameters.transport_level_marking.len);
                *cause_value = OGS_PFCP_CAUSE_INVALID_LENGTH;
                *offending_ie_value = OGS_PFCP_TRANSPORT_LEVEL_MARKING_TYPE;
                return NULL;
            }
            far->transport_level_marking = true;
            far->tos = tlm[0];
            far->tos_mask = tlm[1];
        }

        /* The Network Instance towards which to send the packets, kept as the one of the forwarding parameters */
        if (message->mbs_multicast_parameters.network_instance.presence) {
            char dnn[OGS_MAX_DNN_LEN+1];

            if (ogs_fqdn_parse(dnn,
                message->mbs_multicast_parameters.network_instance.data,
                ogs_min(message->mbs_multicast_parameters.network_instance.len,
                    OGS_MAX_DNN_LEN)) > 0) {
                if (far->dnn)
                    ogs_free(far->dnn);
                far->dnn = ogs_strdup(dnn);
                ogs_assert(far->dnn);
            } else {
                ogs_error("Invalid mbs_multicast_parameters.network_instance");
            }
        }

        if (message->mbs_multicast_parameters.outer_header_creation.presence) {
            ogs_pfcp_tlv_outer_header_creation_t *outer_header_creation =
                &message->mbs_multicast_parameters.outer_header_creation;

            if (!outer_header_creation->data ||
                    outer_header_creation->len == 0) {
                ogs_error("Invalid Outer Header Creation [data:%p,len:%d]",
                        outer_header_creation->data,
                        outer_header_creation->len);
                *cause_value = OGS_PFCP_CAUSE_INVALID_LENGTH;
                *offending_ie_value = OGS_PFCP_OUTER_HEADER_CREATION_TYPE;
                return NULL;
            }

            memcpy(&far->outer_header_creation, outer_header_creation->data,
                    ogs_min(sizeof(far->outer_header_creation),
                            outer_header_creation->len));

            if (far->outer_header_creation.teid)
                far->outer_header_creation.teid =
                    be32toh(far->outer_header_creation.teid);
        }
    }

    return far;
}

ogs_pfcp_mbs_unicast_t *ogs_pfcp_handle_add_mbs_unicast_parameters(ogs_pfcp_far_t *far,
        ogs_pfcp_tlv_add_mbs_unicast_parameters_t *message,
        uint8_t *cause_value, uint16_t *offending_ie_value)
{
    ogs_pfcp_mbs_unicast_t *mu = NULL;
    const ogs_pfcp_outer_header_creation_t *ohc;
    uint16_t id, want;
    int rv;

    ogs_assert(far);
    ogs_assert(message);

    /* TS 29.244 Table 7.5.2.3-6: Destination Interface (M), MBS Unicast Parameters ID (M), Outer Header Creation (M) */
    if (message->destination_interface.presence == 0) {
        ogs_error("No Destination Interface in Add MBS Unicast Parameters");
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
        *offending_ie_value = OGS_PFCP_DESTINATION_INTERFACE_TYPE;
        return NULL;
    }
    if (message->mbs_unicast_parameters_id.presence == 0) {
        ogs_error("No MBS Unicast Parameters ID in Add MBS Unicast Parameters");
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
        *offending_ie_value = OGS_PFCP_MBS_UNICAST_PARAMETERS_ID_TYPE;
        return NULL;
    }
    /* TS 29.244 cl. 8.2.210: the value field is an Unsigned16 */
    if (message->mbs_unicast_parameters_id.len != 2) {
        ogs_error("MBS Unicast Parameters ID of length %u", message->mbs_unicast_parameters_id.len);
        *cause_value = OGS_PFCP_CAUSE_INVALID_LENGTH;
        *offending_ie_value = OGS_PFCP_MBS_UNICAST_PARAMETERS_ID_TYPE;
        return NULL;
    }
    id = be16toh(*(uint16_t *)message->mbs_unicast_parameters_id.data);

    if (message->outer_header_creation.presence == 0) {
        ogs_error("No Outer Header Creation in Add MBS Unicast Parameters");
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
        *offending_ie_value = OGS_PFCP_OUTER_HEADER_CREATION_TYPE;
        return NULL;
    }
    /* "It shall contain the F-TEID of the remote GTP-U peer when adding a GTP-U/UDP/IP header": the description
     * (octets 5 and 6) and then the TEID and the address of each family the description names */
    ohc = message->outer_header_creation.data;
    if (message->outer_header_creation.len < 2) {
        *cause_value = OGS_PFCP_CAUSE_INVALID_LENGTH;
        *offending_ie_value = OGS_PFCP_OUTER_HEADER_CREATION_TYPE;
        return NULL;
    }
    if (!ohc->gtpu4 && !ohc->gtpu6) {
        ogs_error("Add MBS Unicast Parameters: the Outer Header Creation is not GTP-U/UDP/IP");
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
        *offending_ie_value = OGS_PFCP_OUTER_HEADER_CREATION_TYPE;
        return NULL;
    }
    if (ohc->udp4 || ohc->udp6 || ohc->ip4 || ohc->ip6 || ohc->ctag || ohc->stag ||
            ohc->n19 || ohc->n6 || ohc->ssm_c_teid) {
        ogs_error("Add MBS Unicast Parameters: an Outer Header Creation besides GTP-U/UDP/IP");
        *cause_value = OGS_PFCP_CAUSE_SERVICE_NOT_SUPPORTED;
        *offending_ie_value = OGS_PFCP_OUTER_HEADER_CREATION_TYPE;
        return NULL;
    }
    want = 2 + 4 + (ohc->gtpu4 ? OGS_IPV4_LEN : 0) + (ohc->gtpu6 ? OGS_IPV6_LEN : 0);
    if (message->outer_header_creation.len != want) {
        ogs_error("Outer Header Creation of length %u, expected %u", message->outer_header_creation.len, want);
        *cause_value = OGS_PFCP_CAUSE_INVALID_LENGTH;
        *offending_ie_value = OGS_PFCP_OUTER_HEADER_CREATION_TYPE;
        return NULL;
    }
    if (message->transport_level_marking.presence && message->transport_level_marking.len != 2) {
        ogs_error("Transport Level Marking length %u", message->transport_level_marking.len);
        *cause_value = OGS_PFCP_CAUSE_INVALID_LENGTH;
        *offending_ie_value = OGS_PFCP_TRANSPORT_LEVEL_MARKING_TYPE;
        return NULL;
    }
    if (ogs_pfcp_mbs_unicast_find(far, id)) {
        ogs_error("MBS Unicast Parameters ID %u of FAR %u is already provisioned", id, far->id);
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
        *offending_ie_value = OGS_PFCP_MBS_UNICAST_PARAMETERS_ID_TYPE;
        return NULL;
    }

    mu = ogs_pfcp_mbs_unicast_add(far, id);
    if (!mu) {
        *cause_value = OGS_PFCP_CAUSE_NO_RESOURCES_AVAILABLE;
        *offending_ie_value = OGS_PFCP_ADD_MBS_UNICAST_PARAMETERS_TYPE;
        return NULL;
    }

    mu->dst_if = message->destination_interface.u8;
    memcpy(&mu->outer_header_creation, ohc, message->outer_header_creation.len);
    mu->outer_header_creation.teid = be32toh(mu->outer_header_creation.teid);

    if (message->network_instance.presence) {
        char dnn[OGS_MAX_DNN_LEN+1];

        if (ogs_fqdn_parse(dnn, message->network_instance.data,
                ogs_min(message->network_instance.len, OGS_MAX_DNN_LEN)) <= 0) {
            ogs_error("Invalid Network Instance in Add MBS Unicast Parameters");
            *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
            *offending_ie_value = OGS_PFCP_NETWORK_INSTANCE_TYPE;
            ogs_pfcp_mbs_unicast_remove(mu);
            return NULL;
        }
        mu->dnn = ogs_strdup(dnn);
        ogs_assert(mu->dnn);
    }

    /* TS 29.244 cl. 8.2.12: the DSCP in the first octet, the mask (0xFC) in the second */
    if (message->transport_level_marking.presence) {
        const uint8_t *tlm = message->transport_level_marking.data;

        mu->transport_level_marking = true;
        mu->tos = tlm[0];
        mu->tos_mask = tlm[1];
    }

    rv = ogs_pfcp_setup_mbs_unicast_gtpu_node(mu);
    if (rv != OGS_OK) {
        ogs_error("ogs_pfcp_setup_mbs_unicast_gtpu_node() failed");
        *cause_value = OGS_PFCP_CAUSE_SYSTEM_FAILURE;
        *offending_ie_value = OGS_PFCP_OUTER_HEADER_CREATION_TYPE;
        ogs_pfcp_mbs_unicast_remove(mu);
        return NULL;
    }

    return mu;
}

ogs_pfcp_mbs_unicast_t *ogs_pfcp_handle_remove_mbs_unicast_parameters(ogs_pfcp_far_t *far,
        ogs_pfcp_tlv_remove_mbs_unicast_parameters_t *message,
        uint8_t *cause_value, uint16_t *offending_ie_value)
{
    ogs_pfcp_mbs_unicast_t *mu = NULL;
    uint16_t id;

    ogs_assert(far);
    ogs_assert(message);

    if (message->mbs_unicast_parameters_id.presence == 0) {
        ogs_error("No MBS Unicast Parameters ID in Remove MBS Unicast Parameters");
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
        *offending_ie_value = OGS_PFCP_MBS_UNICAST_PARAMETERS_ID_TYPE;
        return NULL;
    }
    if (message->mbs_unicast_parameters_id.len != 2) {
        ogs_error("MBS Unicast Parameters ID of length %u", message->mbs_unicast_parameters_id.len);
        *cause_value = OGS_PFCP_CAUSE_INVALID_LENGTH;
        *offending_ie_value = OGS_PFCP_MBS_UNICAST_PARAMETERS_ID_TYPE;
        return NULL;
    }
    id = be16toh(*(uint16_t *)message->mbs_unicast_parameters_id.data);

    mu = ogs_pfcp_mbs_unicast_find(far, id);
    if (!mu) {
        ogs_error("MBS Unicast Parameters ID %u is not provisioned in FAR %u", id, far->id);
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
        *offending_ie_value = OGS_PFCP_MBS_UNICAST_PARAMETERS_ID_TYPE;
        return NULL;
    }

    return mu;
}

ogs_pfcp_far_t *ogs_pfcp_handle_update_far_flags(ogs_pfcp_sess_t *sess,
        ogs_pfcp_tlv_update_far_t *message,
        uint8_t *cause_value, uint16_t *offending_ie_value)
{
    ogs_pfcp_far_t *far = NULL;

    ogs_assert(message);
    ogs_assert(sess);

    if (message->presence == 0)
        return NULL;

    if (message->far_id.presence == 0) {
        ogs_error("No FAR-ID");
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
        *offending_ie_value = OGS_PFCP_FAR_ID_TYPE;
        return NULL;
    }

    far = ogs_pfcp_far_find(sess, message->far_id.u32);
    if (!far) {
        ogs_error("Cannot find FAR-ID[%d] in PDR", message->far_id.u32);
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
        *offending_ie_value = OGS_PFCP_FAR_ID_TYPE;
        return NULL;
    }

    if (message->update_forwarding_parameters.presence) {

        if (message->update_forwarding_parameters.pfcpsmreq_flags.presence) {
            far->smreq_flags.value =
                message->update_forwarding_parameters.pfcpsmreq_flags.u8;
        }
    }

    return far;
}

ogs_pfcp_far_t *ogs_pfcp_handle_update_far(ogs_pfcp_sess_t *sess,
        ogs_pfcp_tlv_update_far_t *message,
        uint8_t *cause_value, uint16_t *offending_ie_value)
{
    ogs_pfcp_far_t *far = NULL;

    ogs_assert(message);
    ogs_assert(sess);

    if (message->presence == 0)
        return NULL;

    if (message->far_id.presence == 0) {
        ogs_error("No FAR-ID");
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
        *offending_ie_value = OGS_PFCP_FAR_ID_TYPE;
        return NULL;
    }

    far = ogs_pfcp_far_find(sess, message->far_id.u32);
    if (!far) {
        ogs_error("Cannot find FAR-ID[%d] in PDR", message->far_id.u32);
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
        *offending_ie_value = OGS_PFCP_FAR_ID_TYPE;
        return NULL;
    }

    if (message->apply_action.presence)
        far->apply_action = message->apply_action.u16;

    if (message->update_forwarding_parameters.presence) {
        if (message->update_forwarding_parameters.
                destination_interface.presence) {
            far->dst_if =
                message->update_forwarding_parameters.destination_interface.u8;
        }

        if (message->update_forwarding_parameters.destination_interface_type.
                presence) {
            far->dst_if_type_presence = true;
            far->dst_if_type = message->update_forwarding_parameters.
                destination_interface_type.u8;
        }

        if (message->update_forwarding_parameters.network_instance.presence) {
            char dnn[OGS_MAX_DNN_LEN+1];

            if (ogs_fqdn_parse(dnn,
                message->update_forwarding_parameters.network_instance.data,
                ogs_min(message->update_forwarding_parameters.
                    network_instance.len, OGS_MAX_DNN_LEN)) > 0) {
                if (far->dnn)
                    ogs_free(far->dnn);
                far->dnn = ogs_strdup(dnn);
                ogs_assert(far->dnn);
            } else {
                ogs_error("Invalid "
                        "update_forwarding_parameters.network_instance");
            }
        }

        if (message->update_forwarding_parameters.
                outer_header_creation.presence) {
            ogs_pfcp_tlv_outer_header_creation_t *outer_header_creation =
                &message->update_forwarding_parameters.outer_header_creation;

            if (!outer_header_creation->data ||
                    outer_header_creation->len == 0) {
                ogs_error("Invalid Outer Header Creation [data:%p,len:%d]",
                        outer_header_creation->data,
                        outer_header_creation->len);
                *cause_value = OGS_PFCP_CAUSE_INVALID_LENGTH;
                *offending_ie_value = OGS_PFCP_OUTER_HEADER_CREATION_TYPE;
                return NULL;
            }

            memcpy(&far->outer_header_creation, outer_header_creation->data,
                    ogs_min(sizeof(far->outer_header_creation),
                            outer_header_creation->len));
            far->outer_header_creation.teid =
                    be32toh(far->outer_header_creation.teid);
        }
    }

    return far;
}

bool ogs_pfcp_handle_remove_far(ogs_pfcp_sess_t *sess,
        ogs_pfcp_tlv_remove_far_t *message,
        uint8_t *cause_value, uint16_t *offending_ie_value)
{
    ogs_pfcp_far_t *far = NULL;

    ogs_assert(sess);
    ogs_assert(message);

    if (message->presence == 0)
        return false;

    if (message->far_id.presence == 0) {
        ogs_error("No FAR-ID");
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
        *offending_ie_value = OGS_PFCP_FAR_ID_TYPE;
        return false;
    }

    far = ogs_pfcp_far_find(sess, message->far_id.u32);
    if (!far) {
        ogs_warn("Unknown FAR-ID[%d] in Remove FAR (already removed?)",
                message->far_id.u32);
        return true;
    }

    ogs_pfcp_far_remove(far);

    return true;
}

ogs_pfcp_qer_t *ogs_pfcp_handle_create_qer(ogs_pfcp_sess_t *sess,
        ogs_pfcp_tlv_create_qer_t *message,
        uint8_t *cause_value, uint16_t *offending_ie_value)
{
    int rv;
    ogs_pfcp_qer_t *qer = NULL;

    ogs_assert(message);
    ogs_assert(sess);

    if (message->presence == 0)
        return NULL;

    if (message->qer_id.presence == 0) {
        ogs_error("No QER-ID");
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
        *offending_ie_value = OGS_PFCP_QER_ID_TYPE;
        return NULL;
    }

    qer = ogs_pfcp_qer_find_or_add(sess, message->qer_id.u32);
    if (!qer) {
        ogs_error("Cannot allocate QER-ID[%d]", message->qer_id.u32);
        *cause_value = OGS_PFCP_CAUSE_NO_RESOURCES_AVAILABLE;
        *offending_ie_value = OGS_PFCP_QER_ID_TYPE;
        return NULL;
    }

    if (message->gate_status.presence == 0) {
        ogs_error("No Gate Status");
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
        *offending_ie_value = OGS_PFCP_GATE_STATUS_TYPE;
        return NULL;
    }

    qer->gate_status.value = message->gate_status.u8;
    ogs_pfcp_gate_status_interpret(&qer->gate_status);

    memset(&qer->mbr, 0, sizeof(qer->mbr));
    memset(&qer->gbr, 0, sizeof(qer->gbr));
    qer->averaging_window = 0;
    memset(qer->meter, 0, sizeof(qer->meter));

    if (message->averaging_window.presence)
        qer->averaging_window = message->averaging_window.u32;

    if (message->maximum_bitrate.presence) {
        rv = ogs_pfcp_parse_bitrate(&qer->mbr, &message->maximum_bitrate);
        if (rv != OGS_PFCP_BITRATE_LEN) {
            ogs_error("MBR: ogs_pfcp_parse_bitrate() failed");
            *cause_value = OGS_PFCP_CAUSE_INVALID_LENGTH;
            *offending_ie_value = OGS_PFCP_MBR_TYPE;
            return NULL;
        }
    }

    if (message->guaranteed_bitrate.presence) {
        rv = ogs_pfcp_parse_bitrate(&qer->gbr, &message->guaranteed_bitrate);
        if (rv != OGS_PFCP_BITRATE_LEN) {
            ogs_error("GBR: ogs_pfcp_parse_bitrate() failed");
            *cause_value = OGS_PFCP_CAUSE_INVALID_LENGTH;
            *offending_ie_value = OGS_PFCP_GBR_TYPE;
            return NULL;
        }
    }

    qer->qfi = 0;

    if (message->qos_flow_identifier.presence)
        qer->qfi = message->qos_flow_identifier.u8;

    /* QER Indications: EML4S, bit 3 */
    qer->ecn_marking_l4s = false;
    qer->pdu_set_marking = false;
    qer->data_burst_size_marking = false;
    qer->time_to_next_burst_marking = false;
    if (message->qer_indications.presence && message->qer_indications.len >= 1) {
        qer->ecn_marking_l4s = (((uint8_t *)message->qer_indications.data)[0] & 0x04) ? true : false;
        qer->pdu_set_marking = (((uint8_t *)message->qer_indications.data)[0] & 0x08) ? true : false;
        qer->data_burst_size_marking = (((uint8_t *)message->qer_indications.data)[0] & 0x10) ? true : false;
        qer->time_to_next_burst_marking = (((uint8_t *)message->qer_indications.data)[0] & 0x20) ? true : false;
    }
    /* QER Indications, octet 5 bit 1: IQFISN (TS 29.244 cl. 8.2.216) */
    qer->insert_mbs_qfi_sn = false;
    if (message->qer_indications.presence && message->qer_indications.len >= 1)
        qer->insert_mbs_qfi_sn = *(const uint8_t *)message->qer_indications.data & 0x01;

    return qer;
}

ogs_pfcp_qer_t *ogs_pfcp_handle_update_qer(ogs_pfcp_sess_t *sess,
        ogs_pfcp_tlv_update_qer_t *message,
        uint8_t *cause_value, uint16_t *offending_ie_value)
{
    int rv;
    ogs_pfcp_qer_t *qer = NULL;

    ogs_assert(message);
    ogs_assert(sess);

    if (message->presence == 0)
        return NULL;

    if (message->qer_id.presence == 0) {
        ogs_error("No QER-ID");
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
        *offending_ie_value = OGS_PFCP_QER_ID_TYPE;
        return NULL;
    }

    qer = ogs_pfcp_qer_find(sess, message->qer_id.u32);
    if (!qer) {
        ogs_error("Cannot find QER-ID[%d] in PDR", message->qer_id.u32);
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
        *offending_ie_value = OGS_PFCP_QER_ID_TYPE;
        return NULL;
    }

    if (message->gate_status.presence) {
        qer->gate_status.value = message->gate_status.u8;
        ogs_pfcp_gate_status_interpret(&qer->gate_status);
    }

    /* QoS flow identifier, TS 29.244 V19.6.0 table 7.5.4.5-1: "This IE shall be present if it needs to be modified." */
    if (message->qos_flow_identifier.presence)
        qer->qfi = message->qos_flow_identifier.u8;

    if (message->averaging_window.presence)
        qer->averaging_window = message->averaging_window.u32;

    /* an MBR or GBR of null length removes it (TS 29.244 clause 5.6.3) */
    if (message->maximum_bitrate.presence && message->maximum_bitrate.len == 0) {
        memset(&qer->mbr, 0, sizeof(qer->mbr));
    } else if (message->maximum_bitrate.presence) {
        rv = ogs_pfcp_parse_bitrate(&qer->mbr, &message->maximum_bitrate);
        if (rv != OGS_PFCP_BITRATE_LEN) {
            ogs_error("MBR: ogs_pfcp_parse_bitrate() failed");
            *cause_value = OGS_PFCP_CAUSE_INVALID_LENGTH;
            *offending_ie_value = OGS_PFCP_MBR_TYPE;
            return NULL;
        }
    }
    if (message->guaranteed_bitrate.presence && message->guaranteed_bitrate.len == 0) {
        memset(&qer->gbr, 0, sizeof(qer->gbr));
    } else if (message->guaranteed_bitrate.presence) {
        rv = ogs_pfcp_parse_bitrate(&qer->gbr, &message->guaranteed_bitrate);
        if (rv != OGS_PFCP_BITRATE_LEN) {
            ogs_error("GBR: ogs_pfcp_parse_bitrate() failed");
            *cause_value = OGS_PFCP_CAUSE_INVALID_LENGTH;
            *offending_ie_value = OGS_PFCP_GBR_TYPE;
            return NULL;
        }
    }

    /* QER Indications: EML4S, bit 3 (when stopped the marking percentages are reset) */
    if (message->qer_indications.presence && message->qer_indications.len >= 1) {
        qer->ecn_marking_l4s = (((uint8_t *)message->qer_indications.data)[0] & 0x04) ? true : false;
        if (!qer->ecn_marking_l4s)
            qer->ecn_ul = qer->ecn_dl = 0;
        qer->pdu_set_marking = (((uint8_t *)message->qer_indications.data)[0] & 0x08) ? true : false;
        if (!qer->pdu_set_marking)
            memset(&qer->pdu_set, 0, sizeof(qer->pdu_set));
        qer->data_burst_size_marking = (((uint8_t *)message->qer_indications.data)[0] & 0x10) ? true : false;
        qer->time_to_next_burst_marking = (((uint8_t *)message->qer_indications.data)[0] & 0x20) ? true : false;
    }

    /* IQFISN is set by the Create QER only: TS 29.244 table 7.5.4.5-1 has no such indication in the Update QER */

    return qer;
}

bool ogs_pfcp_handle_remove_qer(ogs_pfcp_sess_t *sess,
        ogs_pfcp_tlv_remove_qer_t *message,
        uint8_t *cause_value, uint16_t *offending_ie_value)
{
    ogs_pfcp_qer_t *qer = NULL;

    ogs_assert(sess);
    ogs_assert(message);

    if (message->presence == 0)
        return false;

    if (message->qer_id.presence == 0) {
        ogs_error("No QER-ID");
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
        *offending_ie_value = OGS_PFCP_QER_ID_TYPE;
        return false;
    }

    qer = ogs_pfcp_qer_find(sess, message->qer_id.u32);
    if (!qer) {
        ogs_warn("Unknown QER-ID[%d] in Remove QER (already removed?)",
                message->qer_id.u32);
        return true;
    }

    ogs_pfcp_qer_remove(qer);

    return true;
}

ogs_pfcp_bar_t *ogs_pfcp_handle_create_bar(ogs_pfcp_sess_t *sess,
        ogs_pfcp_tlv_create_bar_t *message,
        uint8_t *cause_value, uint16_t *offending_ie_value)
{
    ogs_assert(message);
    ogs_assert(sess);

    if (message->presence == 0)
        return NULL;

    if (message->bar_id.presence == 0) {
        ogs_error("No BAR-ID");
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
        *offending_ie_value = OGS_PFCP_BAR_ID_TYPE;
        return NULL;
    }

    if (sess->bar)
        ogs_pfcp_bar_delete(sess->bar);

    ogs_pfcp_bar_new(sess);
    ogs_assert(sess->bar);

    sess->bar->id = message->bar_id.u8;

    return sess->bar;
}

bool ogs_pfcp_handle_remove_bar(ogs_pfcp_sess_t *sess,
        ogs_pfcp_tlv_remove_bar_t *message,
        uint8_t *cause_value, uint16_t *offending_ie_value)
{
    ogs_assert(sess);
    ogs_assert(message);

    if (message->presence == 0)
        return false;

    if (message->bar_id.presence == 0) {
        ogs_error("No BAR-ID");
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
        *offending_ie_value = OGS_PFCP_BAR_ID_TYPE;
        return false;
    }

    if (sess->bar && sess->bar->id == message->bar_id.u8) {
        ogs_pfcp_bar_delete(sess->bar);
        return true;
    }

    ogs_error("[%p] Unknown BAR-ID[%d]", sess->bar, message->bar_id.u8);
    *cause_value = OGS_PFCP_CAUSE_SESSION_CONTEXT_NOT_FOUND;
    return false;
}

/* The SRR of a Create SRR or an Update SRR: the QoS monitoring control of one QoS flow (TS 29.244 V19.6.0 clause 5.39.2) */
ogs_pfcp_srr_t *ogs_pfcp_handle_srr(ogs_pfcp_sess_t *sess, bool create,
        ogs_tlv_octet_t *srr_id, ogs_tlv_octet_t *control,
        uint8_t *cause_value, uint16_t *offending_ie_value)
{
    ogs_pfcp_srr_t *srr = NULL;
    ogs_pfcp_qos_monitoring_control_t parsed;

    ogs_assert(sess);
    if (!srr_id || srr_id->len < 1) {
        ogs_error("No SRR ID");
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
        *offending_ie_value = OGS_PFCP_SRR_ID_TYPE;
        return NULL;
    }
    if (control && control->len) {
        if (ogs_pfcp_parse_qos_monitoring_control(&parsed, control) < 0) {
            *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
            *offending_ie_value = OGS_PFCP_QOS_MONITORING_PER_QOS_FLOW_CONTROL_INFORMATION_TYPE;
            return NULL;
        }
    }
    srr = create ? ogs_pfcp_srr_find_or_add(sess, ((uint8_t *)srr_id->data)[0]) :
        ogs_pfcp_srr_find(sess, ((uint8_t *)srr_id->data)[0]);
    if (!srr) {
        ogs_error("Cannot find SRR-ID[%d]", ((uint8_t *)srr_id->data)[0]);
        *cause_value = OGS_PFCP_CAUSE_RULE_CREATION_MODIFICATION_FAILURE;
        *offending_ie_value = OGS_PFCP_SRR_ID_TYPE;
        return NULL;
    }
    if (control && control->len) {
        srr->qos_monitoring_presence = true;
        memcpy(&srr->qos_monitoring, &parsed, sizeof(parsed));
    }
    return srr;
}

ogs_pfcp_urr_t *ogs_pfcp_handle_create_urr(ogs_pfcp_sess_t *sess,
        ogs_pfcp_tlv_create_urr_t *message,
        uint8_t *cause_value, uint16_t *offending_ie_value)
{
    int16_t decoded;
    ogs_pfcp_urr_t *urr = NULL;

    ogs_assert(message);
    ogs_assert(sess);

    if (message->presence == 0)
        return NULL;

    if (message->urr_id.presence == 0) {
        ogs_error("No URR-ID");
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
        *offending_ie_value = OGS_PFCP_URR_ID_TYPE;
        return NULL;
    }

    urr = ogs_pfcp_urr_find_or_add(sess, message->urr_id.u32);
    if (!urr) {
        ogs_error("Cannot allocate URR-ID[%d]", message->urr_id.u32);
        *cause_value = OGS_PFCP_CAUSE_NO_RESOURCES_AVAILABLE;
        *offending_ie_value = OGS_PFCP_URR_ID_TYPE;
        return NULL;
    }

    if (message->measurement_method.presence == 0) {
        ogs_error("No Measurement Method");
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
        *offending_ie_value = OGS_PFCP_MEASUREMENT_METHOD_TYPE;
        return NULL;
    }

    if (message->reporting_triggers.presence == 0) {
        ogs_error("No Reporting Triggers");
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
        *offending_ie_value = OGS_PFCP_REPORTING_TRIGGERS_TYPE;
        return NULL;
    }

    urr->meas_method = message->measurement_method.u8;
    urr->rep_triggers.reptri_5 = (message->reporting_triggers.u24 >> 16) & 0xFF;
    urr->rep_triggers.reptri_6 = (message->reporting_triggers.u24 >> 8) & 0xFF;
    urr->rep_triggers.reptri_7 = message->reporting_triggers.u24 & 0xFF;

    /* Clear optional/presence-driven fields to prevent stale state
     * when find_or_add() returns an already-existing URR */
    urr->meas_period = 0;
    memset(&urr->vol_threshold, 0, sizeof(urr->vol_threshold));
    memset(&urr->vol_quota, 0, sizeof(urr->vol_quota));
    urr->event_threshold = 0;
    urr->event_quota = 0;
    urr->time_threshold = 0;
    urr->time_quota = 0;
    urr->quota_holding_time = 0;
    memset(&urr->dropped_dl_traffic_threshold, 0,
            sizeof(urr->dropped_dl_traffic_threshold));
    urr->quota_validity_time = 0;
    memset(&urr->meas_info, 0, sizeof(urr->meas_info));

    if (message->measurement_period.presence) {
        urr->meas_period = message->measurement_period.u32;
    }

    if (message->volume_threshold.presence &&
        (urr->meas_method & OGS_PFCP_MEASUREMENT_METHOD_VOLUME)) {
        decoded = ogs_pfcp_parse_volume(
                &urr->vol_threshold, &message->volume_threshold);
        if (message->volume_threshold.len != decoded) {
            ogs_error("Invalid Volume Threshold");
            *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
            *offending_ie_value = OGS_PFCP_VOLUME_THRESHOLD_TYPE;
            return NULL;
        }
    }

    if (message->volume_quota.presence &&
        (urr->meas_method & OGS_PFCP_MEASUREMENT_METHOD_VOLUME)) {
        decoded = ogs_pfcp_parse_volume(
                &urr->vol_quota, &message->volume_quota);
        if (message->volume_quota.len != decoded) {
            ogs_error("Invalid Volume Quota");
            *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
            *offending_ie_value = OGS_PFCP_VOLUME_QUOTA_TYPE;
            return NULL;
        }
    }

    if (message->event_threshold.presence &&
        (urr->meas_method & OGS_PFCP_MEASUREMENT_METHOD_EVENT)) {
        urr->event_threshold = message->event_threshold.u32;
    }

    if (message->event_quota.presence &&
        (urr->meas_method & OGS_PFCP_MEASUREMENT_METHOD_EVENT)) {
        urr->event_quota = message->event_quota.u32;
    }

    if (message->time_threshold.presence &&
        (urr->meas_method & OGS_PFCP_MEASUREMENT_METHOD_DURATION)) {
        urr->time_threshold = message->time_threshold.u32;
    }

    if (message->time_quota.presence &&
        (urr->meas_method & OGS_PFCP_MEASUREMENT_METHOD_DURATION)) {
        urr->time_quota = message->time_quota.u32;
    }

    if (message->quota_holding_time.presence) {
        urr->quota_holding_time = message->quota_holding_time.u32;
    }

    if (message->dropped_dl_traffic_threshold.presence) {
        decoded = ogs_pfcp_parse_dropped_dl_traffic_threshold(
                &urr->dropped_dl_traffic_threshold,
                &message->dropped_dl_traffic_threshold);
        if (message->dropped_dl_traffic_threshold.len != decoded) {
            ogs_error("Invalid Dropped DL Traffic Threshold");
            *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
            *offending_ie_value = OGS_PFCP_DROPPED_DL_TRAFFIC_THRESHOLD_TYPE;
            return NULL;
        }
    }

    if (message->quota_validity_time.presence) {
        urr->quota_validity_time = message->quota_validity_time.u32;
    }

    if (message->measurement_information.presence &&
        message->measurement_information.len >= 1) {
        urr->meas_info.octet5 = *((unsigned char *)message->measurement_information.data);
        /* a URR with ASPOC measures from the start unless CIAM and INAM are both set; INAM pauses any other URR.
         * Basis: 3GPP TS 29.244 V19.6.0, clauses 5.30 and 8.2.68. */
        urr->inactive = urr->meas_info.inam && (!urr->meas_info.aspoc || urr->meas_info.ciam);
    }

    return urr;
}

ogs_pfcp_urr_t *ogs_pfcp_handle_update_urr(ogs_pfcp_sess_t *sess,
        ogs_pfcp_tlv_update_urr_t *message,
        uint8_t *cause_value, uint16_t *offending_ie_value)
{
    int16_t decoded;
    ogs_pfcp_urr_t *urr = NULL;

    ogs_assert(message);
    ogs_assert(sess);

    if (message->presence == 0)
        return NULL;

    if (message->urr_id.presence == 0) {
        ogs_error("No URR-ID");
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
        *offending_ie_value = OGS_PFCP_URR_ID_TYPE;
        return NULL;
    }

    urr = ogs_pfcp_urr_find(sess, message->urr_id.u32);
    if (!urr) {
        ogs_error("Cannot find URR-ID[%d] in PDR", message->urr_id.u32);
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
        *offending_ie_value = OGS_PFCP_URR_ID_TYPE;
        return NULL;
    }

    if (message->measurement_method.presence)
        urr->meas_method = message->measurement_method.u8;

    if (message->reporting_triggers.presence) {
        urr->rep_triggers.reptri_5 = (message->reporting_triggers.u24 >> 16) & 0xFF;
        urr->rep_triggers.reptri_6 = (message->reporting_triggers.u24 >> 8) & 0xFF;
        urr->rep_triggers.reptri_7 = message->reporting_triggers.u24 & 0xFF;
    }

    if (message->measurement_period.presence) {
        urr->meas_period = message->measurement_period.u32;
    }

    if (message->volume_threshold.presence &&
        (urr->meas_method & OGS_PFCP_MEASUREMENT_METHOD_VOLUME)) {
        decoded = ogs_pfcp_parse_volume(
                &urr->vol_threshold, &message->volume_threshold);
        if (message->volume_threshold.len != decoded) {
            ogs_error("Invalid Volume Threshold");
            *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
            *offending_ie_value = OGS_PFCP_VOLUME_THRESHOLD_TYPE;
            return NULL;
        }
    }

    if (message->volume_quota.presence &&
        (urr->meas_method & OGS_PFCP_MEASUREMENT_METHOD_VOLUME)) {
        decoded = ogs_pfcp_parse_volume(
                &urr->vol_quota, &message->volume_quota);
        if (message->volume_quota.len != decoded) {
            ogs_error("Invalid Volume Quota");
            *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
            *offending_ie_value = OGS_PFCP_VOLUME_QUOTA_TYPE;
            return NULL;
        }
    }

    if (message->event_threshold.presence &&
        (urr->meas_method & OGS_PFCP_MEASUREMENT_METHOD_EVENT)) {
        urr->event_threshold = message->event_threshold.u32;
    }

    if (message->event_quota.presence &&
        (urr->meas_method & OGS_PFCP_MEASUREMENT_METHOD_EVENT)) {
        urr->event_quota = message->event_quota.u32;
    }

    if (message->time_threshold.presence &&
        (urr->meas_method & OGS_PFCP_MEASUREMENT_METHOD_DURATION)) {
        urr->time_threshold = message->time_threshold.u32;
    }

    if (message->time_quota.presence &&
        (urr->meas_method & OGS_PFCP_MEASUREMENT_METHOD_DURATION)) {
        urr->time_quota = message->time_quota.u32;
    }

    if (message->quota_holding_time.presence) {
        urr->quota_holding_time = message->quota_holding_time.u32;
    }

    if (message->dropped_dl_traffic_threshold.presence) {
        decoded = ogs_pfcp_parse_dropped_dl_traffic_threshold(
                &urr->dropped_dl_traffic_threshold,
                &message->dropped_dl_traffic_threshold);
        if (message->dropped_dl_traffic_threshold.len != decoded) {
            ogs_error("Invalid Dropped DL Traffic Threshold");
            *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
            *offending_ie_value = OGS_PFCP_DROPPED_DL_TRAFFIC_THRESHOLD_TYPE;
            return NULL;
        }
    }

    if (message->quota_validity_time.presence) {
        urr->quota_validity_time = message->quota_validity_time.u32;
    }

    if (message->measurement_information.presence &&
        message->measurement_information.len >= 1) {
        urr->meas_info.octet5 = *((unsigned char *)message->measurement_information.data);
        /* INAM of an ASPOC URR is read only with CIAM; the one of any other URR always is.
         * Basis: 3GPP TS 29.244 V19.6.0, clauses 5.30 and 8.2.68. */
        if (!urr->meas_info.aspoc || urr->meas_info.ciam)
            urr->inactive = urr->meas_info.inam;
    }

    return urr;
}

bool ogs_pfcp_handle_remove_urr(ogs_pfcp_sess_t *sess,
        ogs_pfcp_tlv_remove_urr_t *message,
        uint8_t *cause_value, uint16_t *offending_ie_value)
{
    ogs_pfcp_urr_t *urr = NULL;

    ogs_assert(sess);
    ogs_assert(message);

    if (message->presence == 0)
        return false;

    if (message->urr_id.presence == 0) {
        ogs_error("No URR-ID");
        *cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
        *offending_ie_value = OGS_PFCP_URR_ID_TYPE;
        return false;
    }

    urr = ogs_pfcp_urr_find(sess, message->urr_id.u32);
    if (!urr) {
        ogs_warn("Unknown URR-ID[%d] in Remove URR (already removed?)",
                message->urr_id.u32);
        return true;
    }

    ogs_pfcp_urr_remove(urr);

    return true;
}
