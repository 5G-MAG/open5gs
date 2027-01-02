/*
 * 5G-MAG Reference Tools
 * Copyright (C) 2024 iTEAM UPV <borieher@iteam.upv.es>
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
#include "mbs-session-id.h"
#include "mbs-subsc.h"
#include "mbs-ctxsubsc.h"
#include "mbs-features.h"
#include "pfcp-path.h"

// NOTE (borieher): Needed for the SBI request
#include "sbi-path.h"
#include "mbs-restore.h"
#include "mbs-retained.h"
#include "mbs-legs.h"
#include "mbs-charging.h"
#include "mbs-chf.h"
#include "nmbsmf-handler.h"
#include "mbs-n3mb.h"
#include "mbs-indiv.h"
#include "mbs-nrf.h"
#include "mbs-activity.h"
#include "mbs-pcf.h"
#include "mbs-pcc.h"

static const char *_pfcp_cause_to_problem_cause(uint8_t pfcp_cause);

/* Sets the ingress tunnel of the session from a Local Ingress Tunnel IE. Returns whether it is another one than the
 * session had (false for the first one: nothing changed from a tunnel that was not there). */
static bool _set_ingress_tunnel(smf_mbs_sess_t *mbs_sess, ogs_pfcp_local_ingress_tunnel_t *lit)
{
    ogs_sockaddr_t *old = NULL;
    bool changed = false;

    ogs_assert(mbs_sess);
    ogs_assert(lit);

    old = mbs_sess->ingress_tun_addr;
    mbs_sess->ingress_tun_addr = NULL;

    if (lit->ipv4) {
        char address[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &lit->addr, address, sizeof(address));
        ogs_addaddrinfo(&mbs_sess->ingress_tun_addr, AF_INET, address, htons(lit->port), 0);
    } else if (lit->ipv6) {
        char address[INET6_ADDRSTRLEN];
        inet_ntop(AF_INET6, &lit->addr6, address, sizeof(address));
        ogs_addaddrinfo(&mbs_sess->ingress_tun_addr, AF_INET6, address, htons(lit->port), 0);
    }

    if (old) {
        changed = !mbs_sess->ingress_tun_addr ||
            !ogs_sockaddr_is_equal(old, mbs_sess->ingress_tun_addr) ||
            OGS_PORT(old) != OGS_PORT(mbs_sess->ingress_tun_addr);
        ogs_freeaddrinfo(old);
    }

    return changed;
}

/* TS 29.244 V18.10.0 clause 8.2.209: the Local Ingress Tunnel IE is the flags octet (bit 1 V4, bit 2 V6, bit 3 CH), the
 * UDP Port (2 octets) and the address the set flag names; "Only one of the V4 and V6 flags shall be set to "1"." An
 * answer carries the address the MB-UPF allocated: the IE is refused when it is shorter or longer than its flags say,
 * or names no address. */
bool smf_n4mb_local_ingress_tunnel_is_valid(const ogs_tlv_octet_t *ie)
{
    const ogs_pfcp_local_ingress_tunnel_t *lit = ie ? ie->data : NULL;
    int expected;

    if (!lit || ie->len < 1)
        return false;
    if (lit->ipv4 == lit->ipv6)
        return false;
    expected = 1 + 2 + (lit->ipv4 ? OGS_IPV4_LEN : OGS_IPV6_LEN);
    return ie->len == expected;
}

/* Takes the ingress tunnel of an answer in, if the IE is valid; *changed (if given) tells whether it is another one */
static bool _take_ingress_tunnel(smf_mbs_sess_t *mbs_sess, const ogs_tlv_octet_t *ie, bool *changed)
{
    bool c;

    if (!smf_n4mb_local_ingress_tunnel_is_valid(ie)) {
        ogs_error("MBS session mbsSessionRef[%s]: the Local Ingress Tunnel of the answer is malformed (length [%d])",
                mbs_sess->mbs_session_ref, ie ? ie->len : -1);
        return false;
    }
    c = _set_ingress_tunnel(mbs_sess, ie->data);
    if (changed)
        *changed = c;
    return true;
}

// The northbound request of a session that cannot be established has been answered with an error: the session must
// not stay in the tables. A MB-UPF that accepted the request holds a session the MB-SMF will not use, so it is deleted
// (the deletion response releases the local session); otherwise the session is released now.
static void _abandon_failed_establishment(smf_mbs_sess_t *mbs_sess,
        ogs_pfcp_session_establishment_response_t *rsp)
{
    ogs_assert(mbs_sess);
    ogs_assert(rsp);

    if (rsp->cause.presence && rsp->cause.u8 == OGS_PFCP_CAUSE_REQUEST_ACCEPTED &&
            rsp->up_f_seid.presence) {
        ogs_pfcp_f_seid_t *up_f_seid = rsp->up_f_seid.data;
        ogs_assert(up_f_seid);
        mbs_sess->upf_n4mb_seid = be64toh(up_f_seid->seid);
        /* a Create with MB-UPFs besides the session's own: the sessions are deleted when the last of them has answered */
        if (!smf_mbs_sess_est_is_open(mbs_sess)) {
            if (smf_5gc_pfcp_n4mb_send_session_deletion_request(mbs_sess) == OGS_OK)
                return;
            ogs_error("Cannot delete the unused MB-UPF session");
        }
    }

    if (smf_mbs_sess_est_is_open(mbs_sess)) {
        smf_mbs_sess_est_failed(mbs_sess);
        return;
    }

    smf_nmbsmf_mbs_session_close(mbs_sess);
}

bool smf_n4mb_handle_session_establishment_failure(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream)
{
    ogs_assert(mbs_sess);

    if (mbs_sess->restoring || mbs_sess->relocating)
        return false;

    /* an MB-UPF that an Update asked for its new MBS service area: the Update waits for the answers and is refused when one is missing */
    if (smf_mbs_sess_leg_is_added(mbs_sess)) {
        ogs_error("MBS session mbsSessionRef[%s]: no answer of the MB-UPF that its new MBS service area needs",
                mbs_sess->mbs_session_ref ? mbs_sess->mbs_session_ref : "");
        smf_mbs_sess_add_answered(mbs_sess, false);
        return true;
    }

    ogs_error("MBS session mbsSessionRef[%s]: no answer to the N4mb Session Establishment Request",
            mbs_sess->mbs_session_ref ? mbs_sess->mbs_session_ref : "");
    /* a Create with MB-UPFs besides the session's own: the consumer is told once, and the other answers are waited for */
    if (smf_mbs_sess_est_is_open(mbs_sess)) {
        ogs_sbi_stream_t *waiting = smf_mbs_sess_est_take_stream(mbs_sess);

        if (waiting)
            ogs_assert(true == ogs_sbi_server_send_error(waiting, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, NULL,
                        "Unable to establish MBS session", "No answer from the MB-UPF to the N4mb Session Establishment",
                        "SYSTEM_FAILURE"));
        smf_mbs_sess_est_failed(mbs_sess);
        return true;
    }
    if (stream)
        ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, NULL,
                    "Unable to establish MBS session", "No answer from the MB-UPF to the N4mb Session Establishment",
                    "SYSTEM_FAILURE"));
    smf_nmbsmf_mbs_session_close(mbs_sess);
    return true;
}

uint8_t smf_n4mb_handle_session_establishment_response(
        smf_mbs_sess_t *mbs_sess, ogs_pfcp_xact_t *xact,
        ogs_pfcp_session_establishment_response_t *rsp)
{
    int i;
    // TODO (borieher): Just a place to test the request
    int r;

    uint8_t cause_value = OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
    uint16_t offending_ie_value = 0;

    /* SBI response structures */
    OpenAPI_create_rsp_data_t *CreateRspData = NULL;
    OpenAPI_ext_mbs_session_t *Ext_mbs_session = NULL;
    ogs_sbi_server_t *server = NULL;
    ogs_sbi_response_t *response = NULL;
    ogs_sbi_message_t sendmsg;
    ogs_sbi_header_t header;
    /* */

    ogs_pfcp_f_seid_t *up_f_seid = NULL;

    ogs_pfcp_pdr_t *pdr = NULL;
    ogs_pfcp_far_t *far = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(xact);
    ogs_assert(rsp);

    ogs_debug("N4mb Session Establishment Response");

    /* the answer of an MB-UPF that an Update asked for its new MBS service area: no consumer waits for it, the Update does */
    if (smf_mbs_sess_leg_is_added(mbs_sess))
        return smf_n4mb_handle_session_addition_response(mbs_sess, xact, rsp);

    ogs_sbi_stream_t *sbi_stream = ogs_sbi_stream_find_by_id(xact->assoc_stream_id);

    /* a Create with MB-UPFs besides the session's own that has failed was answered with the failure: nobody waits for this answer */
    if (smf_mbs_sess_est_is_open(mbs_sess) && mbs_sess->est_failed)
        sbi_stream = NULL;

    ogs_pfcp_xact_commit(xact);

    if (!sbi_stream) {
        // The consumer closed its connection while the MB-UPF was answering: nobody can be told the
        // outcome and nobody holds the session reference, so the session is not kept.
        ogs_warn("The consumer of the MBS Session Create is gone, abandoning the session");
        _abandon_failed_establishment(mbs_sess, rsp);
        return OGS_PFCP_CAUSE_REQUEST_REJECTED;
    }

    if (rsp->up_f_seid.presence == 0) {
        ogs_error("No UP F-SEID");
        cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
    }

    if (rsp->cause.presence) {
        if (rsp->cause.u8 != OGS_PFCP_CAUSE_REQUEST_ACCEPTED) {
            ogs_error("PFCP Cause [%d] : Not Accepted", rsp->cause.u8);
            cause_value = rsp->cause.u8;
        }
    } else {
        ogs_error("No Cause");
        cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
    }

    if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED) {
        // NOTE: _pfcp_cause_to_problem_cause() (below) already maps the specific PFCP cause the UPF
        // returned to the correct TS 29.500 value (MANDATORY_IE_MISSING/INCORRECT_LENGTH/
        // INSUFFICIENT_RESOURCES/SYSTEM_FAILURE) -- more precise than a blanket SYSTEM_FAILURE for
        // every rejection, so kept in preference to that when the two approaches collided here.
        ogs_assert(true == ogs_sbi_server_send_error(sbi_stream, 500, NULL, "Unable to establish MBS session", "MBS Session establishment with UPF rejected", _pfcp_cause_to_problem_cause(cause_value)));
        _abandon_failed_establishment(mbs_sess, rsp);
        return cause_value;
    }

    for (i = 0; i < OGS_MAX_NUM_OF_PDR; i++) {
        pdr = ogs_pfcp_handle_created_pdr(
                &mbs_sess->pfcp, &rsp->created_pdr[i],
                &cause_value, &offending_ie_value);

        if (!pdr)
            break;
    }

    /* TS 29.244 V18.10.0 tables 7.5.3.2 and 7.5.3.5: "If the UP function allocates the Local Ingress Tunnel, this
     * IE shall be present and shall contain the Local Ingress Tunnel to be used for this PDR." (Created PDR) and
     * the same for the Created Traffic Endpoint: it is read from the endpoint when the request used one, else
     * from a Created PDR. */
    if (rsp->created_traffic_endpoint.presence &&
            rsp->created_traffic_endpoint.local_ingress_tunnel.presence) {
        ogs_debug("Got Local Ingress Tunnel in the Created Traffic Endpoint");
        if (!_take_ingress_tunnel(mbs_sess, &rsp->created_traffic_endpoint.local_ingress_tunnel, NULL))
            cause_value = OGS_PFCP_CAUSE_INVALID_LENGTH;
    } else {
        for (i = 0; i < OGS_MAX_NUM_OF_PDR && rsp->created_pdr[i].presence; i++) {
            if (rsp->created_pdr[i].local_ingress_tunnel.presence) {
                ogs_debug("Got Local Ingress Tunnel in a Created PDR");
                if (!_take_ingress_tunnel(mbs_sess, &rsp->created_pdr[i].local_ingress_tunnel, NULL))
                    cause_value = OGS_PFCP_CAUSE_INVALID_LENGTH;
                break;
            }
        }
    }

    ogs_list_for_each(&mbs_sess->pfcp.pdr_list, pdr) {
        far = pdr->far;
        ogs_assert(far);

        if (pdr->src_if == OGS_PFCP_INTERFACE_ACCESS) {
            if (far->dst_if == OGS_PFCP_INTERFACE_CP_FUNCTION)
                ogs_pfcp_far_teid_hash_set(far);

            ogs_assert(mbs_sess->pfcp_node);
            if (mbs_sess->pfcp_node->up_function_features.ftup &&
                pdr->f_teid_len) {
                if (mbs_sess->upf_n3mb_addr)
                    ogs_freeaddrinfo(mbs_sess->upf_n3mb_addr);
                if (mbs_sess->upf_n3mb_addr6)
                    ogs_freeaddrinfo(mbs_sess->upf_n3mb_addr6);

                ogs_assert(OGS_OK ==
                    ogs_pfcp_f_teid_to_sockaddr(
                        &pdr->f_teid, pdr->f_teid_len,
                        &mbs_sess->upf_n3mb_addr, &mbs_sess->upf_n3mb_addr6));
            }
        } else if (pdr->src_if == OGS_PFCP_INTERFACE_CP_FUNCTION) {
            ogs_assert(OGS_ERROR != ogs_pfcp_setup_pdr_gtpu_node(pdr));
        }
    }

    if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED) {
        ogs_error("PFCP Cause [%d] : Not Accepted", cause_value);
        ogs_assert(true == ogs_sbi_server_send_error(sbi_stream, 500, NULL, "Unable to establish MBS session", "MBS Session establishment with UPF failed", _pfcp_cause_to_problem_cause(cause_value)));
        _abandon_failed_establishment(mbs_sess, rsp);
        return cause_value;
    }

    if (mbs_sess->upf_n3mb_addr == NULL && mbs_sess->upf_n3mb_addr6 == NULL) {
        ogs_error("No UP F-TEID");
        ogs_assert(true == ogs_sbi_server_send_error(sbi_stream, 500, NULL, "No UP F-TEID", "Session Context not found", N4MB_CAUSE_CONTEXT_NOT_FOUND));
        _abandon_failed_establishment(mbs_sess, rsp);
        return OGS_PFCP_CAUSE_SESSION_CONTEXT_NOT_FOUND;
    }

    /* UP F-SEID */
    up_f_seid = rsp->up_f_seid.data;
    ogs_assert(up_f_seid);
    mbs_sess->upf_n4mb_seid = be64toh(up_f_seid->seid);

    /* MBS Session N4mb Information IE */
    if (rsp->mbs_session_n4mb_information.presence) {
        // Multicast Transport Information for MBS Session N4mb Information
        if (rsp->mbs_session_n4mb_information.multicast_transport_information.presence) {
            if (!smf_n4mb_take_multicast_transport_information(mbs_sess,
                    &rsp->mbs_session_n4mb_information.multicast_transport_information)) {
                ogs_assert(true == ogs_sbi_server_send_error(sbi_stream, 500, NULL, "Unable to establish MBS session",
                        "MBS Session establishment with UPF failed, the Multicast Transport Information is malformed",
                        _pfcp_cause_to_problem_cause(OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT)));
                _abandon_failed_establishment(mbs_sess, rsp);
                return OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
            }
        }
    }

    /* TS 32.279 V19.0.0 table 5.2.1.2-1: "Connection established with UPF" */
    smf_mbs_chf_session_event(mbs_sess, SMF_MBS_CHF_TRIGGER_UPF_ESTABLISHED);

    /* TS 29.244 V18.10.0 clause 5.34.2.2: the MB-UPF gave no low layer SSM, so only unicast transport can be used and
     * its DL F-TEIDs are not known yet: the FARs drop until a tunnel is given. A session created inactive drops too. */
    if (smf_mbs_sess_drop_until_dl_tunnels(mbs_sess) || smf_mbs_sess_forwarding_stopped(mbs_sess))
        smf_mbs_sess_send_apply_action(mbs_sess);

    /* A Create with MB-UPFs besides the session's own is answered when the last of them has answered: the consumer is given the ingress
     * tunnel address of each. The MB-UPF of this answer is no longer the one in hand then.
     * Basis: 3GPP TS 29.571 V19.8.0, clause 5.9.4.6. */
    if (smf_mbs_sess_est_is_open(mbs_sess)) {
        if (!smf_mbs_sess_est_succeeded(mbs_sess))
            return OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
        if (mbs_sess->leg)
            smf_mbs_sess_leg_leave(mbs_sess);
        smf_mbs_sess_est_take_stream(mbs_sess);
    }

    // Send response to SBI session
    memset(&sendmsg, 0, sizeof(sendmsg));
    memset(&header, 0, sizeof(header));

    /* TS 29.532 V18.6.0 cl. 5.3.2.2.1 step 2a: the response contains "a representation of the created MBS session
     * status subscription, including the list of MBS session events successfully subscribed, the URI of the created
     * subscription and the expiry time after which the subscription becomes invalid, if the Create request includes
     * the subscription to events about the MBS session and the subscription was created successfully." The
     * subscription of the request is the session's only one: nobody holds the session's reference yet. */
    OpenAPI_mbs_session_subscription_t *mbs_session_subsc = NULL;
    {
        smf_mbs_subsc_t *subsc = NULL;
        ogs_list_for_each(&smf_self()->smf_mbs_subsc_list, subsc) {
            if (subsc->mbs_sess_id == mbs_sess->id) {
                char *subsc_uri = smf_mbs_subsc_uri(ogs_sbi_server_from_stream(sbi_stream), subsc);

                mbs_session_subsc = smf_mbs_subsc_build(subsc, mbs_sess, subsc_uri);
                ogs_free(subsc_uri);
                break;
            }
        }
    }

    // TS 29.532 V18.6.0 cl.5.3.2.2.1 step 2b: if this session's own requested MBS service area is
    // not entirely covered by this MB-SMF's own configured coverage (smf.yaml mbsServiceArea,
    // unconfigured means no restriction -- rule 12), report the reduced area back in
    // redMbsServArea. See smf_mbs_service_area_reduce()'s own scope note (TAI-list coverage only).
    OpenAPI_mbs_service_area_t *Red_mbs_service_area = NULL;
    if (mbs_sess->service_area_reduced && mbs_sess->mbs_service_area)
        Red_mbs_service_area = ogs_sbi_build_mbs_service_area(mbs_sess->mbs_service_area);

    Ext_mbs_session = smf_mbs_sess_build_representation(mbs_sess, Red_mbs_service_area, mbs_session_subsc);

    CreateRspData = smf_mbs_sess_build_create_rsp_data(mbs_sess, Ext_mbs_session);

    /*********************************************************************
     * Send OGS_SBI_HTTP_STATUS_CREATED (/nmbsmf-mbssession/v1/mbs-sessions) to the consumer NF
     *********************************************************************/

    server = ogs_sbi_server_from_stream(sbi_stream);
    ogs_assert(server);

    // Adding the mbsSessionRef in the headers for the created resource
    header.service.name = (char *) OGS_SBI_SERVICE_NAME_NMBSMF_MBS_SESSION;
    header.api.version = (char *) OGS_SBI_API_V1;
    header.resource.component[0] =
        (char *) OGS_SBI_RESOURCE_NAME_MBS_SESSIONS;
    header.resource.component[1] = mbs_sess->mbs_session_ref;

    sendmsg.http.location = ogs_sbi_server_uri(server, &header);
    ogs_assert(sendmsg.http.location);

    sendmsg.CreateRspData = CreateRspData;

    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_CREATED);

    ogs_assert(response);

    ogs_assert(true == ogs_sbi_server_send_response(sbi_stream, response));

    /* The Create is answered: the TMGI that was allocated with it stays for the AF, whatever happens to the session.
     * Basis: 3GPP TS 23.247 V19.3.0, clause 7.3.2. */
    smf_mbs_sess_keep_tmgi(mbs_sess);

    /* A multicast MBS session whose MBS Session ID the profile of the MB-SMF does not include yet is put in the list of the profile
     * at the NRF, with its MBS service area when it is location dependent.
     * Basis: 3GPP TS 23.247 V19.3.0, clause 7.1.2. */
    smf_mbs_nrf_session_created(mbs_sess);

    /* The failures met by the installation of the MBS Policy Decision during the Create go to the PCF now.
     * Basis: 3GPP TS 29.537 V19.4.0, clause 5.2.4.1. */
    smf_mbs_pcf_report_flush(mbs_sess);

    if (CreateRspData)
        OpenAPI_create_rsp_data_free(CreateRspData);

    if (sendmsg.http.location)
        ogs_free(sendmsg.http.location);


        // Gated on service_type. Namf_MBSBroadcast is a Broadcast-only service (TS 23.247 cl.7.3.1 step 2 sends
        // it "if the service type is broadcast service"); a Multicast session has no TMGI-centric broadcast
        // context to create here and instead uses Namf_MBSCommunication at UE-join time, a separate procedure
        // that is NOT IMPLEMENTED.
    if (ogs_strcasecmp(mbs_sess->service_type, "BROADCAST") == 0) {
        r = smf_mbs_create_first_context(mbs_sess);
        ogs_expect(r == OGS_OK);
    }

    return OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
}

static const char *_pfcp_cause_to_problem_cause(uint8_t pfcp_cause)
{
    switch (pfcp_cause) {
    case OGS_PFCP_CAUSE_MANDATORY_IE_MISSING:
    case OGS_PFCP_CAUSE_CONDITIONAL_IE_MISSING:
	return "MANDATORY_IE_MISSING";
    case OGS_PFCP_CAUSE_INVALID_LENGTH:
        return "INCORRECT_LENGTH";
    case OGS_PFCP_CAUSE_NO_RESOURCES_AVAILABLE:
        return "INSUFFICIENT_RESOURCES";
    default:
        break;
    }
    return "SYSTEM_FAILURE";
}

uint8_t smf_n4mb_handle_session_modification_response(
        smf_mbs_sess_t *mbs_sess, ogs_pfcp_xact_t *xact,
        ogs_pfcp_session_modification_response_t *rsp)
{
    uint8_t cause_value = OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
    uint64_t modify_flags;
    uint32_t xid;

    ogs_assert(mbs_sess);
    ogs_assert(xact);
    ogs_assert(rsp);

    ogs_debug("N4mb Session Modification Response");

    modify_flags = xact->modify_flags;
    xid = xact->xid;
    ogs_pfcp_xact_commit(xact);

    if (rsp->cause.presence) {
        if (rsp->cause.u8 != OGS_PFCP_CAUSE_REQUEST_ACCEPTED) {
            cause_value = rsp->cause.u8;
            ogs_error("N4mb Session Modification of mbsSessionRef[%s] rejected by the MB-UPF: PFCP Cause [%d]",
                    mbs_sess->mbs_session_ref, cause_value);
            /* The MBS PCC rules whose MBS QoS flows the MB-UPF did not take are reported to the PCF.
             * Basis: 3GPP TS 29.537 V19.4.0, clause 5.2.4.1. */
            smf_mbs_pcf_report_queue(mbs_sess,
                    smf_mbs_pcc_report_rules(mbs_sess, OpenAPI_mbs_failure_code_RESOURCE_ALLOCATION_FAILURE));
            smf_mbs_pcf_report_flush(mbs_sess);
        }
    } else {
        ogs_error("N4mb Session Modification Response: No Cause");
        cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
    }

    /* [Implementation-defined] the removal of QoS flows that the MB-UPF refused is retained: it is sent again later, as the removal of an
     * MBS PCC rule does not fail (src/smf/mbs-retained.c). "Session context not found" is not: the MB-UPF has no session, and the
     * restoration gives it the state of the MB-SMF. */
    smf_mbs_retained_answered(mbs_sess, xid, cause_value == OGS_PFCP_CAUSE_REQUEST_ACCEPTED ? SMF_MBS_RETAINED_ACCEPTED :
            cause_value == OGS_PFCP_CAUSE_SESSION_CONTEXT_NOT_FOUND ? SMF_MBS_RETAINED_NO_SESSION : SMF_MBS_RETAINED_REFUSED);

    /* [Implementation-defined] Jaime (UPV): what the CP function does when the UP function refuses a PFCP Session
     * Modification is not specified: TS 29.244 V19.6.0 clause 6.3.3.3 has the UP function keep its context "as if the
     * PFCP Session Modification Request had not been received", and clause 6.3.3.2 only covers the success. The Apply
     * Action alone (activation, deactivation) is sent once more, as the session has it now: sending it again does no
     * harm. A second refusal is only logged. "Session context not found" is not answered with it: the MB-UPF has no
     * session to apply it to. A Modification left without answer after the PFCP retransmissions is not sent again: a
     * restarted MB-UPF has the session restored with the state of the MB-SMF, or released (pfcp_mbs_restoration()). */
    /* [Implementation-defined] Jaime (UPV): a refused change of the QoS flows is only logged. The MB-SMF keeps its
     * flows, and the MB-UPF keeps the ones it had until a later modification of those rules or a restoration. */
    if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED && cause_value != OGS_PFCP_CAUSE_SESSION_CONTEXT_NOT_FOUND &&
            (modify_flags & OGS_PFCP_MODIFY_MBS_APPLY_ACTION)) {
        smf_n4mb_modification_t mod;

        /* not marked: a second refusal is only logged */
        memset(&mod, 0, sizeof(mod));
        mod.update_apply_action = true;
        if (smf_5gc_pfcp_n4mb_send_session_modification_request(mbs_sess, &mod) != OGS_OK)
            ogs_error("The refused Apply Action of mbsSessionRef[%s] could not be sent again",
                    mbs_sess->mbs_session_ref);
    }

    /* the usage reports of a Query URR (Usage Report Trigger IMMER) or of a removed URR (TS 29.244 V18.10.0 clause
     * 5.2.2.3.1) */
    if (cause_value == OGS_PFCP_CAUSE_REQUEST_ACCEPTED) {
        uint16_t offending_ie = 0;

        if (smf_mbs_sess_take_usage_reports_of_modification_response(mbs_sess, rsp, &offending_ie) !=
                OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
            ogs_error("MBS Session mbsSessionRef[%s]: a usage report of the modification response is malformed "
                    "(IE [%u])", mbs_sess->mbs_session_ref, offending_ie);
    }

    /* the chargeable events that waited for the usage of the Query URR close their counts (TS 32.279 V19.0.0 table
     * 5.2.1.2-2: "Close the counts and start new counts with time stamps"), whatever the answer was */
    smf_mbs_chf_reports_taken(mbs_sess);

    /* A Local Ingress Tunnel the MB-UPF allocated for the modification (TS 29.244 V18.10.0 tables 7.5.3.2 and 7.5.3.5)
     * that is not the session's is a new ingress tunnel address: TS 29.532 V18.6.0 cl. 5.3.2.8.1 reports
     * "new ingress tunnel address used over the N6mb/Nmb9 reference point" (INGRESS_TUNNEL_ADD_CHANGE). */
    if (cause_value == OGS_PFCP_CAUSE_REQUEST_ACCEPTED) {
        bool changed = false;
        int i;

        if (rsp->created_updated_traffic_endpoint.presence &&
                rsp->created_updated_traffic_endpoint.local_ingress_tunnel.presence) {
            if (!_take_ingress_tunnel(mbs_sess, &rsp->created_updated_traffic_endpoint.local_ingress_tunnel, &changed))
                cause_value = OGS_PFCP_CAUSE_INVALID_LENGTH;
        } else {
            for (i = 0; i < OGS_MAX_NUM_OF_PDR && rsp->created_pdr[i].presence; i++) {
                if (rsp->created_pdr[i].local_ingress_tunnel.presence) {
                    if (!_take_ingress_tunnel(mbs_sess, &rsp->created_pdr[i].local_ingress_tunnel, &changed))
                        cause_value = OGS_PFCP_CAUSE_INVALID_LENGTH;
                    break;
                }
            }
        }
        if (changed)
            smf_mbs_sess_report_ingress_tunnel_change(mbs_sess);
    }

    return cause_value;
}

/*
 * BUG FIX: this response handler did not exist before -- no N4mb Session Deletion Request was ever sent
 * (see smf_5gc_pfcp_n4mb_send_session_deletion_request() in pfcp-path.c), so there was nothing to
 * respond to. This is what actually completes the release chain: it releases the local smf_mbs_sess_t
 * (freeing the local PFCP bookkeeping via smf_mbs_sess_release()) only once the UPF has genuinely
 * acknowledged (or rejected) tearing down its own session, instead of the caller
 * (smf_nmbsmf_handle_mbs_session_release()) freeing it eagerly before the UPF was ever told.
 */
uint8_t smf_n4mb_handle_session_deletion_response(
        smf_mbs_sess_t *mbs_sess, ogs_pfcp_xact_t *xact,
        ogs_pfcp_session_deletion_response_t *rsp)
{
    uint8_t cause_value = OGS_PFCP_CAUSE_REQUEST_ACCEPTED;

    ogs_assert(mbs_sess);
    ogs_assert(xact);
    ogs_assert(rsp);

    ogs_debug("N4mb Session Deletion Response");

    ogs_pfcp_xact_commit(xact);

    if (rsp->cause.presence) {
        if (rsp->cause.u8 != OGS_PFCP_CAUSE_REQUEST_ACCEPTED) {
            ogs_error("PFCP Cause [%d] : Not Accepted", rsp->cause.u8);
            cause_value = rsp->cause.u8;
        }
    } else {
        ogs_error("No Cause");
        cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
    }

    /* the final usage of the session (Usage Report Trigger TERMR): TS 29.244 V18.10.0 clause 5.2.2.3.2 */
    if (cause_value == OGS_PFCP_CAUSE_REQUEST_ACCEPTED) {
        uint16_t offending_ie = 0;

        if (smf_mbs_sess_take_usage_reports_of_deletion_response(mbs_sess, rsp, &offending_ie) !=
                OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
            ogs_error("MBS Session mbsSessionRef[%s]: a usage report of the deletion response is malformed "
                    "(IE [%u])", mbs_sess->mbs_session_ref, offending_ie);
    }

    if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED) {
        // An UPF-side rejection (or malformed response) shouldn't leak the SMF's own bookkeeping
        // forever -- there is no northbound caller left waiting; the 204 response was already sent by
        // smf_nmbsmf_handle_mbs_session_release() before this request was even dispatched.
        ogs_error("MBS Session N4mb deletion rejected by UPF, releasing local state anyway");
    }

    /* the MB-UPF served nothing of the MBS service area any more: its leg goes, the session goes on (unless it is released too: the release
     * waits for the answers of the MB-UPFs that are released with it) */
    if (smf_mbs_sess_leg_is_releasing(mbs_sess)) {
        smf_mbs_sess_leg_released(mbs_sess);
        if (!mbs_sess->release_triggered || !mbs_sess->del_pending)
            return cause_value;
    }

    /* the sessions of the other MB-UPFs of the session are still to be deleted: the session is released when the last is */
    if (!smf_mbs_sess_del_answered(mbs_sess))
        return cause_value;

    /* TS 32.279 V19.0.0 clause 5.2.2.2.3: step "7ch-a" follows the steps "1 to 7" of TS 23.247 (the release of the MB-UPF,
     * whose answer holds the final usage): the session is kept until the CHF has answered the Termination */
    smf_nmbsmf_mbs_session_close(mbs_sess);

    return cause_value;
}

uint8_t smf_n4mb_handle_node_report_request(
        ogs_pfcp_node_t *node, ogs_pfcp_node_report_request_t *req, uint16_t *offending_ie)
{
    ogs_assert(node);
    ogs_assert(req);
    ogs_assert(offending_ie);

    *offending_ie = 0;

    /* TS 29.244 V18.10.0 table 7.4.5.1.1-1: "Node Report Type | M" */
    if (!req->node_report_type.presence || !req->node_report_type.data || req->node_report_type.len < 1) {
        ogs_error("PFCP Node Report Request: No Node Report Type");
        *offending_ie = OGS_PFCP_NODE_REPORT_TYPE_TYPE;
        return OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
    }

    /* "User Plane Path Failure Report | C | This IE shall be present if the Node Report Type indicates a User Plane
     * Path Failure Report." (Node Report Type octet 5, bit 1, UPFR). Reports of the other types are not
     * reports of an N3mb path: nothing in TS 23.527 clause 8 gives the MB-SMF an action for them. */
    if (!(((const uint8_t *)req->node_report_type.data)[0] & 0x01)) {
        ogs_info("PFCP Node Report Request: Node Report Type [0x%02x] needs no action of the MB-SMF",
                ((const uint8_t *)req->node_report_type.data)[0]);
        return OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
    }

    if (!req->user_plane_path_failure_report.presence) {
        ogs_error("PFCP Node Report Request: the User Plane Path Failure Report is missing");
        *offending_ie = OGS_PFCP_USER_PLANE_PATH_FAILURE_REPORT_TYPE;
        return OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
    }

    /* "Remote GTP-U Peer | M ... More than one IE with this type may be included to represent multiple remote GTP-U
     * peers towards which a user plane path failure has been detected." All the peers are read before anything is
     * done: one that cannot be read refuses the report. */
    {
        ogs_ip_t peers[OGS_PFCP_MAX_NUM_OF_REMOTE_GTP_U_PEER_IN_REPORT];
        int n = 0, k;

        for (k = 0; k < OGS_PFCP_MAX_NUM_OF_REMOTE_GTP_U_PEER_IN_REPORT &&
                req->user_plane_path_failure_report.remote_gtp_u_peers[k].presence; k++) {
            if (!smf_mbs_decode_remote_gtp_u_peer(req->user_plane_path_failure_report.remote_gtp_u_peers[k].data,
                        req->user_plane_path_failure_report.remote_gtp_u_peers[k].len, &peers[n])) {
                /* TS 29.244 V18.10.0 clause 8.2.1, cause 69: "Mandatory IE incorrect" */
                ogs_error("PFCP Node Report Request: the Remote GTP-U Peer [%d] cannot be read", k);
                *offending_ie = OGS_PFCP_REMOTE_GTP_U_PEER_TYPE;
                return OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
            }
            n++;
        }
        if (n == 0) {
            /* cause 66: "Mandatory IE missing" */
            ogs_error("PFCP Node Report Request: the Remote GTP-U Peer is missing");
            *offending_ie = OGS_PFCP_REMOTE_GTP_U_PEER_TYPE;
            return OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
        }
        for (k = 0; k < n; k++)
            smf_mbs_node_report_path_failure(node, &peers[k]);
    }
    return OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
}

static bool take_multicast_transport_information(smf_mbs_sess_t *mbs_sess, ogs_tlv_octet_t *octet)
{
    ogs_pfcp_multicast_transport_information_t mti;

    ogs_assert(mbs_sess);
    ogs_assert(octet);

    /* TS 29.244 V18.10.0 clause 8.2.207: an IE whose octets are not laid out as the clause says is malformed (the
     * parser returns -1): nothing of it is taken */
    if (ogs_pfcp_parse_multicast_transport_information(&mti, octet) < 0) {
        ogs_error("MBS Session N4mb Information: the Multicast Transport Information is malformed");
        return false;
    }

    /* "Address Type 0 and Address Length 4 shall be used when Address is an IPv4 address. Address Type 1 and Address
     * Length 16 shall be used when Address is an IPv6 address. Other combinations of values are not valid." Both the
     * IP Multicast Distribution Address and the IP Source Address are in the IE: with another type the IE is not
     * valid, and nothing is taken (the NGAP builder needs both addresses of the LL SSM). */
    if (mti.ip_multicast_distribution_address.address_type > 1 || mti.ip_source_address.address_type > 1) {
        ogs_error("MBS Session N4mb Information: the Multicast Transport Information has an address of another type");
        return false;
    }

    if (mti.ip_multicast_distribution_address.address_type == 0) {
        mbs_sess->ll_ssm.dest_ip_addr.ipv4 = 1;
        mbs_sess->ll_ssm.dest_ip_addr.len = OGS_IPV4_LEN;
        mbs_sess->ll_ssm.dest_ip_addr.addr = mti.ip_multicast_distribution_address.ipv4_addr;
    } else if (mti.ip_multicast_distribution_address.address_type == 1) {
        mbs_sess->ll_ssm.dest_ip_addr.ipv6 = 1;
        mbs_sess->ll_ssm.dest_ip_addr.len = OGS_IPV6_LEN;
        memcpy(mbs_sess->ll_ssm.dest_ip_addr.addr6, mti.ip_multicast_distribution_address.ipv6_addr, OGS_IPV6_LEN);
    }
    if (mti.ip_source_address.address_type == 0) {
        mbs_sess->ll_ssm.src_ip_addr.ipv4 = 1;
        mbs_sess->ll_ssm.src_ip_addr.len = OGS_IPV4_LEN;
        mbs_sess->ll_ssm.src_ip_addr.addr = mti.ip_source_address.ipv4_addr;
    } else if (mti.ip_source_address.address_type == 1) {
        mbs_sess->ll_ssm.src_ip_addr.ipv6 = 1;
        mbs_sess->ll_ssm.src_ip_addr.len = OGS_IPV6_LEN;
        memcpy(mbs_sess->ll_ssm.src_ip_addr.addr6, mti.ip_source_address.ipv6_addr, OGS_IPV6_LEN);
    }
    if (mti.c_teid)
        mbs_sess->c_teid = be32toh(mti.c_teid);
    return true;
}

bool smf_n4mb_take_multicast_transport_information(smf_mbs_sess_t *mbs_sess, ogs_tlv_octet_t *octet)
{
    ogs_ssm_t old_ll_ssm;
    uint32_t old_c_teid;
    bool had, taken, changed;

    ogs_assert(mbs_sess);

    had = mbs_sess->ll_ssm.dest_ip_addr.ipv4 || mbs_sess->ll_ssm.dest_ip_addr.ipv6;
    old_ll_ssm = mbs_sess->ll_ssm;
    old_c_teid = mbs_sess->c_teid;
    taken = take_multicast_transport_information(mbs_sess, octet);

    /* A new N19mb multicast transport address is reported (MULT_TRANS_ADD_CHANGE); the first one is not a change.
     * Basis: 3GPP TS 29.532 V19.3.0, clause 6.2.6.3.4. */
    changed = taken && had && (mbs_sess->c_teid != old_c_teid ||
            memcmp(&old_ll_ssm.dest_ip_addr, &mbs_sess->ll_ssm.dest_ip_addr, sizeof(old_ll_ssm.dest_ip_addr)) != 0 ||
            memcmp(&old_ll_ssm.src_ip_addr, &mbs_sess->ll_ssm.src_ip_addr, sizeof(old_ll_ssm.src_ip_addr)) != 0);
    if (changed) {
        smf_mbs_ctx_report_event(mbs_sess, OpenAPI_context_status_event_type_MULT_TRANS_ADD_CHANGE, NULL);
        smf_mbs_indiv_transport_changed(mbs_sess);
    }

    return taken;
}

uint8_t smf_n4mb_handle_session_addition_response(
        smf_mbs_sess_t *mbs_sess, ogs_pfcp_xact_t *xact, ogs_pfcp_session_establishment_response_t *rsp)
{
    uint8_t cause_value = OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
    uint16_t offending_ie_value = 0;
    ogs_pfcp_pdr_t *pdr = NULL;
    int i;

    ogs_assert(mbs_sess);
    ogs_assert(xact);
    ogs_assert(rsp);
    ogs_assert(smf_mbs_sess_leg_is_added(mbs_sess));

    ogs_pfcp_xact_commit(xact);

    if (!rsp->cause.presence)
        cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
    else if (rsp->cause.u8 != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
        cause_value = rsp->cause.u8;
    else if (!rsp->up_f_seid.presence)
        cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;

    if (cause_value == OGS_PFCP_CAUSE_REQUEST_ACCEPTED) {
        ogs_pfcp_f_seid_t *up_f_seid = rsp->up_f_seid.data;

        ogs_assert(up_f_seid);
        mbs_sess->upf_n4mb_seid = be64toh(up_f_seid->seid);

        for (i = 0; i < OGS_MAX_NUM_OF_PDR; i++) {
            pdr = ogs_pfcp_handle_created_pdr(&mbs_sess->pfcp, &rsp->created_pdr[i], &cause_value, &offending_ie_value);
            if (!pdr)
                break;
        }

        /* the ingress tunnel address of the MB-UPF, as the establishment of the Create takes it (TS 29.244 V18.10.0 tables 7.5.3.2 and
         * 7.5.3.5) */
        if (rsp->created_traffic_endpoint.presence && rsp->created_traffic_endpoint.local_ingress_tunnel.presence) {
            if (!_take_ingress_tunnel(mbs_sess, &rsp->created_traffic_endpoint.local_ingress_tunnel, NULL))
                cause_value = OGS_PFCP_CAUSE_INVALID_LENGTH;
        } else {
            for (i = 0; i < OGS_MAX_NUM_OF_PDR && rsp->created_pdr[i].presence; i++) {
                if (rsp->created_pdr[i].local_ingress_tunnel.presence) {
                    if (!_take_ingress_tunnel(mbs_sess, &rsp->created_pdr[i].local_ingress_tunnel, NULL))
                        cause_value = OGS_PFCP_CAUSE_INVALID_LENGTH;
                    break;
                }
            }
        }

        /* the N3mb address of the MB-UPF: that of the F-TEID of the rule that receives from the access side */
        ogs_list_for_each(&mbs_sess->pfcp.pdr_list, pdr) {
            if (pdr->src_if == OGS_PFCP_INTERFACE_ACCESS && mbs_sess->pfcp_node->up_function_features.ftup && pdr->f_teid_len) {
                if (mbs_sess->upf_n3mb_addr)
                    ogs_freeaddrinfo(mbs_sess->upf_n3mb_addr);
                if (mbs_sess->upf_n3mb_addr6)
                    ogs_freeaddrinfo(mbs_sess->upf_n3mb_addr6);
                ogs_assert(OGS_OK == ogs_pfcp_f_teid_to_sockaddr(&pdr->f_teid, pdr->f_teid_len,
                            &mbs_sess->upf_n3mb_addr, &mbs_sess->upf_n3mb_addr6));
            }
        }

        if (cause_value == OGS_PFCP_CAUSE_REQUEST_ACCEPTED && rsp->mbs_session_n4mb_information.presence &&
                rsp->mbs_session_n4mb_information.multicast_transport_information.presence &&
                !smf_n4mb_take_multicast_transport_information(mbs_sess,
                    &rsp->mbs_session_n4mb_information.multicast_transport_information))
            cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
    }

    if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED) {
        ogs_error("MBS session mbsSessionRef[%s]: an MB-UPF that its new MBS service area needs does not take it, cause [%d]",
                mbs_sess->mbs_session_ref ? mbs_sess->mbs_session_ref : "", cause_value);
        /* an MB-UPF that accepted holds a session that is deleted again with the other legs of the Update (its UP F-SEID is kept) */
    } else {
        /* TS 32.279 V19.0.0 table 5.2.1.2-1: "Connection established with UPF" */
        smf_mbs_chf_session_event(mbs_sess, SMF_MBS_CHF_TRIGGER_UPF_ESTABLISHED);
        /* as at the Create: the FARs drop until the MB-UPF has a tunnel to send to, or while the session is inactive */
        if (smf_mbs_sess_drop_until_dl_tunnels(mbs_sess) || smf_mbs_sess_forwarding_stopped(mbs_sess))
            smf_mbs_sess_send_apply_action(mbs_sess);
    }

    smf_mbs_sess_add_answered(mbs_sess, cause_value == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    return cause_value;
}

uint8_t smf_n4mb_handle_session_restoration_response(
        smf_mbs_sess_t *mbs_sess, ogs_pfcp_xact_t *xact,
        ogs_pfcp_session_establishment_response_t *rsp)
{
    uint8_t cause_value = OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
    uint16_t offending_ie_value = 0;
    bool relocating = mbs_sess->relocating;
    bool ingress_changed = false;
    int i;

    ogs_assert(mbs_sess);
    ogs_assert(xact);
    ogs_assert(rsp);

    ogs_pfcp_xact_commit(xact);

    if (!rsp->cause.presence)
        cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
    else
        cause_value = rsp->cause.u8;
    if (cause_value == OGS_PFCP_CAUSE_REQUEST_ACCEPTED && !rsp->up_f_seid.presence)
        cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;

    if (cause_value == OGS_PFCP_CAUSE_REQUEST_ACCEPTED) {
        ogs_pfcp_f_seid_t *up_f_seid = rsp->up_f_seid.data;
        ogs_pfcp_pdr_t *pdr = NULL;

        mbs_sess->upf_n4mb_seid = be64toh(up_f_seid->seid);

        for (i = 0; i < OGS_MAX_NUM_OF_PDR; i++) {
            pdr = ogs_pfcp_handle_created_pdr(&mbs_sess->pfcp, &rsp->created_pdr[i], &cause_value,
                    &offending_ie_value);
            if (!pdr)
                break;
        }

        /* the ingress tunnel is the address the request gave (the MB-UPF "shall allocate the same ... ingress tunnel
         * address if possible"); what it returns is taken in as at the establishment */
        if (rsp->created_traffic_endpoint.presence && rsp->created_traffic_endpoint.local_ingress_tunnel.presence) {
            if (!_take_ingress_tunnel(mbs_sess, &rsp->created_traffic_endpoint.local_ingress_tunnel, &ingress_changed))
                cause_value = OGS_PFCP_CAUSE_INVALID_LENGTH;
        } else {
            for (i = 0; i < OGS_MAX_NUM_OF_PDR && rsp->created_pdr[i].presence; i++) {
                if (rsp->created_pdr[i].local_ingress_tunnel.presence) {
                    if (!_take_ingress_tunnel(mbs_sess, &rsp->created_pdr[i].local_ingress_tunnel, &ingress_changed))
                        cause_value = OGS_PFCP_CAUSE_INVALID_LENGTH;
                    break;
                }
            }
        }

        /* At an alternative MB-UPF "the alternative MB-UPF will assign: a new N3mb and/or N19mb LL SSM address and
         * C-TEID, if multicast transport is used on N3mb and/or N19mb; and/or a new N6mb and/or Nmb9 ingress tunnel
         * address, if unicast transport is used on N6mb and/or Nmb9." (TS 23.527 V18.6.0 clause 8.2.3) */
        if (relocating && rsp->mbs_session_n4mb_information.presence &&
                rsp->mbs_session_n4mb_information.multicast_transport_information.presence &&
                !smf_n4mb_take_multicast_transport_information(mbs_sess,
                    &rsp->mbs_session_n4mb_information.multicast_transport_information))
            cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
    }

    if (smf_mbs_sess_restoration_response(mbs_sess, cause_value) && cause_value == OGS_PFCP_CAUSE_REQUEST_ACCEPTED) {
        /* the Create FAR holds SMF_N4MB_MAX_UNICAST_PARAMS tunnels: the others are given now, with the changes that
         * came while the restoration was pending */
        smf_mbs_tunnel_changes_t changes;
        smf_mbs_dl_tunnel_t *tunnel = NULL;
        int n = 0;

        memset(&changes, 0, sizeof(changes));
        changes = mbs_sess->deferred_tunnel_changes;
        memset(&mbs_sess->deferred_tunnel_changes, 0, sizeof(mbs_sess->deferred_tunnel_changes));
        ogs_list_for_each(&mbs_sess->dl_tunnel_list, tunnel) {
            if (tunnel->mb_upf != smf_mbs_sess_mb_upf_in_hand(mbs_sess))
                continue;       /* a tunnel of another MB-UPF is that MB-UPF's to be given */
            if (smf_mbs_sess_dl_tunnel_id_given_before(mbs_sess, tunnel))
                continue;       /* a tunnel that several NG-RAN nodes gave is given once, as in the Create FAR */
            if (n++ < SMF_N4MB_MAX_UNICAST_PARAMS)
                continue;
            int k;
            bool listed = false;

            for (k = 0; k < changes.count; k++)     /* a deferred change gives it already */
                if (changes.change[k].has_add && changes.change[k].add_id == tunnel->unicast_params_id)
                    listed = true;
            if (listed)
                continue;
            if (changes.count >= SMF_MBS_MAX_TUNNEL_CHANGES)
                break;
            memset(&changes.change[changes.count], 0, sizeof(changes.change[changes.count]));
            changes.change[changes.count].has_add = true;
            changes.change[changes.count].add_addr = tunnel->addr;
            changes.change[changes.count].add_teid = tunnel->teid;
            changes.change[changes.count].add_id = tunnel->unicast_params_id;
            changes.change[changes.count].mb_upf = tunnel->mb_upf;
            changes.count++;
        }
        if (changes.count > 0)
            smf_mbs_sess_send_tunnel_changes(mbs_sess, &changes);
        /* the Create FAR gives the Apply Action of an active session: an inactive one is told to drop again */
        if (smf_mbs_sess_forwarding_stopped(mbs_sess))
            smf_mbs_sess_send_apply_action(mbs_sess);

        if (relocating) {
            /* Clause 8.2.3: "the MB-SMF shall update the AMFs handling the ... broadcast MBS session ... about the
             * new N3mb LL SSM address and C-TEID by sending ... an Namf_MBSBroadcast ContextUpdate Request
             * (Broadcast Session Modification Request including the new MB-UPF LL SSM address and C-TEID) for a
             * broadcast MBS session", and "if unicast transport is used on N6mb and/or Nmb9: the MB-SMF shall update
             * the AF/NEF/MBSF about the new N6mb/Nmb9 ingress tunnel address ... by sending an Nmbsmf_MBSSession_
             * StatusNotify request including an "Ingress Tunnel Address Change" event". */
            if (mbs_sess->ll_ssm.dest_ip_addr.ipv4 || mbs_sess->ll_ssm.dest_ip_addr.ipv6)
                smf_sbi_send_mbs_broadcast_context_update_mb_upf(mbs_sess, smf_mbs_sess_mb_upf_in_hand(mbs_sess));
            if (ingress_changed)
                smf_mbs_sess_report_ingress_tunnel_change(mbs_sess);
        }
    }

    return cause_value;
}

smf_mbs_sess_t *smf_n4mb_find_session_to_take_over(const ogs_pfcp_session_report_request_t *req)
{
    const ogs_pfcp_f_seid_t *f_seid;

    if (!req->old_cp_f_seid.presence || !req->old_cp_f_seid.data || req->old_cp_f_seid.len < 1 + sizeof(uint64_t))
        return NULL;

    f_seid = req->old_cp_f_seid.data;
    return smf_mbs_sess_find_by_seid(be64toh(f_seid->seid));
}

/*
 * The MB-SMF that takes the session over answers with the CP F-SEID it assigns and its Node ID.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 7.5.9.1.
 */
void smf_n4mb_take_over_session(
        smf_mbs_sess_t *mbs_sess, ogs_pfcp_xact_t *xact, ogs_pfcp_session_report_request_t *req)
{
    uint16_t offending_ie = 0;
    uint8_t cause;
    ogs_pkbuf_t *n4buf;
    ogs_pfcp_header_t h;

    ogs_assert(mbs_sess);
    ogs_assert(xact);
    ogs_assert(req);

    cause = smf_n4mb_handle_session_report_request(mbs_sess, req, &offending_ie);
    if (cause != OGS_PFCP_CAUSE_REQUEST_ACCEPTED) {
        ogs_pfcp_send_error_message(xact, mbs_sess->upf_n4mb_seid, OGS_PFCP_SESSION_REPORT_RESPONSE_TYPE,
                cause, offending_ie);
        return;
    }

    n4buf = ogs_pfcp_build_session_report_response_takeover(
            OGS_PFCP_SESSION_REPORT_RESPONSE_TYPE, cause, mbs_sess->smf_n4mb_seid);
    if (!n4buf) {
        ogs_error("Cannot build the PFCP Session Report Response of the takeover");
        return;
    }
    memset(&h, 0, sizeof(h));
    h.type = OGS_PFCP_SESSION_REPORT_RESPONSE_TYPE;
    h.seid = mbs_sess->upf_n4mb_seid;
    if (ogs_pfcp_xact_update_tx(xact, &h, n4buf) != OGS_OK) {
        ogs_error("ogs_pfcp_xact_update_tx() failed");
        return;
    }
    ogs_expect(ogs_pfcp_xact_commit(xact) == OGS_OK);
}

uint8_t smf_n4mb_handle_session_report_request(
        smf_mbs_sess_t *mbs_sess, ogs_pfcp_session_report_request_t *req, uint16_t *offending_ie)
{
    ogs_pfcp_report_type_t type;
    bool activated = false;

    ogs_assert(mbs_sess);
    ogs_assert(req);
    ogs_assert(offending_ie);

    *offending_ie = 0;

    /* TS 29.244 V18.10.0 table 7.5.8.1-1: "Report Type | M" */
    if (!req->report_type.presence) {
        ogs_error("PFCP Session Report Request of mbsSessionRef[%s]: No Report Type", mbs_sess->mbs_session_ref);
        *offending_ie = OGS_PFCP_REPORT_TYPE_TYPE;
        return OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
    }
    type.value = req->report_type.u8;

    if (type.downlink_data_report) {
        /* "Downlink Data Report | C | This IE shall be present if the Report Type indicates a Downlink Data Report";
         * its "PDR ID | M" */
        if (!req->downlink_data_report.presence) {
            ogs_error("PFCP Session Report Request of mbsSessionRef[%s]: the Downlink Data Report is missing",
                    mbs_sess->mbs_session_ref);
            *offending_ie = OGS_PFCP_DOWNLINK_DATA_REPORT_TYPE;
            return OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
        }
        if (!req->downlink_data_report.pdr_id.presence) {
            ogs_error("PFCP Session Report Request of mbsSessionRef[%s]: the Downlink Data Report has no PDR ID",
                    mbs_sess->mbs_session_ref);
            *offending_ie = OGS_PFCP_PDR_ID_TYPE;
            return OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
        }
        /* TS 29.244 V19.6.0 clause 5.34.2.4: the multicast MBS session that the MB-UPF deactivated and asked to report the
         * receipt of subsequent DL data is activated by this report; TS 23.247 V19.3.0 clause 7.2.5.2 step 1: "the MB-UPF
         * sends N4mb Notification (N4 Session ID) to the MB-SMF for indicating the arrival of DL MBS data." */
        activated = smf_mbs_sess_dl_data_reported(mbs_sess, req->downlink_data_report.pdr_id.u16);
    }

    /* TS 29.244 V18.10.0 clause 5.34.2.5: the MB-UPF "shall measure and report the requested MBS data usage as defined in
     * clause 5.2.2"; table 7.5.8.1-1: "Usage Report | C | This IE shall be present if the Report Type indicates a
     * Usage Report" */
    if (type.usage_report) {
        uint8_t cause;

        if (!req->usage_report[0].presence) {
            ogs_error("PFCP Session Report Request of mbsSessionRef[%s]: Report Type USAR without a Usage Report",
                    mbs_sess->mbs_session_ref);
            *offending_ie = OGS_PFCP_USAGE_REPORT_SESSION_REPORT_REQUEST_TYPE;
            return OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
        }
        cause = smf_mbs_sess_take_usage_reports_of_report_request(mbs_sess, req, offending_ie);
        if (cause != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
            return cause;
    }

    /* TS 29.244 V19.6.0 clause 5.34.2.4: "At deactivation of a Multicast MBS Session, e.g. triggered by receiving an user
     * plane inactivity report from the MB-UPF ... the MB-SMF shall send a PFCP Session Modification Request message".
     * A report that comes with DL data that activated the session in the same message is out of date. */
    if (type.user_plane_inactivity_report && !activated)
        smf_mbs_sess_up_inactivity_reported(mbs_sess);

    if (!type.downlink_data_report && !type.user_plane_inactivity_report && !type.usage_report)
        ogs_info("MBS Session mbsSessionRef[%s]: Session Report of type [0x%02x] needs no action of the MB-SMF",
                mbs_sess->mbs_session_ref, type.value);

    return OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
}
