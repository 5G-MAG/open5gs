/*
 * Copyright (C) 2019-2023 by Sukchan Lee <acetcom@gmail.com>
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

#include "context.h"
#include "n4mb-handler.h"
#include "path-management.h"
#include "mbs-report.h"
#include "mbs-charging.h"

#if HAVE_NETINET_IP_H
#include <netinet/ip.h>
#endif

#if HAVE_NETINET_IP6_H
#include <netinet/ip6.h>
#endif

#if HAVE_NETINET_IP_ICMP_H
#include <netinet/ip_icmp.h>
#endif

#if HAVE_NETINET_ICMP6_H
#include <netinet/icmp6.h>
#endif

#if HAVE_SYS_IOCTL_H
#include <sys/ioctl.h>
#endif

#if HAVE_NET_IF_DL_H
#include <net/if_dl.h>
#endif

#if HAVE_IFADDRS_H
#include <ifaddrs.h>
#endif

#include "arp-nd.h"
#include "event.h"
#include "gtp-path.h"
#include "qos-monitoring.h"
#include "l4s.h"
#include "pdu-set.h"
#include "pfcp-path.h"
#include "rule-match.h"
#include "mbs-n19mb.h"
#include "ip-multicast.h"
#include "pim.h"

#define UPF_GTP_HANDLED     1

const uint8_t proxy_mac_addr[] = { 0x0e, 0x00, 0x00, 0x00, 0x00, 0x01 };

static ogs_pkbuf_pool_t *packet_pool = NULL;

static void upf_gtp_handle_multicast(ogs_pkbuf_t *recvbuf);
static ogs_pkbuf_t *n19mb_clone(const ogs_pkbuf_t *pkbuf);
static void n19mb_forward(upf_sess_t *sess, ogs_pfcp_pdr_t *pdr, ogs_pkbuf_t *pkbuf, ogs_gtp2_header_desc_t *header_desc);

static int check_framed_routes(upf_sess_t *sess, int family, uint32_t *addr)
{
    int i = 0;
    ogs_ipsubnet_t *routes = family == AF_INET ?
        sess->ipv4_framed_routes : sess->ipv6_framed_routes;

    if (!routes)
        return false;

    for (i = 0; i < OGS_MAX_NUM_OF_FRAMED_ROUTES_IN_PDI; i++) {
        uint32_t *sub = routes[i].sub;
        uint32_t *mask = routes[i].mask;

        if (!routes[i].family)
            break;

        if (family == AF_INET) {
            if (sub[0] == (addr[0] & mask[0]))
                return true;
        } else {
            if (sub[0] == (addr[0] & mask[0]) &&
                sub[1] == (addr[1] & mask[1]) &&
                sub[2] == (addr[2] & mask[2]) &&
                sub[3] == (addr[3] & mask[3]))
                return true;
        }
    }
    return false;
}

static uint16_t _get_eth_type(uint8_t *data, uint len) {
    if (len > ETHER_HDR_LEN) {
        struct ether_header *hdr = (struct ether_header*)data;
        return htobe16(hdr->ether_type);
    }
    return 0;
}

static void _gtpv1_tun_recv_common_cb(
        short when, ogs_socket_t fd, bool has_eth, void *data)
{
    ogs_pkbuf_t *recvbuf = NULL;
    upf_mbs_sess_t *mbs_sess = NULL;

    recvbuf = ogs_tun_read(fd, packet_pool);
    if (!recvbuf) {
        ogs_warn("ogs_tun_read() failed");
        return;
    }

    if (has_eth) {
        ogs_pkbuf_t *replybuf = NULL;
        uint16_t eth_type = _get_eth_type(recvbuf->data, recvbuf->len);
        uint8_t size;

        if (eth_type == ETHERTYPE_ARP) {
            if (is_arp_req(recvbuf->data, recvbuf->len) &&
                    upf_sess_find_by_ipv4(
                        arp_parse_target_addr(recvbuf->data, recvbuf->len))) {
                replybuf = ogs_pkbuf_alloc(packet_pool, OGS_MAX_PKT_LEN);
                ogs_assert(replybuf);
                ogs_pkbuf_reserve(replybuf, OGS_TUN_MAX_HEADROOM);
                ogs_pkbuf_put(replybuf, OGS_MAX_PKT_LEN-OGS_TUN_MAX_HEADROOM);
                size = arp_reply(replybuf->data, recvbuf->data, recvbuf->len,
                    proxy_mac_addr);
                ogs_pkbuf_trim(replybuf, size);
                ogs_info("[SEND] reply to ARP request: %u", size);
            } else {
                goto cleanup;
            }
        } else if (eth_type == ETHERTYPE_IPV6 &&
                    is_nd_req(recvbuf->data, recvbuf->len)) {
            replybuf = ogs_pkbuf_alloc(packet_pool, OGS_MAX_PKT_LEN);
            ogs_assert(replybuf);
            ogs_pkbuf_reserve(replybuf, OGS_TUN_MAX_HEADROOM);
            ogs_pkbuf_put(replybuf, OGS_MAX_PKT_LEN-OGS_TUN_MAX_HEADROOM);
            size = nd_reply(replybuf->data, recvbuf->data, recvbuf->len,
                proxy_mac_addr);
            ogs_pkbuf_trim(replybuf, size);
            ogs_info("[SEND] reply to ND solicit: %u", size);
        }
        if (replybuf) {
            if (ogs_tun_write(fd, replybuf) != OGS_OK)
                ogs_warn("ogs_tun_write() for reply failed");

            ogs_pkbuf_free(replybuf);
            goto cleanup;
        }
        if (eth_type != ETHERTYPE_IP && eth_type != ETHERTYPE_IPV6) {
            ogs_error("[DROP] Invalid eth_type [%x]]", eth_type);
            ogs_log_hexdump(OGS_LOG_ERROR, recvbuf->data, recvbuf->len);
            goto cleanup;
        }
        ogs_pkbuf_pull(recvbuf, ETHER_HDR_LEN);
    }

    mbs_sess = upf_mbs_sess_find_by_ssm(recvbuf);

    upf_gtpv1_receive_buffer_for_mbs_sess(recvbuf, mbs_sess);

    return;

cleanup:
    ogs_pkbuf_free(recvbuf);
}

/* The packets the FAR of the PDR holds, and whether it holds one that this PDR matched */
static uint32_t far_of_pdr_buffered(const ogs_pfcp_pdr_t *pdr)
{
    return pdr->far ? pdr->far->num_of_buffered_gtpu : 0;
}

static bool far_buffers_pdr(const ogs_pfcp_pdr_t *pdr)
{
    uint32_t i;

    if (!pdr->far)
        return false;
    for (i = 0; i < pdr->far->num_of_buffered_gtpu; i++)
        if (pdr->far->buffered_gtpu_pdr_id[i] == pdr->id)
            return true;
    return false;
}

/* Whether a QER of the list of the PDR after its first one keeps the downlink packet from passing: its gate is closed, or the packet is
 * above its Maximum Bitrate (the Session-AMBR for the QER that all the PDRs of the non-GBR QoS flows refer to). The gates of all of them
 * are looked at before the bit rates, so that a packet that a gate drops takes nothing from the bucket of another QER.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 7.5.2.5. */
static bool listed_qers_block(const ogs_pfcp_pdr_t *pdr, uint32_t octets)
{
    int i;

    for (i = 0; i < pdr->num_of_qer_more; i++)
        if (pdr->qer_more[i]->gate_status.downlink == OGS_PFCP_GATE_CLOSE)
            return true;
    for (i = 0; i < pdr->num_of_qer_more; i++)
        if (!ogs_pfcp_qer_rate_allow(pdr->qer_more[i], true, octets, ogs_get_monotonic_time(), upf_self()->qer_averaging_window))
            return true;
    return false;
}

/* A copy of the IP multicast packet of N6 is the downlink packet of the PFCP session for the DL PDR of the flow */
static void ipmc_forward(upf_sess_t *sess, ogs_pfcp_pdr_t *pdr, void *data)
{
    ogs_pkbuf_t *copy = n19mb_clone(data);

    if (copy)
        n19mb_forward(sess, pdr, copy, NULL);
}

bool upf_gtpv1_send_to_session(upf_sess_t *sess, const uint8_t *packet, size_t len)
{
    ogs_pfcp_pdr_t *pdr = NULL;
    ogs_pkbuf_t *pkbuf = NULL;

    ogs_assert(sess);
    ogs_assert(packet);

    ogs_list_for_each(&sess->pfcp.pdr_list, pdr)
        if (pdr->src_if == OGS_PFCP_INTERFACE_CORE && pdr->far)
            break;
    if (!pdr) {
        ogs_debug("The PFCP session has no DL PDR for the core to send an IP packet down");
        return false;
    }
    if (len > OGS_MAX_PKT_LEN - OGS_TUN_MAX_HEADROOM - 40)
        return false;
    pkbuf = ogs_pkbuf_alloc(packet_pool, OGS_MAX_PKT_LEN);
    if (!pkbuf)
        return false;
    ogs_pkbuf_reserve(pkbuf, OGS_TUN_MAX_HEADROOM + 40);
    ogs_pkbuf_put_data(pkbuf, packet, len);
    n19mb_forward(sess, pdr, pkbuf, NULL);
    return true;
}

void upf_gtpv1_receive_buffer_for_mbs_sess(ogs_pkbuf_t *recvbuf, upf_mbs_sess_t *mbs_sess)
{
    upf_sess_t *sess = NULL;
    ogs_pfcp_pdr_t *pdr = NULL;
    ogs_pfcp_pdr_t *fallback_pdr = NULL;
    ogs_pfcp_far_t *far = NULL;
    ogs_pfcp_user_plane_report_t report;
    int i;

    /* An MBS session is what upf_mbs_sess_find_by_ssm() and the ingress tunnel give: the lookups of MBS sessions
     * have their own hashes. A session without a low layer SSM (unicast transport only, no PLLSSM) is one too. */
    if (mbs_sess) {
        ogs_debug("MBS type sess");
        upf_mbs_note_activity(mbs_sess);    /* user plane activity of the session (TS 29.244 cl. 5.11.2) */
    } else if (upf_ipmc_is_routed_multicast(recvbuf)) {
        /* IPTV: the traffic of an IP multicast flow goes to each PFCP session that has joined it, by its DL PDR for the flow.
         * Basis: 3GPP TS 29.244 V19.6.0, clause 5.25. */
        upf_ipmc_foreach_target(recvbuf, ipmc_forward, recvbuf);
        ogs_pkbuf_free(recvbuf);
        return;
    } else {
        sess = upf_sess_find_by_ue_ip_address(recvbuf);
        if (sess == NULL) {
            ogs_pkbuf_free(recvbuf);
            return;
        }
    }

    ogs_list_t *pdr_list;
    if (sess != NULL)
        pdr_list = &sess->pfcp.pdr_list;
    else if (mbs_sess != NULL)
        pdr_list = &mbs_sess->pfcp.pdr_list;

    if (mbs_sess) {
        /* TS 29.244 cl. 5.2.1: "find the first PDR matching the incoming packet, among all the PDRs provisioned for
         * this PFCP session, starting with the PDRs with the highest precedence ... Only the highest precedence PDR
         * matching the packet shall be selected"; "The UP function should drop packets unmatched by any PDRs." The
         * Apply Action of the FAR of that PDR then says what is done with it (DROP drops it, FSSM and MBSU forward it). */
        ogs_list_for_each(pdr_list, pdr) {
            ogs_assert(pdr->far);
            if (pdr->src_if != OGS_PFCP_INTERFACE_CORE)
                continue;
            if (ogs_list_first(&pdr->rule_list) && ogs_pfcp_pdr_rule_find_by_packet(pdr, recvbuf) == NULL)
                continue;
            break;
        }
        if (!pdr) {
            ogs_debug("MBS data discarded: no PDR of the MBS session matches the packet");
            ogs_pkbuf_free(recvbuf);
            return;
        }
    } else
    ogs_list_for_each(pdr_list, pdr) {
        far = pdr->far;
        ogs_assert(far);

        /* Check if PDR is Downlink */
        if (pdr->src_if != OGS_PFCP_INTERFACE_CORE)
            continue;

        /* Save the Fallback PDR : Lowest precedence downlink PDR */
        fallback_pdr = pdr;

        /* MBSU: the destinations are the FAR's remote GTP-U peers, each with its own interface and outer header */
        if ((far->apply_action & OGS_PFCP_APPLY_ACTION_MBSU) && !ogs_list_empty(&far->mbs_unicast_list)) {
            if (ogs_list_first(&pdr->rule_list) &&
                ogs_pfcp_pdr_rule_find_by_packet(pdr, recvbuf) == NULL)
                continue;
            break;
        }

        /* Check if FAR is Downlink */
        if (far->dst_if != OGS_PFCP_INTERFACE_ACCESS)
            continue;

        /* Check if Outer header creation */
        if (far->outer_header_creation.ip4 == 0 &&
            far->outer_header_creation.ip6 == 0 &&
            far->outer_header_creation.udp4 == 0 &&
            far->outer_header_creation.udp6 == 0 &&
            far->outer_header_creation.gtpu4 == 0 &&
            far->outer_header_creation.gtpu6 == 0 &&
            far->outer_header_creation.ssm_c_teid == 0)
            continue;

        /* Check if Rule List in PDR */
        if (ogs_list_first(&pdr->rule_list) &&
            ogs_pfcp_pdr_rule_find_by_packet(pdr, recvbuf) == NULL)
            continue;

        break;
    }

    if (!pdr)
        pdr = fallback_pdr;

    if (!pdr) {
        if (ogs_global_conf()->parameter.multicast) {
            upf_gtp_handle_multicast(recvbuf);
        }
        ogs_pkbuf_free(recvbuf);
        return;
    }

    /* TS 29.244 V19.6.0 clause 8.2.26: the Apply Action DROP of the FAR of the selected PDR is a request to drop the packets; they are not held for
     * a later Update FAR either (a FAR without a destination holds the packets of the other actions). */
    if (mbs_sess && upf_mbs_far_drops_packets(pdr->far)) {
        ogs_debug("MBS data dropped: the Apply Action of FAR[%d] is DROP", pdr->far->id);
        ogs_pkbuf_free(recvbuf);
        return;
    }

    /* The Maximum Bitrate of the QER is enforced on the MBS session's flow */
    if (!sess && pdr->qer && !upf_mbs_qer_admits(pdr->qer, recvbuf->len, ogs_get_monotonic_time())) {
        ogs_debug("MBS data discarded: the Maximum Bitrate of the QER is used up");
        ogs_pkbuf_free(recvbuf);
        return;
    }

    /* The other QERs of the list of the PDR (the one that the PDRs of the non-GBR flows share, the Session-AMBR) bound the packet as the
     * first QER does */
    if (!sess && listed_qers_block(pdr, recvbuf->len)) {
        ogs_debug("MBS data discarded: the QER of the Session-AMBR gates or limits it");
        ogs_pkbuf_free(recvbuf);
        return;
    }

    /* TS 29.244 clause 5.4.2 and 8.2.7: a closed downlink gate of the QER drops the packet */
    if (pdr->qer && pdr->qer->gate_status.downlink == OGS_PFCP_GATE_CLOSE) {
        ogs_debug("DL packet dropped, the gate of QER[%d] is closed", pdr->qer->id);
        ogs_pkbuf_free(recvbuf);
        return;
    }

    /* TS 29.244 clause 7.5.2.5: the maximum bit rate of the QER is enforced, a packet above it is dropped */
    if (sess && pdr->qer && !ogs_pfcp_qer_rate_allow(pdr->qer, true, recvbuf->len, ogs_get_monotonic_time(), upf_self()->qer_averaging_window)) {
        ogs_debug("DL packet dropped, QER[%d] is above its maximum bit rate", pdr->qer->id);
        ogs_pkbuf_free(recvbuf);
        return;
    }

    if (sess && listed_qers_block(pdr, recvbuf->len)) {
        ogs_debug("DL packet dropped, a QER of the list of PDR[%d] gates or limits it", pdr->id);
        ogs_pkbuf_free(recvbuf);
        return;
    }

    /* Increment total & dl octets + pkts: skipped on the MBS-session branch, where sess is NULL
     * (upf_sess_urr_acc_add() dereferences sess->urr_acc[...]); the MBS charging is done below */
    if (sess) {
        for (i = 0; i < pdr->num_of_urr; i++)
            upf_sess_urr_acc_add(sess, pdr->urr[i], recvbuf->len, false);
    }

    /* TS 29.244 cl. 5.2.3: "When instructed to buffer and notify the CP function about the arrival of a DL packet, the UP function shall
     * notify the CP function, when it receives a first downlink packet for each QoS flow for a given FAR (in 5GC), by sending a PFCP Session
     * Report Request including a Downlink Data Report IE identifying the PDR(s) for which downlink packets have been received": BUFF with
     * NOCP; the PDR identifies the flow, so the first packet of each PDR in the buffer of its FAR is the one. */
    if (mbs_sess) {
        uint32_t held = far_of_pdr_buffered(pdr);
        bool notify = pdr->far && (pdr->far->apply_action & OGS_PFCP_APPLY_ACTION_BUFF) &&
            (pdr->far->apply_action & OGS_PFCP_APPLY_ACTION_NOCP) && !far_buffers_pdr(pdr);

        /* MBS charging: the volume of the MBS data that is sent to at least one destination, once (TS 29.244 cl. 5.34.2.5 NOTE) */
        bool counted = pdr->far && upf_mbs_far_has_destination(pdr->far);
        uint32_t octets = recvbuf->len;

        ogs_assert(true == ogs_pfcp_up_handle_pdr(
                    pdr, OGS_GTPU_MSGTYPE_GPDU, 0, NULL, recvbuf, &report));
        if (counted)
            upf_mbs_urr_account(mbs_sess, octets);
        if (notify && pdr->far->num_of_buffered_gtpu > held)
            upf_mbs_report_dl_data_event(mbs_sess, pdr->id, pdr->qer ? pdr->qer->qfi : 0);
        return;
    }

    /* ECN marking for L4S of the downlink packets (TS 29.244 V19.6.0 clause 5.38.1) */
    if (pdr->qer && pdr->qer->ecn_marking_l4s)
        upf_l4s_mark(recvbuf, pdr->qer->ecn_dl);

    /* PDU Set marking of the downlink packets of the QoS flow (clause 5.38.3) */
    if (pdr->qer && pdr->qer->pdu_set_marking)
        upf_pdu_set_mark(pdr, recvbuf);

    ogs_assert(true == ogs_pfcp_up_handle_pdr(
                pdr, OGS_GTPU_MSGTYPE_GPDU, 0, NULL, recvbuf, &report));

    /*
     * Issue #2210, Discussion #2208, #2209
     *
     * Metrics reduce data plane performance.
     * It should not be used on the UPF/SGW-U data plane
     * until this issue is resolved.
     */
#if 0
    upf_metrics_inst_global_inc(UPF_METR_GLOB_CTR_GTP_OUTDATAPKTN3UPF);
    upf_metrics_inst_by_qfi_add(pdr->qer->qfi,
        UPF_METR_CTR_GTP_OUTDATAVOLUMEQOSLEVELN3UPF, recvbuf->len);
#endif

    if (report.type.downlink_data_report) {
                // Skipped on the MBS-session branch. UPF_SESS() is ogs_container_of(pdr->sess, upf_sess_t, pfcp),
                // valid only when the embedded ogs_pfcp_sess_t belongs to a real upf_sess_t; here pdr->sess is
                // embedded in a differently-laid-out upf_mbs_sess_t, so it would yield a mistyped pointer and read
                // and write SEID, PFCP node and session id at the wrong offsets, on a path shared with ordinary UE
                // sessions. NOT IMPLEMENTED: the MBS-session Downlink Data Report.
                // upf_pfcp_send_session_report_request() has no upf_mbs_sess_t-typed counterpart, needing a pool id
                // to box into the PFCP transaction's timeout callback data that upf_mbs_sess_t does not have.
        if (sess) {
            report.downlink_data.pdr_id = pdr->id;
            if (pdr->qer && pdr->qer->qfi)
                report.downlink_data.qfi = pdr->qer->qfi; /* for 5GC */

            ogs_assert(OGS_OK ==
                upf_pfcp_send_session_report_request(sess, &report));
        } else {
            ogs_warn("Downlink Data Report requested for an MBS session -- not yet implemented, skipping");
        }
    }

    /*
     * The ogs_pfcp_up_handle_pdr() function
     * buffers or frees the Packet Buffer(pkbuf) memory.
     */
}

static void _gtpv1_tun_recv_cb(short when, ogs_socket_t fd, void *data)
{
    _gtpv1_tun_recv_common_cb(when, fd, false, data);
}

static void _gtpv1_tun_recv_eth_cb(short when, ogs_socket_t fd, void *data)
{
    _gtpv1_tun_recv_common_cb(when, fd, true, data);
}

/* A copy of the packet with the room for the headers the copy gets, which does not share its memory with the packet */
static ogs_pkbuf_t *n19mb_clone(const ogs_pkbuf_t *pkbuf)
{
    ogs_pkbuf_t *copy = NULL;

    if (pkbuf->len > OGS_MAX_PKT_LEN - OGS_TUN_MAX_HEADROOM - 40) {
        ogs_error("[DROP] MBS data of %d octets is too long to be copied", pkbuf->len);
        return NULL;
    }
    copy = ogs_pkbuf_alloc(packet_pool, OGS_MAX_PKT_LEN);
    if (!copy) {
        ogs_error("ogs_pkbuf_alloc() failed");
        return NULL;
    }
    ogs_pkbuf_reserve(copy, OGS_TUN_MAX_HEADROOM + 40);
    ogs_pkbuf_put_data(copy, pkbuf->data, pkbuf->len);

    return copy;
}

/* The downlink packet of the PDR of a PFCP session, as it is for the packets that come from the TUN device (the header description is
 * the one of the N19mb packet, none for the IP multicast traffic of N6) */
static void n19mb_forward(upf_sess_t *sess, ogs_pfcp_pdr_t *pdr, ogs_pkbuf_t *pkbuf, ogs_gtp2_header_desc_t *header_desc)
{
    ogs_pfcp_user_plane_report_t report;
    int i;

    /* A closed downlink gate of the QER drops the packet of the MBS session as it does a packet of a PDU session.
     * Basis: 3GPP TS 29.244 V19.6.0, clause 5.4.3. */
    if (pdr->qer && pdr->qer->gate_status.downlink == OGS_PFCP_GATE_CLOSE) {
        ogs_debug("MBS data dropped, the gate of QER[%d] is closed", pdr->qer->id);
        ogs_pkbuf_free(pkbuf);
        return;
    }

    /* The maximum bit rate of the QER holds for the packet of the MBS session too, a packet above it is dropped.
     * Basis: 3GPP TS 29.244 V19.6.0, clause 7.5.2.5. */
    if (pdr->qer && !ogs_pfcp_qer_rate_allow(pdr->qer, true, pkbuf->len, ogs_get_monotonic_time(), upf_self()->qer_averaging_window)) {
        ogs_debug("MBS data dropped, QER[%d] is above its maximum bit rate", pdr->qer->id);
        ogs_pkbuf_free(pkbuf);
        return;
    }

    if (listed_qers_block(pdr, pkbuf->len)) {
        ogs_debug("MBS data dropped, a QER of the list of PDR[%d] gates or limits it", pdr->id);
        ogs_pkbuf_free(pkbuf);
        return;
    }

    /* The volume is measured for the PFCP session, which is the one the MBS data is sent to */
    for (i = 0; i < pdr->num_of_urr; i++)
        upf_sess_urr_acc_add(sess, pdr->urr[i], pkbuf->len, false);

    if (pdr->qer && pdr->qer->ecn_marking_l4s)
        upf_l4s_mark(pkbuf, pdr->qer->ecn_dl);
    if (pdr->qer && pdr->qer->pdu_set_marking)
        upf_pdu_set_mark(pdr, pkbuf);

    ogs_assert(true == ogs_pfcp_up_handle_pdr(
                pdr, OGS_GTPU_MSGTYPE_GPDU, 0, header_desc, pkbuf, &report));

    if (report.type.downlink_data_report) {
        report.downlink_data.pdr_id = pdr->id;
        if (pdr->qer && pdr->qer->qfi)
            report.downlink_data.qfi = pdr->qer->qfi;
        else
            report.downlink_data.qfi = header_desc ? header_desc->qos_flow_identifier : 0;

        ogs_assert(OGS_OK == upf_pfcp_send_session_report_request(sess, &report));
    }
}

/* The destination address of the IP packet is a multicast or a broadcast address (the limited broadcast, and the multicast groups) */
static bool packet_is_broadcast_or_multicast(const ogs_pkbuf_t *pkbuf)
{
    const struct ip *ip_h = (const struct ip *)pkbuf->data;

    if (pkbuf->len < sizeof(struct ip))
        return false;
    if (ip_h->ip_v == 4)
        return ip_h->ip_dst.s_addr == INADDR_BROADCAST || IN_MULTICAST(be32toh(ip_h->ip_dst.s_addr));
    if (ip_h->ip_v == 6 && pkbuf->len >= sizeof(struct ip6_hdr))
        return ((const struct ip6_hdr *)pkbuf->data)->ip6_dst.s6_addr[0] == 0xff;
    return false;
}

/* The source address of the IP packet is an address of the PFCP session (its UE address, or a framed route) */
static bool packet_source_is_known(upf_sess_t *sess, const ogs_pkbuf_t *pkbuf)
{
    const struct ip *ip_h = (const struct ip *)pkbuf->data;

    if (pkbuf->len < sizeof(struct ip))
        return false;
    if (ip_h->ip_v == 4 && sess->ipv4) {
        uint32_t src = ip_h->ip_src.s_addr;

        return src == sess->ipv4->addr[0] || check_framed_routes(sess, AF_INET, &src);
    }
    if (ip_h->ip_v == 6 && sess->ipv6 && pkbuf->len >= sizeof(struct ip6_hdr)) {
        uint32_t src[4];

        memcpy(src, ((const struct ip6_hdr *)pkbuf->data)->ip6_src.s6_addr, sizeof(src));
        return (src[0] == sess->ipv6->addr[0] && src[1] == sess->ipv6->addr[1]) || check_framed_routes(sess, AF_INET6, src);
    }
    return false;
}

/*
 * The PDRs of all PFCP sessions at the internal interface, with the Network Instance of the group, detect the packet the first step sent here.
 * Basis: 3GPP TS 29.244 V19.6.0, clauses 5.23.1 and 8.2.130; 3GPP TS 23.501 V19.9.0, clause 5.8.2.13.3.2.
 */
static void vn_internal_forward(upf_sess_t *src, ogs_pfcp_far_t *far, ogs_pkbuf_t *pkbuf)
{
    upf_sess_t *dst = NULL;
    ogs_pfcp_pdr_t *pdr = NULL;
    bool done = false;

    /* a broadcast or multicast packet whose source address the UPF does not know is not forwarded */
    if (packet_is_broadcast_or_multicast(pkbuf) && !packet_source_is_known(src, pkbuf)) {
        ogs_error("[DROP] 5G VN group: the source address of a broadcast or multicast packet is not known [NI:%s]", far->dnn ? far->dnn : "");
        ogs_pkbuf_free(pkbuf);
        return;
    }

    ogs_list_for_each(&upf_self()->sess_list, dst) {
        ogs_list_for_each(&dst->pfcp.pdr_list, pdr) {
            ogs_pkbuf_t *copy = NULL;

            if (pdr->src_if != OGS_PFCP_SRC_INTERFACE_5G_VN_INTERNAL)
                continue;
            if (!pdr->dnn || !far->dnn || ogs_strcasecmp(pdr->dnn, far->dnn) != 0)
                continue;
            if (!ogs_pfcp_pdr_packet_matches(pdr, pkbuf))
                continue;

            /* the first PDR of a PFCP session that matches detects the packet there; PRIUEAI: not for the PDU session it came from */
            if (!(pdr->carry_on.presence && pdr->carry_on.priueai && dst == src)) {
                copy = n19mb_clone(pkbuf);
                if (copy)
                    n19mb_forward(dst, pdr, copy, NULL);
            }
            /* DCARONI: the detection goes on with the PDRs of the other PFCP sessions; a unicast packet has one member to go to */
            if (!(pdr->carry_on.presence && pdr->carry_on.dcaroni))
                done = true;
            break;
        }
        if (done)
            break;
    }

    ogs_pkbuf_free(pkbuf);
}

/*
 * The MBS data that the UPF receives for an MBS session, from the N19mb DL tunnel or the multicast group, is replicated to all the PFCP
 * sessions that are associated with the MBS session, each of which forwards it by its DL PDR for the flow.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 5.34.3.2.
 */
static void n19mb_receive(upf_n19mb_t *n19mb, ogs_gtp2_header_desc_t *header_desc, ogs_pkbuf_t *pkbuf)
{
    upf_n19mb_assoc_t *assoc = NULL;

    ogs_debug("MBS data of QFI[%d] for the N19mb DL tunnel TEID[0x%x]", header_desc->qos_flow_identifier, n19mb->teid);

    ogs_list_for_each(&n19mb->assoc_list, assoc) {
        upf_sess_t *sess = assoc->sess;
        ogs_pfcp_pdr_t *pdr = NULL;
        ogs_pkbuf_t *copy = NULL;

        /* The PDR with the highest precedence that matches the packet receives it.
         * Basis: 3GPP TS 29.244 V19.6.0, clause 5.2.1. */
        ogs_list_for_each(&sess->pfcp.pdr_list, pdr) {
            if (!upf_n19mb_pdr_receives(n19mb, pdr))
                continue;
            if (pdr->qfi && pdr->qfi != header_desc->qos_flow_identifier)
                continue;
            if (ogs_list_first(&pdr->rule_list) && ogs_pfcp_pdr_rule_find_by_packet(pdr, pkbuf) == NULL)
                continue;
            break;
        }
        if (!pdr) {
            ogs_debug("MBS data not for a PDR of the PFCP session");
            continue;
        }
        ogs_assert(pdr->far);

        copy = n19mb_clone(pkbuf);
        if (!copy)
            continue;
        n19mb_forward(sess, pdr, copy, header_desc);
    }

    ogs_pkbuf_free(pkbuf);
}

/* A G-PDU that comes by the multicast group the UPF has joined for an MBS session: the packets are the ones with the C-TEID */
void upf_n19mb_mc_recv_cb(short when, ogs_socket_t fd, void *data)
{
    upf_n19mb_t *n19mb = data;
    ogs_gtp2_header_desc_t header_desc;
    ogs_pkbuf_t *pkbuf = NULL;
    ogs_sockaddr_t from;
    ssize_t size;
    int len;

    ogs_assert(fd != INVALID_SOCKET);
    ogs_assert(n19mb);

    pkbuf = ogs_pkbuf_alloc(packet_pool, OGS_MAX_PKT_LEN);
    ogs_assert(pkbuf);
    ogs_pkbuf_reserve(pkbuf, OGS_TUN_MAX_HEADROOM);
    ogs_pkbuf_put(pkbuf, OGS_MAX_PKT_LEN-OGS_TUN_MAX_HEADROOM);

    size = ogs_recvfrom(fd, pkbuf->data, pkbuf->len, 0, &from);
    if (size <= 0) {
        ogs_log_message(OGS_LOG_ERROR, ogs_socket_errno, "ogs_recvfrom() failed");
        goto cleanup;
    }
    ogs_pkbuf_trim(pkbuf, size);

    len = ogs_gtpu_parse_header(&header_desc, pkbuf);
    if (len < 0 || pkbuf->len <= len) {
        ogs_error("[DROP] Cannot decode GTPU packet of the multicast group");
        goto cleanup;
    }
    if (header_desc.type != OGS_GTPU_MSGTYPE_GPDU || header_desc.teid != n19mb->mc.c_teid) {
        ogs_debug("[DROP] Not a G-PDU with the C-TEID [type:%d TEID:0x%x]", header_desc.type, header_desc.teid);
        goto cleanup;
    }
    ogs_assert(ogs_pkbuf_pull(pkbuf, len));

    n19mb_receive(n19mb, &header_desc, pkbuf);
    return;

cleanup:
    ogs_pkbuf_free(pkbuf);
}

static void _gtpv1_u_recv_cb(short when, ogs_socket_t fd, void *data)
{
    int len;
    ssize_t size;
    char buf1[OGS_ADDRSTRLEN];
    char buf2[OGS_ADDRSTRLEN];

    upf_sess_t *sess = NULL;

    ogs_pkbuf_t *pkbuf = NULL;
    ogs_sock_t *sock = NULL;
    ogs_sockaddr_t from;

    ogs_gtp2_header_t *gtp_h = NULL;
    ogs_gtp2_header_desc_t header_desc;
    ogs_pfcp_user_plane_report_t report;

    ogs_assert(fd != INVALID_SOCKET);
    sock = data;
    ogs_assert(sock);

    pkbuf = ogs_pkbuf_alloc(packet_pool, OGS_MAX_PKT_LEN);
    ogs_assert(pkbuf);
    ogs_pkbuf_reserve(pkbuf, OGS_TUN_MAX_HEADROOM);
    ogs_pkbuf_put(pkbuf, OGS_MAX_PKT_LEN-OGS_TUN_MAX_HEADROOM);

    size = ogs_recvfrom(fd, pkbuf->data, pkbuf->len, 0, &from);
    if (size <= 0) {
        ogs_log_message(OGS_LOG_ERROR, ogs_socket_errno,
                "ogs_recv() failed");
        goto cleanup;
    }

    ogs_pkbuf_trim(pkbuf, size);

    ogs_assert(pkbuf);
    ogs_assert(pkbuf->len);

    gtp_h = (ogs_gtp2_header_t *)pkbuf->data;
    if (gtp_h->version != OGS_GTP2_VERSION_1) {
        ogs_error("[DROP] Invalid GTPU version [%d]", gtp_h->version);
        ogs_log_hexdump(OGS_LOG_ERROR, pkbuf->data, pkbuf->len);
        goto cleanup;
    }

    len = ogs_gtpu_parse_header(&header_desc, pkbuf);
    if (len < 0) {
        ogs_error("[DROP] Cannot decode GTPU packet");
        ogs_log_hexdump(OGS_LOG_ERROR, pkbuf->data, pkbuf->len);
        goto cleanup;
    }
    if (header_desc.type == OGS_GTPU_MSGTYPE_ECHO_REQ) {
        ogs_pkbuf_t *echo_rsp;

        ogs_info("[RECV] Echo Request from [%s]", OGS_ADDR(&from, buf1));
        echo_rsp = ogs_gtp2_handle_echo_req(pkbuf);
        ogs_expect(echo_rsp);
        if (echo_rsp) {
            ssize_t sent;

            /* Echo reply */
            ogs_info("[SEND] Echo Response to [%s]", OGS_ADDR(&from, buf1));

            sent = ogs_sendto(fd, echo_rsp->data, echo_rsp->len, 0, &from);
            if (sent < 0 || sent != echo_rsp->len) {
                ogs_log_message(OGS_LOG_ERROR, ogs_socket_errno,
                        "ogs_sendto() failed");
            }
            ogs_pkbuf_free(echo_rsp);
        }
        goto cleanup;
    }
    /*
     * An uplink packet of the NG-RAN with the QMP field (TS 29.244 V19.6.0 clause 5.24.4.3): the delay is measured from its time stamps;
     * without a T-PDU it is the monitoring response of the NG-RAN and goes no further.
     */
    if (header_desc.type == OGS_GTPU_MSGTYPE_GPDU &&
        (header_desc.qm.qmp || header_desc.congestion.ul_presence || header_desc.congestion.dl_presence) &&
        header_desc.pdu_type == OGS_GTP2_EXTENSION_HEADER_PDU_TYPE_UL_PDU_SESSION_INFORMATION) {
        ogs_pfcp_object_t *qm_object = ogs_pfcp_object_find_by_teid(header_desc.teid);

        if (qm_object && qm_object->type == OGS_PFCP_OBJ_SESS_TYPE) {
            if (header_desc.qm.qmp)
                upf_qos_monitoring_uplink(UPF_SESS((ogs_pfcp_sess_t *)qm_object), &header_desc, ogs_time_now());
            /* ECN marking for L4S: the congestion information of the NG-RAN (TS 29.244 V19.6.0 clause 5.38.1) */
            if (header_desc.congestion.ul_presence || header_desc.congestion.dl_presence)
                upf_l4s_congestion(UPF_SESS((ogs_pfcp_sess_t *)qm_object), &header_desc);
        }
        if (pkbuf->len <= len)
            goto cleanup;
    }

    if (header_desc.type == OGS_GTPU_MSGTYPE_ECHO_RSP) {
        /* the answer to an Echo Request of the path management of the MBS unicast peers (TS 29.281 cl. 7.2.2): handled by the
         * state machine; the S flag is set (cl. 5.1), the sequence number is the first two octets after the TEID */
        if (upf_gtpu_path_enabled() && (gtp_h->flags & 0x02) && pkbuf->len >= 10) {
            upf_event_t *e = upf_event_new(UPF_EVT_GTPU_ECHO_RESPONSE);
            ogs_sockaddr_t *peer = &from;

            e->sequence_number = (((uint8_t *)pkbuf->data)[8] << 8) | ((uint8_t *)pkbuf->data)[9];
            if (peer->ogs_sa_family == AF_INET) {
                e->peer_ip.ipv4 = 1;
                e->peer_ip.addr = peer->sin.sin_addr.s_addr;
                e->peer_ip.len = OGS_IPV4_LEN;
            } else if (peer->ogs_sa_family == AF_INET6) {
                e->peer_ip.ipv6 = 1;
                memcpy(e->peer_ip.addr6, &peer->sin6.sin6_addr, OGS_IPV6_LEN);
                e->peer_ip.len = OGS_IPV6_LEN;
            }
            if (ogs_queue_push(ogs_app()->queue, e) != OGS_OK) {
                ogs_error("ogs_queue_push() failed");
                upf_event_free(e);
            }
        }
        goto cleanup;
    }
    if (header_desc.type != OGS_GTPU_MSGTYPE_END_MARKER &&
        pkbuf->len <= len) {
        ogs_error("[DROP] Small GTPU packet(type:%d len:%d)",
                header_desc.type, len);
        ogs_log_hexdump(OGS_LOG_ERROR, pkbuf->data, pkbuf->len);
        goto cleanup;
    }

    ogs_trace("[RECV] GPU-U Type [%d] from [%s] : TEID[0x%x]",
            header_desc.type, OGS_ADDR(&from, buf1), header_desc.teid);

    /* Remove GTP header and send packets to TUN interface */
    ogs_assert(ogs_pkbuf_pull(pkbuf, len));

    if (header_desc.type == OGS_GTPU_MSGTYPE_END_MARKER) {
        /* Nothing */

    } else if (header_desc.type == OGS_GTPU_MSGTYPE_ERR_IND) {
        ogs_pfcp_far_t *far = NULL;

        far = ogs_pfcp_far_find_by_gtpu_error_indication(pkbuf);
        if (!far && upf_mbs_take_error_indication(pkbuf) > 0) {
            /* Nothing: the tunnel is of an MBS session */
        } else if (far) {
            ogs_assert(true ==
                ogs_pfcp_up_handle_error_indication(far, &report));

            if (report.type.error_indication_report) {
                ogs_assert(far->sess);
                sess = UPF_SESS(far->sess);
                ogs_assert(sess);

                ogs_assert(OGS_OK ==
                    upf_pfcp_send_session_report_request(sess, &report));
            }

        } else {
            ogs_error("[DROP] Cannot find FAR by Error-Indication");
            ogs_log_hexdump(OGS_LOG_ERROR, pkbuf->data, pkbuf->len);
        }
    } else if (header_desc.type == OGS_GTPU_MSGTYPE_GPDU) {
        uint16_t eth_type = 0;
        struct ip *ip_h = NULL;
        uint32_t *src_addr = NULL;
        ogs_pfcp_object_t *pfcp_object = NULL;
        ogs_pfcp_sess_t *pfcp_sess = NULL;
        ogs_pfcp_pdr_t *pdr = NULL;
        ogs_pfcp_far_t *far = NULL;

        ogs_pfcp_subnet_t *subnet = NULL;
        ogs_pfcp_dev_t *dev = NULL;
        int i;

        ip_h = (struct ip *)pkbuf->data;
        ogs_assert(ip_h);

        /*
         * Issue #2210, Discussion #2208, #2209
         *
         * Metrics reduce data plane performance.
         * It should not be used on the UPF/SGW-U data plane
         * until this issue is resolved.
         */
#if 0
        upf_metrics_inst_global_inc(UPF_METR_GLOB_CTR_GTP_INDATAPKTN3UPF);
        upf_metrics_inst_by_qfi_add(header_desc.qos_flow_identifier,
                UPF_METR_CTR_GTP_INDATAVOLUMEQOSLEVELN3UPF, pkbuf->len);
#endif

        pfcp_object = ogs_pfcp_object_find_by_teid(header_desc.teid);
        if (!pfcp_object) {
            /*
             * TS23.527 Restoration procedures
             * 4.3 UPF Restoration Procedures
             * 4.3.2 Restoration Procedure for PSA UPF Restart
             *
             * The UPF shall not send GTP-U Error indication message
             * for a configurable period after an UPF restart
             * when the UPF receives a G-PDU not matching any PDRs.
             */
            if (ogs_time_ntp32_now() >
                   (ogs_pfcp_self()->local_recovery +
                    ogs_time_sec(ogs_local_conf()->time.message.pfcp.
                        association_interval))) {
                ogs_error("[%s] Send Error Indication [TEID:0x%x] to [%s]",
                        OGS_ADDR(&sock->local_addr, buf1),
                        header_desc.teid,
                        OGS_ADDR(&from, buf2));
                ogs_gtp1_send_error_indication(
                        sock, header_desc.teid,
                        header_desc.qos_flow_identifier, &from);
            }
            goto cleanup;
        }

        switch(pfcp_object->type) {
        case OGS_PFCP_OBJ_PDR_TYPE:
            /* UPF does not use PDR TYPE */
            ogs_assert_if_reached();
            pdr = (ogs_pfcp_pdr_t *)pfcp_object;
            ogs_assert(pdr);
            break;
        case OGS_PFCP_OBJ_SESS_TYPE:
            pfcp_sess = (ogs_pfcp_sess_t *)pfcp_object;
            ogs_assert(pfcp_sess);

            ogs_list_for_each(&pfcp_sess->pdr_list, pdr) {

                /*
                 * Originally, we checked the Source Interface
                 * for packets received with a TEID.
                 *
                 * However, in the case of Home Routed Roaming,
                 * packets arriving at the V-UPF from the Core
                 * do not come through a TUN interface
                 * but as standard GTP-U packets.
                 *
                 * Therefore, this code has been removed to support
                 * the roaming functionality.
                 */
#if 0 /* <DEPRECATED> */
                if (pdr->src_if != OGS_PFCP_INTERFACE_ACCESS &&
                    pdr->src_if != OGS_PFCP_INTERFACE_CP_FUNCTION)
                    continue;
#endif

                /* Check if TEID */
                if (header_desc.teid != pdr->f_teid.teid)
                    continue;

                /* Check if QFI */
                if (pdr->qfi && pdr->qfi != header_desc.qos_flow_identifier)
                    continue;

                /* Check if Rule List in PDR */
                if (!ogs_pfcp_pdr_packet_matches(pdr, pkbuf))
                    continue;

                break;
            }

            if (!pdr) {
                /*
                 * TS23.527 Restoration procedures
                 * 4.3 UPF Restoration Procedures
                 * 4.3.2 Restoration Procedure for PSA UPF Restart
                 *
                 * The UPF shall not send GTP-U Error indication message
                 * for a configurable period after an UPF restart
                 * when the UPF receives a G-PDU not matching any PDRs.
                 */
                if (ogs_time_ntp32_now() >
                       (ogs_pfcp_self()->local_recovery +
                        ogs_time_sec(ogs_local_conf()->time.message.pfcp.
                            association_interval))) {
                    ogs_error(
                            "[%s] Send Error Indication [TEID:0x%x] to [%s]",
                            OGS_ADDR(&sock->local_addr, buf1),
                            header_desc.teid,
                            OGS_ADDR(&from, buf2));
                    ogs_gtp1_send_error_indication(
                            sock, header_desc.teid,
                            header_desc.qos_flow_identifier, &from);
                }
                goto cleanup;
            }

            break;
        case OGS_PFCP_OBJ_MBS_N19MB_TYPE:
            /* the tunnel the UPF allocated to receive the MBS data of an MBS session */
            n19mb_receive((upf_n19mb_t *)pfcp_object, &header_desc, pkbuf);
            return;
        default:
            ogs_fatal("Unknown type [%d]", pfcp_object->type);
            ogs_assert_if_reached();
        }

        ogs_assert(pdr);
        ogs_assert(pdr->sess);
        ogs_assert(pdr->sess->obj.type == OGS_PFCP_OBJ_SESS_TYPE);

        sess = UPF_SESS(pdr->sess);
        ogs_assert(sess);

        far = pdr->far;
        ogs_assert(far);

        /* TS 29.244 clause 5.4.2 and 8.2.7: a closed uplink gate of the QER drops the packet */
        if (pdr->src_if == OGS_PFCP_INTERFACE_ACCESS &&
            pdr->qer && pdr->qer->gate_status.uplink == OGS_PFCP_GATE_CLOSE) {
            ogs_debug("UL packet dropped, the gate of QER[%d] is closed", pdr->qer->id);
            goto cleanup;
        }

        /* TS 29.244 clause 7.5.2.5: the maximum bit rate of the QER is enforced, a packet above it is dropped */
        if (pdr->src_if == OGS_PFCP_INTERFACE_ACCESS && pdr->qer &&
            !ogs_pfcp_qer_rate_allow(pdr->qer, false, pkbuf->len, ogs_get_monotonic_time(), upf_self()->qer_averaging_window)) {
            ogs_debug("UL packet dropped, QER[%d] is above its maximum bit rate", pdr->qer->id);
            goto cleanup;
        }

        /*
         * From Issue #1354
         *
         * Do not check Router Advertisement
         *    pdr->src_if = OGS_PFCP_INTERFACE_CP_FUNCTION;
         *    far->dst_if = OGS_PFCP_INTERFACE_ACCESS;
         *
         * Do not check Indirect Tunnel
         *    pdr->dst_if = OGS_PFCP_INTERFACE_ACCESS;
         *    far->dst_if = OGS_PFCP_INTERFACE_ACCESS;
         */

        /*
         * The implementation was initially based on Issue #1354,
         * where the system was designed not to perform checks
         * when FAR->dst_if was set to ACCESS.
         *
         * However, this has now been updated
         * to a new approach that checks for IP source spoofing
         * only when PDR->src_if is set to ACCESS.
         *
         * That said, for Home Routed Roaming scenarios, the system skips
         * this process during uplink traffic, as the V-UPF does not hold
         * IP address information in such cases.
         *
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
         *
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
         * We first verify whether the Source Interface of the PDR is set
         * to ACCESS and if it corresponds to N3 3GPP ACCESS.
         *
         * This is because IP source spoofing checks are performed only
         * in such cases.
         */
        if (pdr->src_if == OGS_PFCP_INTERFACE_ACCESS &&
            pdr->src_if_type_presence == true &&
            (pdr->src_if_type == OGS_PFCP_3GPP_INTERFACE_TYPE_N3_3GPP_ACCESS ||
             pdr->src_if_type == OGS_PFCP_3GPP_INTERFACE_TYPE_N9_FOR_ROAMING)) {

            if (far->dst_if_type_presence == true &&
                far->dst_if_type ==
                    OGS_PFCP_3GPP_INTERFACE_TYPE_N9_FOR_ROAMING) {
                /*
                 * <SKIP>
                 *
                 * However, Home Routed Roaming is excluded from this check,
                 * as the V-UPF does not have the necessary IP address
                 * information to perform the verification.
                 */

            } else if (ip_h->ip_v == 4 && sess->ipv4) {
                src_addr = (void *)&ip_h->ip_src.s_addr;
                ogs_assert(src_addr);

                if (src_addr[0] == sess->ipv4->addr[0]) {
                    /* Source IP address should be matched in uplink */
                } else if (check_framed_routes(sess, AF_INET, src_addr)) {
                    /* Or source IP address should match a framed route */
                } else {
                    ogs_error("[DROP] Source IP-%d Spoofing APN:%s SrcIf:%d DstIf:%d TEID:0x%x",
                                ip_h->ip_v, pdr->dnn, pdr->src_if, far->dst_if, header_desc.teid);
                    ogs_error("       SRC:%08X, UE:%08X",
                        be32toh(src_addr[0]), be32toh(sess->ipv4->addr[0]));
                    ogs_log_hexdump(OGS_LOG_ERROR, pkbuf->data, pkbuf->len);

                    goto cleanup;
                }

                subnet = sess->ipv4->subnet;
                eth_type = ETHERTYPE_IP;

            } else if (ip_h->ip_v == 6 && sess->ipv6) {
                struct ip6_hdr *ip6_h = (struct ip6_hdr *)pkbuf->data;
                ogs_assert(ip6_h);
                src_addr = (void *)ip6_h->ip6_src.s6_addr;
                ogs_assert(src_addr);

    /*
     * Discussion #1776 was raised,
     * but we decided not to allow unspecified addresses
     * because Open5GS has already sent interface identifiers
     * in the registgration/attach process.
     *
     *
     * RFC4861
     * 4.  Message Formats
     * 4.1.  Router Solicitation Message Format
     * IP Fields:
     *    Source Address
     *                  An IP address assigned to the sending interface, or
     *                  the unspecified address if no address is assigned
     *                  to the sending interface.
     *
     * 6.1.  Message Validation
     * 6.1.1.  Validation of Router Solicitation Messages
     *  Hosts MUST silently discard any received Router Solicitation
     *  Messages.
     *
     *  A router MUST silently discard any received Router Solicitation
     *  messages that do not satisfy all of the following validity checks:
     *
     *  ..
     *  ..
     *
     *  - If the IP source address is the unspecified address, there is no
     *    source link-layer address option in the message.
     */
                if (IN6_IS_ADDR_LINKLOCAL((struct in6_addr *)src_addr) &&
                    src_addr[2] == sess->ipv6->addr[2] &&
                    src_addr[3] == sess->ipv6->addr[3]) {
                    /*
                     * if Link-local address,
                     * Interface Identifier should be matched
                     */
                } else if (src_addr[0] == sess->ipv6->addr[0] &&
                            src_addr[1] == sess->ipv6->addr[1]) {
                    /*
                     * If Global address
                     * 64 bit prefix should be matched
                     */
                } else if (check_framed_routes(sess, AF_INET6, src_addr)) {
                    /* Or source IP address should match a framed route */
                } else {
                    ogs_error("[DROP] Source IP-%d Spoofing APN:%s SrcIf:%d DstIf:%d TEID:0x%x",
                                ip_h->ip_v, pdr->dnn, pdr->src_if, far->dst_if, header_desc.teid);
                    ogs_error("SRC:%08x %08x %08x %08x",
                            be32toh(src_addr[0]), be32toh(src_addr[1]),
                            be32toh(src_addr[2]), be32toh(src_addr[3]));
                    ogs_error("UE:%08x %08x %08x %08x",
                            be32toh(sess->ipv6->addr[0]),
                            be32toh(sess->ipv6->addr[1]),
                            be32toh(sess->ipv6->addr[2]),
                            be32toh(sess->ipv6->addr[3]));
                    ogs_log_hexdump(OGS_LOG_ERROR, pkbuf->data, pkbuf->len);

                    goto cleanup;
                }

                subnet = sess->ipv6->subnet;
                eth_type = ETHERTYPE_IPV6;

            } else {
                ogs_error("Invalid packet [IP version:%d, Packet Length:%d]",
                        ip_h->ip_v, pkbuf->len);
                ogs_log_hexdump(OGS_LOG_ERROR, pkbuf->data, pkbuf->len);
                goto cleanup;
            }

        }

        /*
         * IPTV: a PDR of the IGMP or MLD messages of the UE, whose FAR says IPMA or IPMD, is for the UPF to terminate the message and
         * to accept or deny the request to join or leave the IP multicast group.
         * Basis: 3GPP TS 29.244 V19.6.0, clause 5.25.
         */
        if (pdr->src_if == OGS_PFCP_INTERFACE_ACCESS &&
            (far->apply_action & (OGS_PFCP_APPLY_ACTION_IPMA | OGS_PFCP_APPLY_ACTION_IPMD))) {
            upf_ipmc_process_uplink(sess, pdr, pkbuf);
            goto cleanup;
        }

        /*
         * 5G VN group communication: the first step of the forwarding sends the packet to the internal interface, where the PDRs of the
         * members detect it.
         * Basis: 3GPP TS 29.244 V19.6.0, clause 5.23.1.
         */
        if (far->dst_if == OGS_PFCP_DST_INTERFACE_5G_VN_INTERNAL) {
            for (i = 0; i < pdr->num_of_urr; i++)
                upf_sess_urr_acc_add(sess, pdr->urr[i], pkbuf->len, true);
            vn_internal_forward(sess, far, pkbuf);
            return;
        }

        if (far->dst_if == OGS_PFCP_INTERFACE_CORE &&
            far->dst_if_type_presence == true &&
            far->dst_if_type == OGS_PFCP_3GPP_INTERFACE_TYPE_N6) {

            upf_sess_t *dst_sess = NULL;
            ogs_pfcp_pdr_t *dl_pdr = NULL;
            ogs_pfcp_pdr_t *dl_fallback_pdr = NULL;
            ogs_pfcp_far_t *dl_far = NULL;
            ogs_pfcp_user_plane_report_t dl_report;

            if (!subnet) {
#if 0 /* It's redundant log message */
                ogs_error("[DROP] Cannot find subnet V:%d, IPv4:%p, IPv6:%p",
                        ip_h->ip_v, sess->ipv4, sess->ipv6);
                ogs_log_hexdump(OGS_LOG_ERROR, pkbuf->data, pkbuf->len);
#endif
                goto cleanup;
            }

            dev = subnet->dev;
            ogs_assert(dev);

            /* Increment total & ul octets + pkts */
            for (i = 0; i < pdr->num_of_urr; i++)
                upf_sess_urr_acc_add(sess, pdr->urr[i], pkbuf->len, true);

            /*
             * If destined to another UE on the same subnet,
             * hairpin back out.
             *
             * subnet is already resolved from the source UE
             * (sess->ipv4->subnet or sess->ipv6->subnet).
             * A cheap subnet check gates the session lookup so that
             * normal internet traffic does not touch the hash table.
             */
            if (ip_h->ip_v == 4 && subnet->family == AF_INET) {
                if (ogs_unlikely(
                        (ip_h->ip_dst.s_addr & subnet->sub.mask[0]) ==
                        subnet->sub.sub[0]))
                    dst_sess = upf_sess_find_by_ipv4(ip_h->ip_dst.s_addr);
            } else if (ip_h->ip_v == 6 && subnet->family == AF_INET6) {
                struct ip6_hdr *ip6_h = (struct ip6_hdr *)ip_h;
                uint32_t *dst6 = (void *)ip6_h->ip6_dst.s6_addr;

                if (ogs_unlikely(
                    (dst6[0] & subnet->sub.mask[0]) == subnet->sub.sub[0] &&
                    (dst6[1] & subnet->sub.mask[1]) == subnet->sub.sub[1] &&
                    (dst6[2] & subnet->sub.mask[2]) == subnet->sub.sub[2] &&
                    (dst6[3] & subnet->sub.mask[3]) == subnet->sub.sub[3]))
                    dst_sess = upf_sess_find_by_ipv6(dst6);
            }

            if (ogs_unlikely(dst_sess != NULL) && dst_sess != sess) {
                memset(&dl_report, 0, sizeof(dl_report));

                ogs_list_for_each(&dst_sess->pfcp.pdr_list, dl_pdr) {
                    dl_far = dl_pdr->far;
                    ogs_assert(dl_far);

                    /* Check if PDR is Downlink */
                    if (dl_pdr->src_if != OGS_PFCP_INTERFACE_CORE)
                        continue;

                    /* Save the Fallback PDR : Lowest presedence downlink PDR */
                    dl_fallback_pdr = dl_pdr;

                    /* Check if FAR is Downlink */
                    if (dl_far->dst_if != OGS_PFCP_INTERFACE_ACCESS)
                        continue;

                    /* Check if Outer header creation */
                    if (dl_far->outer_header_creation.gtpu4 == 0 &&
                        dl_far->outer_header_creation.gtpu6 == 0)
                        continue;

                    /* Check if Rule List in PDR */
                    if (ogs_list_first(&dl_pdr->rule_list) &&
                        ogs_pfcp_pdr_rule_find_by_packet(
                            dl_pdr, pkbuf) == NULL)
                        continue;

                    break;
                }

                if (!dl_pdr)
                    dl_pdr = dl_fallback_pdr;

                if (dl_pdr) {
                    /* Increment dl octets + pkts */
                    for (i = 0; i < dl_pdr->num_of_urr; i++)
                        upf_sess_urr_acc_add(
                            dst_sess, dl_pdr->urr[i],
                            pkbuf->len, false);

                    ogs_assert(true == ogs_pfcp_up_handle_pdr(
                        dl_pdr, OGS_GTPU_MSGTYPE_GPDU,
                        0, NULL, pkbuf, &dl_report));

                    if (dl_report.type.downlink_data_report) {
                        upf_sess_t *dl_sess = NULL;

                        ogs_assert(dl_pdr->sess);
                        dl_sess = UPF_SESS(dl_pdr->sess);
                        ogs_assert(dl_sess);

                        dl_report.downlink_data.pdr_id = dl_pdr->id;
                        if (dl_pdr->qer && dl_pdr->qer->qfi)
                            dl_report.downlink_data.qfi =
                                dl_pdr->qer->qfi; /* for 5GC */

                        ogs_assert(OGS_OK ==
                            upf_pfcp_send_session_report_request(dl_sess, &dl_report));
                    }

                    /*
                    * The ogs_pfcp_up_handle_pdr() function
                    * buffers or frees the Packet Buffer(pkbuf) memory.
                    */
                    return;
                }
                /* No matching downlink PDR - fall through to TUN */
            }

            /*
             * The UPF is the PIM designated router closest to the UE: what a UE multicasts to a group that has a rendezvous point goes to
             * the rendezvous point in a PIM Register message, and is not sent on N6.
             * Basis: 3GPP TS 29.561 V19.7.0, clause 15.2.
             */
            if (!dev->is_tap && upf_pim_register_uplink(pkbuf->data, pkbuf->len)) {
                ogs_pkbuf_free(pkbuf);
                return;
            }

            if (dev->is_tap) {
                ogs_assert(eth_type);
                eth_type = htobe16(eth_type);
                ogs_pkbuf_push(pkbuf, sizeof(eth_type));
                memcpy(pkbuf->data, &eth_type, sizeof(eth_type));
                ogs_pkbuf_push(pkbuf, ETHER_ADDR_LEN);
                memcpy(pkbuf->data, proxy_mac_addr, ETHER_ADDR_LEN);
                ogs_pkbuf_push(pkbuf, ETHER_ADDR_LEN);
                memcpy(pkbuf->data, dev->mac_addr, ETHER_ADDR_LEN);
            }

            if (ogs_tun_write(dev->fd, pkbuf) != OGS_OK)
                ogs_warn("ogs_tun_write() failed");

        } else {

            /*
             * The following code is unnecessary and has been removed.
             * The reason for its initial implementation is unclear.
             */
#if 0 /* <DEPRECATED> */
            if (far->dst_if == OGS_PFCP_INTERFACE_CP_FUNCTION) {
                if (!far->gnode) {
                    ogs_error("No Outer Header Creation in FAR");
                    goto cleanup;
                }

                if ((far->apply_action & OGS_PFCP_APPLY_ACTION_FORW) == 0) {
                    ogs_error("Not supported Apply Action [0x%x]",
                                far->apply_action);
                    goto cleanup;
                }
            }
#endif

            /* ECN marking for L4S of the uplink packets (TS 29.244 V19.6.0 clause 5.38.1) */
            if (pdr->qer && pdr->qer->ecn_marking_l4s)
                upf_l4s_mark(pkbuf, pdr->qer->ecn_ul);

            ogs_assert(true == ogs_pfcp_up_handle_pdr(
                        pdr, header_desc.type, len, &header_desc,
                        pkbuf, &report));

#if 0 /* <DEPRECATED> */
            if (far->dst_if == OGS_PFCP_INTERFACE_CP_FUNCTION) {
                ogs_assert(report.type.downlink_data_report == 0);
            }
#endif

            if (report.type.downlink_data_report) {
                ogs_error("User Traffic Buffered");

                report.downlink_data.pdr_id = pdr->id;
                if (pdr->qer && pdr->qer->qfi)
                    report.downlink_data.qfi = pdr->qer->qfi; /* for 5GC */

                ogs_assert(OGS_OK ==
                    upf_pfcp_send_session_report_request(sess, &report));
            }

            /*
             * The ogs_pfcp_up_handle_pdr() function
             * buffers or frees the Packet Buffer(pkbuf) memory.
             */
            return;
        }
    } else {
        ogs_error("[DROP] Invalid GTPU Type [%d]", header_desc.type);
        ogs_log_hexdump(OGS_LOG_ERROR, pkbuf->data, pkbuf->len);
    }

cleanup:
    ogs_pkbuf_free(pkbuf);
}

int upf_gtp_init(void)
{
    ogs_pkbuf_config_t config;
    memset(&config, 0, sizeof config);

    config.cluster_2048_pool = ogs_app()->pool.gtpu;

#if OGS_USE_TALLOC == 1
    /* allocate a talloc pool for GTP to ensure it doesn't have to go back
     * to the libc malloc all the time */
    packet_pool = talloc_pool(__ogs_talloc_core, 1000*1024);
    ogs_assert(packet_pool);
#else
    packet_pool = ogs_pkbuf_pool_create(&config);
#endif

    return OGS_OK;
}

void upf_gtp_final(void)
{
    ogs_pkbuf_pool_destroy(packet_pool);
}

static void _get_dev_mac_addr(char *ifname, uint8_t *mac_addr)
{
#ifdef SIOCGIFHWADDR
    int fd = socket(PF_INET, SOCK_DGRAM, 0);
    ogs_assert(fd);
    struct ifreq req;
    memset(&req, 0, sizeof(req));
    ogs_cpystrn(req.ifr_name, ifname, IF_NAMESIZE-1);
    ogs_assert(ioctl(fd, SIOCGIFHWADDR, &req) == 0);
    memcpy(mac_addr, req.ifr_hwaddr.sa_data, ETHER_ADDR_LEN);
#else
    struct ifaddrs *ifap;
    ogs_assert(getifaddrs(&ifap) == 0);
    struct ifaddrs *p;
    for (p = ifap; p; p = p->ifa_next) {
        if (strncmp(ifname, p->ifa_name, IF_NAMESIZE-1) == 0) {
            struct sockaddr_dl* sdp = (struct sockaddr_dl*) p->ifa_addr;
            memcpy(mac_addr, sdp->sdl_data + sdp->sdl_nlen, ETHER_ADDR_LEN);
            freeifaddrs(ifap);
            return;
        }
    }
    ogs_assert(0); /* interface not found. */
#endif
}

/* Linux sends multicast with TTL 1, which no router forwards: the N3mb G-PDUs to the low layer SSM group take the
 * configured TTL, so that they reach an NG-RAN node behind routers. */
int upf_gtp_set_n3mb_ttl(ogs_sock_t *sock, uint8_t ttl)
{
    unsigned char mttl = ttl;

    ogs_assert(sock);
    if (sock->family != AF_INET)
        return OGS_OK;
    if (setsockopt(sock->fd, IPPROTO_IP, IP_MULTICAST_TTL, &mttl, sizeof(mttl)) != 0) {
        ogs_log_message(OGS_LOG_ERROR, ogs_socket_errno, "setsockopt(IP_MULTICAST_TTL) failed");
        return OGS_ERROR;
    }
    return OGS_OK;
}

int upf_gtp_open(void)
{
    ogs_pfcp_dev_t *dev = NULL;
    ogs_pfcp_subnet_t *subnet = NULL;
    ogs_socknode_t *node = NULL;
    ogs_sock_t *sock = NULL;
    int rc;

    ogs_list_for_each(&ogs_gtp_self()->gtpu_list, node) {
        sock = ogs_gtp_server(node);
        if (!sock) return OGS_ERROR;

        if (sock->family == AF_INET) {
            ogs_gtp_self()->gtpu_sock = sock;
            if (upf_gtp_set_n3mb_ttl(sock, upf_self()->n3mb_ttl) != OGS_OK)
                return OGS_ERROR;
        } else if (sock->family == AF_INET6)
            ogs_gtp_self()->gtpu_sock6 = sock;

        node->poll = ogs_pollset_add(ogs_app()->pollset,
                OGS_POLLIN, sock->fd, _gtpv1_u_recv_cb, sock);
        ogs_assert(node->poll);
    }

    OGS_SETUP_GTPU_SERVER;

    /* NOTE : tun device can be created via following command.
     *
     * $ sudo ip tuntap add name ogstun mode tun
     *
     * Also, before running upf, assign the one IP from IP pool of UE
     * to ogstun. The IP should not be assigned to UE
     *
     * $ sudo ifconfig ogstun 45.45.0.1/16 up
     *
     */

    /* Open Tun interface */
    ogs_list_for_each(&ogs_pfcp_self()->dev_list, dev) {
        dev->is_tap = strstr(dev->ifname, "tap");
        dev->fd = ogs_tun_open(dev->ifname, OGS_MAX_IFNAME_LEN, dev->is_tap);
        if (dev->fd == INVALID_SOCKET) {
            ogs_error("tun_open(dev:%s) failed", dev->ifname);
            return OGS_ERROR;
        }

        if (dev->is_tap) {
            _get_dev_mac_addr(dev->ifname, dev->mac_addr);
            dev->poll = ogs_pollset_add(ogs_app()->pollset,
                    OGS_POLLIN, dev->fd, _gtpv1_tun_recv_eth_cb, NULL);
            ogs_assert(dev->poll);
        } else {
            dev->poll = ogs_pollset_add(ogs_app()->pollset,
                    OGS_POLLIN, dev->fd, _gtpv1_tun_recv_cb, NULL);
            ogs_assert(dev->poll);
        }

        ogs_assert(dev->poll);
    }

    /*
     * On Linux, it is possible to create a persistent tun/tap
     * interface which will continue to exist even if open5gs quit,
     * although this is normally not required.
     * It can be useful to set up a tun/tap interface owned
     * by a non-root user, so open5gs can be started without
     * needing any root privileges at all.
     */

    /* Set P-to-P IP address with Netmask
     * Note that Linux will skip this configuration */
    ogs_list_for_each(&ogs_pfcp_self()->subnet_list, subnet) {
        ogs_assert(subnet->dev);
        rc = ogs_tun_set_ip(subnet->dev->ifname, &subnet->gw, &subnet->sub);
        if (rc != OGS_OK) {
            ogs_error("ogs_tun_set_ip(dev:%s) failed", subnet->dev->ifname);
            return OGS_ERROR;
        }
    }

    return OGS_OK;
}

void upf_gtp_close(void)
{
    ogs_pfcp_dev_t *dev = NULL;

    ogs_socknode_remove_all(&ogs_gtp_self()->gtpu_list);

    ogs_list_for_each(&ogs_pfcp_self()->dev_list, dev) {
        if (dev->poll)
            ogs_pollset_remove(dev->poll);
        ogs_closesocket(dev->fd);
    }
}

static void upf_gtp_handle_multicast(ogs_pkbuf_t *recvbuf)
{
    struct ip *ip_h =  NULL;
    struct ip6_hdr *ip6_h = NULL;
    ogs_pfcp_user_plane_report_t report;

    ip_h = (struct ip *)recvbuf->data;
    if (ip_h->ip_v == 6) {
#if COMPILE_ERROR_IN_MAC_OS_X  /* Compiler error in Mac OS X platform */
        ip6_h = (struct ip6_hdr *)recvbuf->data;
        if (IN6_IS_ADDR_MULTICAST(&ip6_h->ip6_dst))
#else
        struct in6_addr ip6_dst;
        ip6_h = (struct ip6_hdr *)recvbuf->data;
        memcpy(&ip6_dst, &ip6_h->ip6_dst, sizeof(struct in6_addr));
        if (IN6_IS_ADDR_MULTICAST(&ip6_dst))
#endif
        {
            upf_sess_t *sess = NULL;

            /* IPv6 Multicast */
            ogs_list_for_each(&upf_self()->sess_list, sess) {
                if (sess->ipv6) {
                    /* PDN IPv6 is available */
                    ogs_pfcp_pdr_t *pdr = NULL;

                    ogs_list_for_each(&sess->pfcp.pdr_list, pdr) {
                        if (pdr->src_if == OGS_PFCP_INTERFACE_CORE) {
                            ogs_pkbuf_t *sendbuf = ogs_pkbuf_copy(recvbuf);
                            ogs_assert(sendbuf);
                            ogs_assert(true ==
                                ogs_pfcp_up_handle_pdr(
                                    pdr, OGS_GTPU_MSGTYPE_GPDU, 0,
                                    NULL, sendbuf, &report));
                            break;
                        }
                    }

                    return;
                }
            }
        }
    }
}
