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

#include "gsm-handler.h"
#include "mbs-timer.h"
#include "sbi-path.h"
#include "pfcp-path.h"
#include "ngap-build.h"
#include "mbs-nas.h"
#include "mbs-join.h"
#include "mbs-ctxcons.h"
#include "mbs-qosflow.h"
#include "mbs-aoi.h"
#include "pdu-chf.h"

#include "ipfw/ipfw2.h"

#undef OGS_LOG_DOMAIN
#define OGS_LOG_DOMAIN __gsm_log_domain

/* Rejection cause of a Received MBS information (bits 6 to 8 of octet 4).
 * Basis: 3GPP TS 24.501 V19.9.0, clause 9.11.4.31. */
#define SMF_MBS_NAS_CAUSE_NOT_AUTHORIZED   0x2
#define SMF_MBS_NAS_CAUSE_SESSION_RELEASED 0x6

void gsm_decide_pdu_session_establishment_mbs_joins(smf_sess_t *sess)
{
    smf_ue_t *smf_ue = NULL;
    smf_mbs_nas_session_info_t *info = NULL;

    ogs_assert(sess);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);

    if (sess->mbs_join_decided)
        return;
    sess->mbs_join_decided = true;

    ogs_list_for_each(&sess->mbs_join_request_list, info) {
        smf_mbs_sess_t *mbs_sess = NULL;

        if (info->has_ssm && !info->recognized) {
            /* The entry names its MBS session by the source and the destination address; the Received MBS information
             * names it by its TMGI, so that an SSM of no MBS session of this SMF gets none.
             * Basis: 3GPP TS 24.501 V19.9.0, clause 6.4.1.3. */
            smf_mbs_sess_t *by_ssm = smf_mbs_sess_find_by_ssm(&info->ssm);

            if (by_ssm && by_ssm->tmgi)
                smf_mbs_nas_session_info_set_tmgi(info, by_ssm->tmgi);
            else
                ogs_warn("[%s:%d] MBS join with the PDU session establishment: the SSM is of no MBS session of this SMF, no "
                        "Received MBS information for it", smf_ue->supi, sess->psi);
        }

        if (!info->recognized)
            continue;

        /* A request that establishes the PDU session can only join, a leave names no session and has no answer.
         * Basis: 3GPP TS 24.501 V19.9.0, clause 6.4.1.2. */
        if (info->operation != SMF_MBS_NAS_OPERATION_JOIN) {
            ogs_free(info->tmgi.mbs_service_id);
            info->tmgi.mbs_service_id = NULL;
            info->recognized = false;
            continue;
        }

        mbs_sess = smf_mbs_sess_find_by_tmgi(&info->tmgi);
        if (mbs_sess && mbs_sess->service_type &&
                ogs_strcasecmp(mbs_sess->service_type, "MULTICAST") != 0)
            mbs_sess = NULL;
        if (!mbs_sess && smf_mbs_ctx_cons_is_ready(smf_mbs_ctx_cons_find_by_tmgi(&info->tmgi))) {
            /* The session is one of another MB-SMF, of which the SMF holds the context it subscribed to. */
            smf_mbs_ctx_cons_t *cons = smf_mbs_ctx_cons_find_by_tmgi(&info->tmgi);
            /* a UE outside the area(s) that the MB-SMF reported is refused, as for a session of this SMF.
             * Basis: 3GPP TS 23.247 V19.3.0, clauses 7.2.4.2.1 and 7.2.4.3.2. */
            smf_mbs_cons_place_e place = smf_mbs_cons_locate_ue(cons, &sess->nr_tai, &sess->nr_cgi, &info->has_area_session_id,
                    &info->area_session_id, &info->service_area_copy);

            info->mbs_sess_found = true;
            if (place == SMF_MBS_CONS_PLACE_OUTSIDE) {
                info->rejection_cause = SMF_MBS_NAS_CAUSE_OUTSIDE_LOCAL_AREA;
                info->service_area = info->service_area_copy;
                ogs_warn("[%s:%d] MBS join with the PDU session establishment REJECTED, the UE is outside of the MBS service area(s) "
                        "(the context of another MB-SMF)", smf_ue->supi, sess->psi);
                continue;
            }
            if (!smf_ue_mbs_join_authorized(smf_ue, &info->tmgi, NULL, cons->has_any_ue_ind && cons->any_ue_ind)) {
                info->rejection_cause = SMF_MBS_NAS_CAUSE_NOT_AUTHORIZED;
                ogs_warn("[%s:%d] MBS join with the PDU session establishment REJECTED, not authorized (the context of "
                        "another MB-SMF)", smf_ue->supi, sess->psi);
                continue;
            }
            /* the session starts later than the operator's limit: refused, with the back-off timer if there is one.
             * Basis: 3GPP TS 24.501 V19.9.0, clause 6.4.1.3. */
            if (!smf_mbs_ctx_cons_has_joined_ue(cons, sess->id) &&
                    smf_mbs_timer_early_join_rejected(cons->start_time, &info->has_back_off, &info->back_off)) {
                info->rejection_cause = SMF_MBS_NAS_CAUSE_NOT_STARTED;
                info->service_area = info->service_area_copy;
                ogs_warn("[%s:%d] MBS join with the PDU session establishment REJECTED, the session of another MB-SMF starts at %s",
                        smf_ue->supi, sess->psi, cons->start_time);
                continue;
            }
            smf_mbs_ctx_cons_add_joined_ue(cons, sess->id);
            info->service_area = info->service_area_copy;
            /* the accepted join subscribes the Area Of Interest at the AMF, as for a session of this SMF.
             * Basis: 3GPP TS 23.247 V19.3.0, clauses 7.2.4.2.1 and 7.2.4.3.2. */
            smf_mbs_aoi_joined_context(sess, cons);
            /* with a QoS flow dedicated for multicast for each of its QoS flows. Basis: 3GPP TS 24.501 V19.9.0, clause 6.4.1.3. */
            smf_mbs_assoc_flows_join_cons(sess, &info->tmgi, &cons->flow_list);
            ogs_info("[%s:%d] MBS join with the PDU session establishment (authorized, the context of another MB-SMF)",
                    smf_ue->supi, sess->psi);
            continue;
        }
        if (!mbs_sess) {
            /* A session this process holds no context of, and of which no other MB-SMF reported one, is refused (cause 5, which
             * the builder gives to a join of a session not found). Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.1.3. */
            ogs_warn("[%s:%d] MBS join with the PDU session establishment REJECTED, no MBS Session Context for the "
                    "TMGI", smf_ue->supi, sess->psi);
            continue;
        }
        info->mbs_sess_found = true;

        if (mbs_sess->release_triggered) {
            info->rejection_cause = SMF_MBS_NAS_CAUSE_SESSION_RELEASED;
            continue;
        }

        /* the join takes the part that covers the UE and is refused outside all parts, and outside the area of a local session.
         * Basis: 3GPP TS 23.247 V19.3.0, clauses 7.2.4.2.1 and 7.2.4.3.2. */
        if (mbs_sess->location_dependent) {
            smf_mbs_sess_t *part = smf_mbs_sess_find_by_tmgi_and_location(&info->tmgi, &sess->nr_tai, &sess->nr_cgi);

            if (!part) {
                info->rejection_cause = SMF_MBS_NAS_CAUSE_OUTSIDE_LOCAL_AREA;
                ogs_warn("[%s:%d] MBS Session[%d]: join with the PDU session establishment REJECTED, the UE is outside of all its MBS "
                        "service areas", smf_ue->supi, sess->psi, mbs_sess->index);
                continue;
            }
            mbs_sess = part;
            info->has_area_session_id = true;
            info->area_session_id = part->area_session_id;
        }
        if (smf_mbs_sess_is_local(mbs_sess) && !smf_mbs_sess_covers_location(mbs_sess, &sess->nr_tai, &sess->nr_cgi)) {
            info->rejection_cause = SMF_MBS_NAS_CAUSE_OUTSIDE_LOCAL_AREA;
            info->service_area = mbs_sess->mbs_service_area;
            ogs_warn("[%s:%d] MBS Session[%d]: join with the PDU session establishment REJECTED, the UE is outside of its MBS service "
                    "area", smf_ue->supi, sess->psi, mbs_sess->index);
            continue;
        }

        /* A join that the subscription does not allow is refused in the Received MBS container, the PDU session is
         * established. Basis: 3GPP TS 24.501 V19.9.0, clause 6.4.1.3. */
        if (!smf_ue_mbs_join_authorized(smf_ue, &info->tmgi, mbs_sess->ssm, mbs_sess->any_ue_ind)) {
            info->rejection_cause = SMF_MBS_NAS_CAUSE_NOT_AUTHORIZED;
            ogs_warn("[%s:%d] MBS Session[%d]: join with the PDU session establishment REJECTED, not authorized",
                    smf_ue->supi, sess->psi, mbs_sess->index);
            continue;
        }

        /* the session starts later than the operator's limit: refused, with the MBS service area and the back-off timer if there is one.
         * Basis: 3GPP TS 24.501 V19.9.0, clause 6.4.1.3. */
        if (!smf_mbs_sess_has_joined_ue(mbs_sess, sess->id) &&
                smf_mbs_timer_early_join_rejected(mbs_sess->start_time, &info->has_back_off, &info->back_off)) {
            info->rejection_cause = SMF_MBS_NAS_CAUSE_NOT_STARTED;
            if (!mbs_sess->location_dependent)
                info->service_area = mbs_sess->mbs_service_area;
            ogs_warn("[%s:%d] MBS Session[%d]: join with the PDU session establishment REJECTED, the session starts at %s",
                    smf_ue->supi, sess->psi, mbs_sess->index, mbs_sess->start_time);
            continue;
        }

        smf_mbs_sess_add_joined_ue(mbs_sess, sess->id);
        /* with a QoS flow dedicated for multicast for each of its QoS flows. Basis: 3GPP TS 24.501 V19.9.0, clause 6.4.1.3. */
        smf_mbs_assoc_flows_join(sess, &info->tmgi, &mbs_sess->mbs_qos_flow_list);
        /* the Join Accept names the area of a session that has one, and the accepted join subscribes the Area Of Interest at the AMF.
         * Basis: 3GPP TS 23.247 V19.3.0, clauses 7.2.4.2.1 and 7.2.4.3.2. */
        if (!mbs_sess->location_dependent)
            info->service_area = mbs_sess->mbs_service_area;
        smf_mbs_aoi_joined(sess, mbs_sess);
        ogs_info("[%s:%d] MBS Session[%d]: joined with the PDU session establishment (authorized)",
                smf_ue->supi, sess->psi, mbs_sess->index);
    }
}

void gsm_take_pdu_session_establishment_mbs_container(
        smf_sess_t *sess,
        ogs_nas_5gs_pdu_session_establishment_request_t *
            pdu_session_establishment_request)
{
    smf_ue_t *smf_ue = NULL;

    ogs_assert(sess);
    ogs_assert(pdu_session_establishment_request);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);

    /* The UE joins with the establishment of the PDU session, the entries wait for the ACCEPT that answers them.
     * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.1.3. */
    smf_mbs_nas_session_info_list_free(&sess->mbs_join_request_list);
    ogs_list_init(&sess->mbs_join_request_list);
    sess->mbs_join_decided = false;
    if (pdu_session_establishment_request->presencemask &
        OGS_NAS_5GS_PDU_SESSION_ESTABLISHMENT_REQUEST_REQUESTED_MBS_CONTAINER_PRESENT) {
        int n = smf_mbs_nas_parse_requested_mbs_container(
                &pdu_session_establishment_request->requested_mbs_container,
                &sess->mbs_join_request_list);

        ogs_info("[%s:%d] PDU session establishment with a Requested MBS container: %d multicast MBS session information "
                "entries", smf_ue->supi, sess->psi, n);
    }

    /* A multicast MBS session this process holds no context of may be one of another MB-SMF: the SMF discovers it and subscribes to
     * the context, and the ACCEPT that answers the join waits for it. Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.1.3. */
    sess->mbs_cons_wait = 0;
    sess->mbs_establishment_parked = false;
    smf_mbs_ctx_cons_start_for_establishment(sess);
}

int gsm_handle_pdu_session_establishment_request(
        smf_sess_t *sess, ogs_sbi_stream_t *stream,
        ogs_nas_5gs_pdu_session_establishment_request_t *
            pdu_session_establishment_request)
{
    ogs_nas_integrity_protection_maximum_data_rate_t *
        integrity_protection_maximum_data_rate =
            &pdu_session_establishment_request->
                integrity_protection_maximum_data_rate;
    ogs_nas_pdu_session_type_t *pdu_session_type = NULL;
    ogs_nas_ssc_mode_t *ssc_mode = NULL;
    int r;

    ogs_assert(sess);
    ogs_assert(stream);
    ogs_assert(pdu_session_establishment_request);

    pdu_session_type = &pdu_session_establishment_request->pdu_session_type;
    ogs_assert(pdu_session_type);
    ssc_mode = &pdu_session_establishment_request->ssc_mode;

    switch (integrity_protection_maximum_data_rate->dl) {
    case OGS_NAS_INTEGRITY_PROTECTION_MAXIMUM_DATA_RATE_64KBPS:
        sess->integrity_protection.mbr_dl =
            OpenAPI_max_integrity_protected_data_rate__64_KBPS;
        break;
    case OGS_NAS_INTEGRITY_PROTECTION_MAXIMUM_DATA_RATE_FULL:
        sess->integrity_protection.mbr_dl =
            OGS_NAS_INTEGRITY_PROTECTION_MAXIMUM_DATA_RATE_FULL;
        break;
    default:
        sess->integrity_protection.mbr_dl =
            OGS_NAS_INTEGRITY_PROTECTION_MAXIMUM_DATA_RATE_NULL;
        break;
    }
    switch (integrity_protection_maximum_data_rate->ul) {
    case OGS_NAS_INTEGRITY_PROTECTION_MAXIMUM_DATA_RATE_64KBPS:
        sess->integrity_protection.mbr_ul =
            OpenAPI_max_integrity_protected_data_rate__64_KBPS;
        break;
    case OGS_NAS_INTEGRITY_PROTECTION_MAXIMUM_DATA_RATE_FULL:
        sess->integrity_protection.mbr_ul =
            OGS_NAS_INTEGRITY_PROTECTION_MAXIMUM_DATA_RATE_FULL;
        break;
    default:
        sess->integrity_protection.mbr_ul =
            OGS_NAS_INTEGRITY_PROTECTION_MAXIMUM_DATA_RATE_NULL;
        break;
    }

    if (pdu_session_establishment_request->presencemask &
        OGS_NAS_5GS_PDU_SESSION_ESTABLISHMENT_REQUEST_PDU_SESSION_TYPE_PRESENT)
        sess->ue_session_type = pdu_session_type->value;

    if (pdu_session_establishment_request->presencemask &
        OGS_NAS_5GS_PDU_SESSION_ESTABLISHMENT_REQUEST_SSC_MODE_PRESENT)
        sess->ue_ssc_mode = ssc_mode->value;

    gsm_take_pdu_session_establishment_mbs_container(sess, pdu_session_establishment_request);

    if (pdu_session_establishment_request->presencemask &
        OGS_NAS_5GS_PDU_SESSION_ESTABLISHMENT_REQUEST_EXTENDED_PROTOCOL_CONFIGURATION_OPTIONS_PRESENT) {
        OGS_NAS_STORE_DATA(&sess->nas.ue_epco,
            &pdu_session_establishment_request->
                extended_protocol_configuration_options);
    }

    r = smf_sbi_discover_and_send(OpenAPI_service_name_nudm_sdm, NULL,
            smf_nudm_sdm_build_get,
            sess, stream, 0, (char *)OGS_SBI_RESOURCE_NAME_SM_DATA);
    ogs_expect(r == OGS_OK);
    ogs_assert(r != OGS_ERROR);

    /* TS 23.247 V18.8.0 cl.6.4.2's own proactive ("during") fetch of MBS
     * subscription data, cached on smf_ue_t for smf_ue_mbs_join_authorized()
     * (mbs-join.h) to consult synchronously at a later join request -- see
     * that function's own comment for the full citation and this slice's
     * recorded scope.
     *
     * Fired independently of the SM Data call above and bound to NO stream
     * (NULL below): its answer is only cached and never replies on `stream`,
     * so it must not depend on that stream. The SMF answers the AMF on
     * `stream` as soon as the SM Data / SDM Subscription chain is through, and
     * the SBI library cancels every transaction still attached to a stream
     * when the stream closes (stream_remove_xact_all(), lib/sbi/nghttp2-
     * server.c): a fetch attached to `stream` that is answered after the
     * chain is lost, and so is the join authorization of the UE. Its answer
     * is dispatched by smf_state_operational() (smf-sm.c) and cached whatever
     * state the PDU session is in; a failure to send it, or a timeout, is
     * logged and never answered on `stream`. */
    r = smf_sbi_discover_and_send(OpenAPI_service_name_nudm_sdm, NULL,
            smf_nudm_sdm_build_get,
            sess, NULL, 0, (char *)OGS_SBI_RESOURCE_NAME_5MBS_DATA);
    ogs_expect(r == OGS_OK);
    ogs_assert(r != OGS_ERROR);

    return OGS_OK;
}

static int reconfigure_packet_filter(
        smf_pf_t *pf, ogs_nas_qos_rule_t *qos_rule, int i)
{
    int j;

    ogs_assert(pf);
    ogs_assert(qos_rule);

    memset(&pf->ipfw_rule, 0, sizeof(ogs_ipfw_rule_t));
    pf->direction = qos_rule->pf[i].direction;
    for (j = 0; j < qos_rule->pf[i].content.num_of_component; j++) {
        switch(qos_rule->pf[i].content.component[j].type) {
        case OGS_PACKET_FILTER_MATCH_ALL:
            break;
        case OGS_PACKET_FILTER_PROTOCOL_IDENTIFIER_NEXT_HEADER_TYPE:
            pf->ipfw_rule.proto = qos_rule->pf[i].content.component[j].proto;
            break;
        case OGS_PACKET_FILTER_IPV4_REMOTE_ADDRESS_TYPE:
            pf->ipfw_rule.ipv4_dst = 1;
            pf->ipfw_rule.ip.dst.addr[0] =
                qos_rule->pf[i].content.component[j].ipv4.addr;
            pf->ipfw_rule.ip.dst.mask[0] =
                qos_rule->pf[i].content.component[j].ipv4.mask;
            break;
        case OGS_PACKET_FILTER_IPV4_LOCAL_ADDRESS_TYPE:
            pf->ipfw_rule.ipv4_src = 1;
            pf->ipfw_rule.ip.src.addr[0] =
                qos_rule->pf[i].content.component[j].ipv4.addr;
            pf->ipfw_rule.ip.src.mask[0] =
                qos_rule->pf[i].content.component[j].ipv4.mask;
            break;
        case OGS_PACKET_FILTER_IPV6_REMOTE_ADDRESS_TYPE:
            pf->ipfw_rule.ipv6_dst = 1;
            memcpy(pf->ipfw_rule.ip.dst.addr,
                qos_rule->pf[i].content.component[j].ipv6_mask.addr,
                sizeof(pf->ipfw_rule.ip.dst.addr));
            memcpy(pf->ipfw_rule.ip.dst.mask,
                qos_rule->pf[i].content.component[j].ipv6_mask.mask,
                sizeof(pf->ipfw_rule.ip.dst.mask));
            break;
        case OGS_PACKET_FILTER_IPV6_REMOTE_ADDRESS_PREFIX_LENGTH_TYPE:
            pf->ipfw_rule.ipv6_dst = 1;
            memcpy(pf->ipfw_rule.ip.dst.addr,
                qos_rule->pf[i].content.component[j].ipv6_mask.addr,
                sizeof(pf->ipfw_rule.ip.dst.addr));
            n2mask((struct in6_addr *)pf->ipfw_rule.ip.dst.mask,
                qos_rule->pf[i].content.component[j].ipv6.prefixlen);
            break;
        case OGS_PACKET_FILTER_IPV6_LOCAL_ADDRESS_TYPE:
            pf->ipfw_rule.ipv6_src = 1;
            memcpy(pf->ipfw_rule.ip.src.addr,
                qos_rule->pf[i].content.component[j].ipv6_mask.addr,
                sizeof(pf->ipfw_rule.ip.src.addr));
            memcpy(pf->ipfw_rule.ip.src.mask,
                qos_rule->pf[i].content.component[j].ipv6_mask.mask,
                sizeof(pf->ipfw_rule.ip.src.mask));
            break;
        case OGS_PACKET_FILTER_IPV6_LOCAL_ADDRESS_PREFIX_LENGTH_TYPE:
            pf->ipfw_rule.ipv6_src = 1;
            memcpy(pf->ipfw_rule.ip.src.addr,
                qos_rule->pf[i].content.component[j].ipv6_mask.addr,
                sizeof(pf->ipfw_rule.ip.src.addr));
            n2mask((struct in6_addr *)pf->ipfw_rule.ip.src.mask,
                qos_rule->pf[i].content.component[j].ipv6.prefixlen);
            break;
        case OGS_PACKET_FILTER_SINGLE_LOCAL_PORT_TYPE:
            pf->ipfw_rule.port.src.low = pf->ipfw_rule.port.src.high =
                    qos_rule->pf[i].content.component[j].port.low;
            break;
        case OGS_PACKET_FILTER_SINGLE_REMOTE_PORT_TYPE:
            pf->ipfw_rule.port.dst.low = pf->ipfw_rule.port.dst.high =
                    qos_rule->pf[i].content.component[j].port.low;
            break;
        case OGS_PACKET_FILTER_LOCAL_PORT_RANGE_TYPE:
            pf->ipfw_rule.port.src.low =
                qos_rule->pf[i].content.component[j].port.low;
            pf->ipfw_rule.port.src.high =
                qos_rule->pf[i].content.component[j].port.high;
            break;
        case OGS_PACKET_FILTER_REMOTE_PORT_RANGE_TYPE:
            pf->ipfw_rule.port.dst.low =
                qos_rule->pf[i].content.component[j].port.low;
            pf->ipfw_rule.port.dst.high =
                qos_rule->pf[i].content.component[j].port.high;
            break;
        default:
            ogs_error("Unknown Packet Filter Type(%d)",
                    qos_rule->pf[i].content.component[j].type);
            return OGS_ERROR;
        }
    }

    return j;
}

#define qos_flow_find_or_add(list, node, member)        \
    do {                                                \
        smf_bearer_t *iter = NULL;                      \
        bool found = false;                             \
                                                        \
        ogs_assert(node);                               \
                                                        \
        ogs_list_for_each_entry(list, iter, member) {   \
            if (iter->qfi == node->qfi) {               \
                found = true;                           \
                break;                                  \
            }                                           \
        }                                               \
        if (found == false) {                           \
            ogs_list_add(list, &node->member);          \
        }                                               \
    } while(0);

int gsm_handle_pdu_session_modification_qos_rules(
        smf_sess_t *sess,
        ogs_nas_qos_rules_t *requested_qos_rules,
        uint64_t *pfcp_flags)
{
    smf_ue_t *smf_ue = NULL;
    int i, j, num_of_rule = 0;

    ogs_nas_qos_rule_t qos_rule[OGS_NAS_MAX_NUM_OF_QOS_RULE];

    ogs_assert(requested_qos_rules);
    ogs_assert(pfcp_flags);

    ogs_assert(sess);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);

    num_of_rule = ogs_nas_parse_qos_rules(qos_rule, requested_qos_rules);
    if (num_of_rule < 0) {
        ogs_error("[%s:%d] Invalid modification request",
                smf_ue->supi, sess->psi);
        return OGS_ERROR;
    }

    for (i = 0; i < num_of_rule; i++) {
        smf_pf_t *pf = NULL;
        smf_bearer_t *qos_flow =
            smf_qos_flow_find_by_qfi(sess, qos_rule[i].identifier);
        if (!qos_flow) {
            ogs_error("No Qos Flow");
            continue;
        }

        ogs_list_init(&qos_flow->pf_to_add_list);

        if (qos_rule[i].code == OGS_NAS_QOS_CODE_DELETE_EXISTING_QOS_RULE) {
            smf_pf_remove_all(qos_flow);

            *pfcp_flags |= OGS_PFCP_MODIFY_REMOVE;
            qos_flow_find_or_add(&sess->qos_flow_to_modify_list,
                                    qos_flow, to_modify_node);
        } else if (qos_rule[i].code ==
            OGS_NAS_QOS_CODE_CREATE_NEW_QOS_RULE ||
                    qos_rule[i].code ==
            OGS_NAS_QOS_CODE_MODIFY_EXISTING_QOS_RULE_AND_ADD_PACKET_FILTERS ||
                    qos_rule[i].code ==
            OGS_NAS_QOS_CODE_MODIFY_EXISTING_QOS_RULE_AND_REPLACE_ALL_PACKET_FILTERS) {

            if (qos_rule[i].code == OGS_NAS_QOS_CODE_CREATE_NEW_QOS_RULE ||
                qos_rule[i].code == OGS_NAS_QOS_CODE_MODIFY_EXISTING_QOS_RULE_AND_REPLACE_ALL_PACKET_FILTERS)
                smf_pf_remove_all(qos_flow);

            for (j = 0; j < qos_rule[i].num_of_packet_filter &&
                        j < OGS_MAX_NUM_OF_FLOW_IN_NAS; j++) {

                pf = smf_pf_add(qos_flow);
                ogs_assert(pf);

                if (reconfigure_packet_filter(pf, &qos_rule[i], j) <= 0) {
                    ogs_error("[%s:%d] Invalid packet filter",
                            smf_ue->supi, sess->psi);
                    smf_pf_remove(pf);
                    return OGS_ERROR;
                }
/*
 * Refer to lib/ipfw/ogs-ipfw.h
 * Issue #338
 *
 * <DOWNLINK/BI-DIRECTIONAL>
 * TFT : Local <UE_IP> <UE_PORT> REMOTE <P-CSCF_RTP_IP> <P-CSCF_RTP_PORT>
 * -->
 * RULE : Source <P-CSCF_RTP_IP> <P-CSCF_RTP_PORT> Destination <UE_IP> <UE_PORT>
 *
 * <UPLINK>
 * TFT : Local <UE_IP> <UE_PORT> REMOTE <P-CSCF_RTP_IP> <P-CSCF_RTP_PORT>
 * -->
 * RULE : Source <UE_IP> <UE_PORT> Destination <P-CSCF_RTP_IP> <P-CSCF_RTP_PORT>
 */
                if (pf->direction == OGS_FLOW_DOWNLINK_ONLY)
                    ogs_ipfw_rule_swap(&pf->ipfw_rule);

                if (pf->flow_description)
                    ogs_free(pf->flow_description);

/*
 * Issue #338
 *
 * <DOWNLINK/BI-DIRECTIONAL>
 * RULE : Source <P-CSCF_RTP_IP> <P-CSCF_RTP_PORT> Destination <UE_IP> <UE_PORT>
 * -->
 * GX : permit out from <P-CSCF_RTP_IP> <P-CSCF_RTP_PORT> to <UE_IP> <UE_PORT>
 * PFCP : permit out from <P-CSCF_RTP_IP> <P-CSCF_RTP_PORT> to <UE_IP> <UE_PORT>
 *
 * <UPLINK>
 * RULE : Source <UE_IP> <UE_PORT> Destination <P-CSCF_RTP_IP> <P-CSCF_RTP_PORT>
 * -->
 * GX : permit out from <P-CSCF_RTP_IP> <P-CSCF_RTP_PORT> to <UE_IP> <UE_PORT>
 * PFCP : permit out from <P-CSCF_RTP_IP> <P-CSCF_RTP_PORT> to <UE_IP> <UE_PORT>
 */
                if (pf->direction == OGS_FLOW_UPLINK_ONLY) {
                    ogs_ipfw_rule_t tmp;
                    ogs_ipfw_copy_and_swap(&tmp, &pf->ipfw_rule);
                    pf->flow_description =
                        ogs_ipfw_encode_flow_description(&tmp);
                    ogs_assert(pf->flow_description);
                } else {
                    pf->flow_description =
                        ogs_ipfw_encode_flow_description(&pf->ipfw_rule);
                    ogs_assert(pf->flow_description);
                }

                if (qos_rule[i].code ==
                        OGS_NAS_QOS_CODE_CREATE_NEW_QOS_RULE) {
                    *pfcp_flags |= OGS_PFCP_MODIFY_TFT_NEW;
                } else if (qos_rule[i].code ==
                        OGS_NAS_QOS_CODE_MODIFY_EXISTING_QOS_RULE_AND_ADD_PACKET_FILTERS) {
                    *pfcp_flags |= OGS_PFCP_MODIFY_TFT_ADD;
                } else if (qos_rule[i].code ==
                        OGS_NAS_QOS_CODE_MODIFY_EXISTING_QOS_RULE_AND_REPLACE_ALL_PACKET_FILTERS) {
                    *pfcp_flags |= OGS_PFCP_MODIFY_TFT_REPLACE;
                } else
                    ogs_assert_if_reached();

                qos_flow_find_or_add(&sess->qos_flow_to_modify_list,
                                        qos_flow, to_modify_node);

                ogs_list_add(
                        &qos_flow->pf_to_add_list, &pf->to_add_node);
            }
        } else if (qos_rule[i].code ==
            OGS_NAS_QOS_CODE_MODIFY_EXISTING_QOS_RULE_AND_DELETE_PACKET_FILTERS) {

            qos_flow->num_of_pf_to_delete = 0;
            for (j = 0; j < qos_rule[i].num_of_packet_filter &&
                        j < OGS_MAX_NUM_OF_FLOW_IN_NAS; j++) {

                pf = smf_pf_find_by_identifier(
                        qos_flow, qos_rule[i].pf[j].identifier);
                if (pf) {
                    qos_flow->pf_to_delete
                        [qos_flow->num_of_pf_to_delete++] =
                            qos_rule[i].pf[j].identifier;
                    smf_pf_remove(pf);
                }
            }

            if (ogs_list_count(&qos_flow->pf_list)) {
                *pfcp_flags |= OGS_PFCP_MODIFY_TFT_DELETE;
                qos_flow_find_or_add(&sess->qos_flow_to_modify_list,
                                        qos_flow, to_modify_node);
            } else {
                *pfcp_flags |= OGS_PFCP_MODIFY_REMOVE;
                qos_flow_find_or_add(&sess->qos_flow_to_modify_list,
                                        qos_flow, to_modify_node);
            }
        }

        if (*pfcp_flags &
                (OGS_PFCP_MODIFY_TFT_NEW|OGS_PFCP_MODIFY_TFT_ADD|
                OGS_PFCP_MODIFY_TFT_REPLACE|OGS_PFCP_MODIFY_TFT_DELETE))
            smf_bearer_tft_update(qos_flow);
    }

    return OGS_OK;
}

/*
 * Refuse a Requested QoS flow descriptions IE whose GFBR or MFBR cannot be
 * accepted, before any part of the request is applied.
 *
 * TS 24.501 V19.8.0 clause 6.4.2.4.1: "The SMF shall set the 5GSM cause IE of the PDU SESSION MODIFICATION REJECT message to indicate the reason for rejecting the PDU session modification."
 * TS 24.501 V19.8.0 clause B.1: "This 5GSM cause is used by the network if the new 5GS QoS that was indicated in the UE request cannot be accepted."
 * The N2 message that the SMF builds for the request carries these rates as a
 * Bit Rate (ngap-build.c asserts the range):
 * TS 38.413 V19.4.0 clause 9.3.1.4: "INTEGER (0..4,000,000,000,000, …)" (bit/s)
 * which is OGS_MAX_BITRATE_NGAP. A rate above it, or one that does not fit in
 * 64 bits (ogs_nas_bitrate_to_uint64() then returns 0 although the value is
 * not 0: with a step of at least 1000 bit/s, every other non-zero value gives
 * at least 1000), is not accepted: *gsm_cause is the 5GSM cause #37.
 *
 * An IE that cannot be parsed is not judged here, the handler that applies
 * the request reports it.
 */
int gsm_check_requested_qos_flow_descriptions(
        smf_sess_t *sess,
        ogs_nas_qos_flow_descriptions_t *requested_qos_flow_descriptions,
        uint8_t *gsm_cause)
{
    smf_ue_t *smf_ue = NULL;
    int i, j, num_of_description = 0;

    ogs_nas_qos_flow_description_t
        qos_flow_description[OGS_NAS_MAX_NUM_OF_QOS_FLOW_DESCRIPTION];

    ogs_assert(sess);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);
    ogs_assert(requested_qos_flow_descriptions);
    ogs_assert(gsm_cause);

    num_of_description = ogs_nas_parse_qos_flow_descriptions(
            qos_flow_description, requested_qos_flow_descriptions);

    for (i = 0; i < num_of_description; i++) {
        for (j = 0; j < qos_flow_description[i].num_of_parameter; j++) {
            ogs_nas_bitrate_t *br = &qos_flow_description[i].param[j].br;
            uint64_t rate;

            switch (qos_flow_description[i].param[j].identifier) {
            case OGS_NAX_QOS_FLOW_PARAMETER_ID_GFBR_UPLINK:
            case OGS_NAX_QOS_FLOW_PARAMETER_ID_GFBR_DOWNLINK:
            case OGS_NAX_QOS_FLOW_PARAMETER_ID_MFBR_UPLINK:
            case OGS_NAX_QOS_FLOW_PARAMETER_ID_MFBR_DOWNLINK:
                rate = ogs_nas_bitrate_to_uint64(br);
                if ((rate == 0 && br->value != 0) ||
                    rate > OGS_MAX_BITRATE_NGAP) {
                    ogs_error("[%s:%d] QFI[%d] Bit rate not accepted "
                            "[parameter:%d, unit:%d, value:%d]",
                            smf_ue->supi, sess->psi,
                            qos_flow_description[i].identifier,
                            qos_flow_description[i].param[j].identifier,
                            br->unit, br->value);
                    *gsm_cause = OGS_5GSM_CAUSE_5GS_QOS_NOT_ACCEPTED;
                    return OGS_ERROR;
                }
                break;
            default:
                break;
            }
        }
    }

    return OGS_OK;
}

int gsm_handle_pdu_session_modification_qos_flow_descriptions(
        smf_sess_t *sess,
        ogs_nas_qos_flow_descriptions_t *requested_qos_flow_descriptions,
        uint64_t *pfcp_flags)
{
    smf_ue_t *smf_ue = NULL;
    int i, j, num_of_description = 0;

    ogs_nas_qos_flow_description_t
        qos_flow_description[OGS_NAS_MAX_NUM_OF_QOS_FLOW_DESCRIPTION];

    ogs_assert(requested_qos_flow_descriptions);
    ogs_assert(pfcp_flags);

    ogs_assert(sess);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);

    num_of_description = ogs_nas_parse_qos_flow_descriptions(
            qos_flow_description, requested_qos_flow_descriptions);
    if (num_of_description < 0) {
        ogs_error("[%s:%d] Invalid modification request",
                smf_ue->supi, sess->psi);
        return OGS_ERROR;
    }

    for (i = 0; i < num_of_description; i++) {

        smf_bearer_t *qos_flow =
            smf_qos_flow_find_by_qfi(
                    sess, qos_flow_description[i].identifier);
        if (!qos_flow) {
            ogs_error("No Qos Flow");
            continue;
        }

        for (j = 0; j < qos_flow_description[i].num_of_parameter; j++) {
            switch(qos_flow_description[i].param[j].identifier) {
            case OGS_NAX_QOS_FLOW_PARAMETER_ID_5QI:
                /* Nothing */
                break;
            case OGS_NAX_QOS_FLOW_PARAMETER_ID_GFBR_UPLINK:
                qos_flow->qos.gbr.uplink = ogs_nas_bitrate_to_uint64(
                        &qos_flow_description[i].param[j].br);
                break;
            case OGS_NAX_QOS_FLOW_PARAMETER_ID_GFBR_DOWNLINK:
                qos_flow->qos.gbr.downlink = ogs_nas_bitrate_to_uint64(
                        &qos_flow_description[i].param[j].br);
                break;
            case OGS_NAX_QOS_FLOW_PARAMETER_ID_MFBR_UPLINK:
                qos_flow->qos.mbr.uplink = ogs_nas_bitrate_to_uint64(
                        &qos_flow_description[i].param[j].br);
                break;
            case OGS_NAX_QOS_FLOW_PARAMETER_ID_MFBR_DOWNLINK:
                qos_flow->qos.mbr.downlink = ogs_nas_bitrate_to_uint64(
                        &qos_flow_description[i].param[j].br);
                break;
            default:
                ogs_error("Unknown qos_flow parameter identifier [%d]",
                        qos_flow_description[i].param[j].identifier);
                return OGS_ERROR;
            }
        }

        *pfcp_flags |= OGS_PFCP_MODIFY_QOS_MODIFY;
        qos_flow_find_or_add(&sess->qos_flow_to_modify_list,
                                qos_flow, to_modify_node);

        if (*pfcp_flags & OGS_PFCP_MODIFY_QOS_MODIFY)
            smf_bearer_qos_update(qos_flow);
    }

    return OGS_OK;
}

/*
 * Requested QoS rules, Requested QoS flow descriptions: optional IEs that are syntactically incorrect are treated as not present.
 *
 * TS 24.501 V19.8.0 clause 7.7.1: "The UE shall treat all optional IEs that are syntactically incorrect in a message as not present
 * in the message." followed by "The network shall take the same approach." Both IEs are optional in the PDU SESSION MODIFICATION
 * REQUEST (table 8.3.7.1.1). The parsers (lib/nas/5gs/types.c) return the class of a failure. OGS_NAS_PARSE_ERROR_SYNTAX is an IE
 * whose value part violates the rules of TS 24.501 clauses 9.11.4.12 and 9.11.4.13 or holds a value defined as reserved (TS 24.007
 * V19.5.0 clause 11.4.2: "or if its value part violates syntactic rules given in the specification of the value part."). The text
 * does not make the other classes an error of the IE (an implementation limit, a value that is not supported, an IE without a value
 * part, octets after the last complete rule or description that are too few for its header): for them the request is rejected as
 * before, by the handlers below.
 */

/* Clears the presence of the optional QoS IEs of the request that are syntactically incorrect */
static void ignore_syntactically_incorrect_qos_ies(smf_ue_t *smf_ue, smf_sess_t *sess,
        ogs_nas_5gs_pdu_session_modification_request_t *request)
{
    if (request->presencemask & OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_QOS_RULES_PRESENT) {
        ogs_nas_qos_rule_t rules[OGS_NAS_MAX_NUM_OF_QOS_RULE];

        if (ogs_nas_parse_qos_rules(rules, &request->requested_qos_rules) == OGS_NAS_PARSE_ERROR_SYNTAX) {
            ogs_warn("[%s:%d] Requested QoS rules IE is syntactically incorrect, treated as not present "
                    "(TS 24.501 clause 7.7.1)", smf_ue->supi, sess->psi);
            request->presencemask &= ~OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_QOS_RULES_PRESENT;
        }
    }

    if (request->presencemask & OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_QOS_FLOW_DESCRIPTIONS_PRESENT) {
        ogs_nas_qos_flow_description_t descriptions[OGS_NAS_MAX_NUM_OF_QOS_FLOW_DESCRIPTION];

        if (ogs_nas_parse_qos_flow_descriptions(descriptions, &request->requested_qos_flow_descriptions) ==
                OGS_NAS_PARSE_ERROR_SYNTAX) {
            ogs_warn("[%s:%d] Requested QoS flow descriptions IE is syntactically incorrect, treated as not present "
                    "(TS 24.501 clause 7.7.1)", smf_ue->supi, sess->psi);
            request->presencemask &= ~OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_QOS_FLOW_DESCRIPTIONS_PRESENT;
        }
    }
}

/* Whether an entry before info names the MBS session mbs_sess */
static bool mbs_sess_named_before(ogs_list_t *list,
        smf_mbs_nas_session_info_t *info, smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_nas_session_info_t *before = NULL;

    ogs_list_for_each(list, before) {
        if (before == info)
            return false;
        if (before->recognized && before->mbs_sess_found &&
                smf_mbs_sess_find_by_tmgi(&before->tmgi) == mbs_sess)
            return true;
    }

    return false;
}

/* The MBS sessions may change or end while the UPF takes the QoS operations that come with the joins and the leaves: the area
 * given with a join is the one of now, and a join of an MBS session that is released meanwhile is rejected */
void gsm_mbs_joins_and_leaves_refresh(ogs_list_t *mbs_list)
{
    smf_mbs_nas_session_info_t *info = NULL;

    ogs_list_for_each(mbs_list, info) {
        smf_mbs_sess_t *mbs_sess;

        if (!info->recognized || !info->mbs_sess_found)
            continue;
        mbs_sess = smf_mbs_sess_find_by_tmgi_and_area(&info->tmgi,
                info->has_area_session_id, info->area_session_id);
        if (mbs_sess && !mbs_sess->release_triggered) {
            if (info->service_area)
                info->service_area = mbs_sess->mbs_service_area;
            smf_mbs_nas_session_info_remember_nid(info, mbs_sess->mbs_session_id.nid);
            continue;
        }
        /* a session of another MB-SMF has no MBS session here: the SMF holds the context it subscribed to (mbs-ctxcons.h) */
        if (!mbs_sess) {
            smf_mbs_ctx_cons_t *cons = smf_mbs_ctx_cons_find_by_tmgi(&info->tmgi);

            if (cons && smf_mbs_ctx_cons_is_ready(cons) && !cons->released)
                continue;
        }
        info->service_area = NULL;
        if (info->accepted && info->operation == SMF_MBS_NAS_OPERATION_JOIN)
            info->rejection_cause = SMF_MBS_NAS_CAUSE_SESSION_RELEASED;
        info->accepted = false;
    }
}

/* The joins and the leaves that the SMF accepted in a Requested MBS container, applied once the request is decided; the
 * container is freed. After a PDU SESSION MODIFICATION REJECT (\p joins false), only the leaves: TS 24.501 V19.8.0 clause
 * 6.4.2.4.1: "If the PDU SESSION MODIFICATION REQUEST message was sent with the Requested MBS container IE included and
 * the MBS operation set to "Leave MBS session", and the UE receives a PDU SESSION MODIFICATION REJECT message, then the UE
 * shall locally leave the multicast MBS session(s) corresponding to the TMGI(s) in the Requested MBS container IE of the
 * PDU SESSION MODIFICATION REQUEST message." The REJECT goes without N2 SM information, and the NG-RAN is told apart: TS 23.247
 * V19.3.0 clause 7.2.2.2: "In the N2 SM information, the MBS Session ID and the leave indication are included for informing the
 * NG-RAN to remove the UE from this MBS session" */
void gsm_mbs_joins_and_leaves_apply(smf_sess_t *sess, ogs_list_t *mbs_list, bool joins)
{
    smf_ue_t *smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    smf_mbs_nas_session_info_t *info = NULL;
    bool left = false;

    if (!mbs_list)
        return;

    ogs_list_for_each(mbs_list, info) {
        smf_mbs_sess_t *mbs_sess;

        if (!info->accepted)
            continue;
        if (info->operation == SMF_MBS_NAS_OPERATION_JOIN && !joins) {
            info->accepted = false;
            continue;
        }
        mbs_sess = smf_mbs_sess_find_by_tmgi_and_area(&info->tmgi,
                info->has_area_session_id, info->area_session_id);
        if (!mbs_sess) {
            /* a session of another MB-SMF: the SMF holds the context it subscribed to (mbs-ctxcons.h) */
            smf_mbs_ctx_cons_t *cons = smf_mbs_ctx_cons_find_by_tmgi(&info->tmgi);

            if (!cons || !smf_mbs_ctx_cons_is_ready(cons))
                continue;
            if (info->operation == SMF_MBS_NAS_OPERATION_JOIN) {
                smf_mbs_ctx_cons_add_joined_ue(cons, sess->id);
                /* as for a session of this SMF, with the areas that the MB-SMF reported.
                 * Basis: 3GPP TS 23.247 V19.3.0, clauses 7.2.4.2.1 and 7.2.4.3.2. */
                smf_mbs_aoi_joined_context(sess, cons);
                ogs_info("[%s:%d] MBS Session of another MB-SMF: joined (authorized)", smf_ue->supi, sess->psi);
            } else {
                /* the subscription ends first: the context goes with its last UE */
                smf_mbs_aoi_left(sess, &info->tmgi);
                smf_mbs_ctx_cons_remove_joined_ue(cons, sess->id);
                ogs_info("[%s:%d] MBS Session of another MB-SMF: left", smf_ue->supi, sess->psi);
            }
            continue;
        }
        smf_mbs_nas_session_info_remember_nid(info, mbs_sess->mbs_session_id.nid);
        if (info->operation == SMF_MBS_NAS_OPERATION_JOIN) {
            /* the charging of the PDU session is told of the join by smf_mbs_sess_add_joined_ue() (mbs-join.c) */
            bool already_joined = smf_mbs_sess_has_joined_ue(mbs_sess, sess->id);

            smf_mbs_sess_add_joined_ue(mbs_sess, sess->id);
            /* the SMF subscribes at the AMF to the UE moving in or out of the MBS service area(s) of the session.
             * Basis: 3GPP TS 23.247 V19.3.0, clauses 7.2.4.2.1 and 7.2.4.3.2. */
            smf_mbs_aoi_joined(sess, mbs_sess);
            if (!already_joined)
                smf_mbs_sess_join_awaits_ran(mbs_sess, sess->id);
            ogs_info("[%s:%d] MBS Session[%d]: joined (authorized)",
                    smf_ue->supi, sess->psi, mbs_sess->index);
        } else {
            /* the charging of the PDU session is told of the leave by smf_mbs_sess_remove_joined_ue() (mbs-join.c) */
            smf_mbs_sess_remove_joined_ue(mbs_sess, sess->id);
            smf_mbs_aoi_left(sess, mbs_sess->tmgi);
            left = true;
            ogs_info("[%s:%d] MBS Session[%d]: left",
                    smf_ue->supi, sess->psi, mbs_sess->index);
        }
    }

    if (left && !joins && sess->up_cnx_state != OpenAPI_up_cnx_state_DEACTIVATED) {
        smf_n1_n2_message_transfer_param_t param;

        memset(&param, 0, sizeof(param));
        param.state = SMF_NETWORK_REQUESTED_PDU_SESSION_MODIFICATION;
        param.n2smbuf = ngap_build_pdu_session_resource_modify_request_transfer_mbs(sess, mbs_list);
        ogs_assert(param.n2smbuf);
        smf_namf_comm_send_n1_n2_message_transfer(sess, NULL, &param);
    }

    smf_mbs_nas_session_info_list_free(mbs_list);
}

/* A request that has the Requested MBS container and QoS operations is answered once the UPF has taken the QoS operations, with one
 * message for both (gsm_build_pdu_session_modification_command_with_mbs()): the QoS flows dedicated for multicast of the joins and of
 * the leaves that the SMF accepted are made then, with the answer, so that a request that is refused or that the UPF refuses leaves the
 * PDU session with the flows it had. Call it before the messages are built and smf_mbs_assoc_flows_confirm() after they are sent.
 * A request that deletes a QoS rule is answered with the release of its QoS flow, whose N2 SM information has no place for them. Basis:
 * 3GPP TS 24.501 V19.9.0, clause 6.3.2.2. */
void gsm_mbs_assoc_flows_apply(smf_sess_t *sess, ogs_list_t *mbs_list)
{
    smf_mbs_nas_session_info_t *info = NULL;

    if (!mbs_list)
        return;

    ogs_list_for_each(mbs_list, info) {
        smf_mbs_sess_t *mbs_sess = NULL;

        if (!info->accepted)
            continue;
        mbs_sess = smf_mbs_sess_find_by_tmgi_and_area(&info->tmgi, info->has_area_session_id, info->area_session_id);
        if (!mbs_sess) {
            /* a session of another MB-SMF: the SMF holds the context it subscribed to (mbs-ctxcons.h) */
            smf_mbs_ctx_cons_t *cons = smf_mbs_ctx_cons_find_by_tmgi(&info->tmgi);

            if (!cons || !smf_mbs_ctx_cons_is_ready(cons))
                continue;
            if (info->operation == SMF_MBS_NAS_OPERATION_JOIN)
                smf_mbs_assoc_flows_join_cons(sess, &info->tmgi, &cons->flow_list);
            else
                smf_mbs_assoc_flows_leave(sess, &info->tmgi);
            continue;
        }
        if (info->operation == SMF_MBS_NAS_OPERATION_JOIN)
            smf_mbs_assoc_flows_join(sess, &info->tmgi, &mbs_sess->mbs_qos_flow_list);
        else
            smf_mbs_assoc_flows_leave(sess, &info->tmgi);
    }
}


/* N2 SM information (NULL: none) only goes to an NG-RAN that holds the PDU session: TS 38.413 V19.4.0 clause 8.2.3.4: "If the
 * NG-RAN node receives a PDU SESSION RESOURCE MODIFY REQUEST message containing some PDU Session ID IEs (in the PDU Session
 * Resource Modify Request List IE) that the NG-RAN node does not recognize, the NG-RAN node shall report the corresponding
 * invalid PDU sessions as failed in the PDU SESSION RESOURCE MODIFY RESPONSE message with an appropriate cause value." */
void gsm_send_pdu_session_modification_command(smf_sess_t *sess, ogs_sbi_stream_t *stream, ogs_pkbuf_t *n1smbuf,
        ogs_pkbuf_t *n2smbuf, ogs_list_t *mbs_list)
{
    ogs_assert(sess);
    ogs_assert(stream);
    ogs_assert(n1smbuf);

    if (n2smbuf && sess->up_cnx_state == OpenAPI_up_cnx_state_DEACTIVATED) {
        ogs_pkbuf_free(n2smbuf);
        n2smbuf = NULL;
    }
    if (n2smbuf)
        sess->pti_awaiting_ran = sess->pti;
    smf_sbi_send_sm_context_updated_data_n1_n2_message(sess, stream, n1smbuf,
            n2smbuf ? OpenAPI_n2_sm_info_type_PDU_RES_MOD_REQ : OpenAPI_n2_sm_info_type_NULL, n2smbuf);

    /* the UE and the NG-RAN node have the QoS flows dedicated for multicast that the messages give, and have lost those they take */
    smf_mbs_assoc_flows_confirm(sess);

    gsm_mbs_joins_and_leaves_apply(sess, mbs_list, true);

    /* no N2 SM information went: the NG-RAN has no answer to give for these joins */
    if (!n2smbuf)
        smf_mbs_joins_answered_by_ran(sess->id, true);
}

int gsm_handle_pdu_session_modification_request(
        smf_sess_t *sess, ogs_sbi_stream_t *stream,
        ogs_nas_5gs_pdu_session_modification_request_t *
            pdu_session_modification_request)
{
    int rv;
    uint64_t pfcp_flags = 0;

    ogs_nas_qos_rules_t *requested_qos_rules =
        &pdu_session_modification_request->requested_qos_rules;
    ogs_nas_qos_flow_descriptions_t *requested_qos_flow_descriptions =
        &pdu_session_modification_request->requested_qos_flow_descriptions;

    smf_ue_t *smf_ue = NULL;
    ogs_pkbuf_t *n1smbuf = NULL;

    /* Requested MBS container (TS 24.501 cl.9.11.4.30) state, kept at
     * function scope (not scoped to the presence-check block below) because
     * the MBS-only response branch further down needs it to still be alive
     * after the recognized-entries loop that follows -- see that branch's
     * own comment for why. `has_mbs_container` records whether the presence
     * bit was set at all, since the ogs_list_t itself is only meaningfully
     * initialized in that case. */
    bool has_mbs_container = false;
    ogs_list_t mbs_nas_session_info_list;
    /* the request has a Requested MBS container and no QoS rules or QoS flow descriptions: it is answered with the MBS decisions only */
    bool mbs_only;
    /* the Requested MBS container, NULL without one */
    ogs_list_t *mbs_list = NULL;
    /* MBS sessions the PDU session has joined, and those it joins */
    unsigned int num_joined = 0;

    ogs_assert(sess);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);
    ogs_assert(stream);
    ogs_assert(pdu_session_modification_request);

    ogs_list_init(&sess->qos_flow_to_modify_list);

    ignore_syntactically_incorrect_qos_ies(smf_ue, sess, pdu_session_modification_request);

    /* after the IEs that are not correct are taken as not present */
    mbs_only = (pdu_session_modification_request->presencemask &
            OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_MBS_CONTAINER_PRESENT) &&
        !(pdu_session_modification_request->presencemask &
            OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_QOS_RULES_PRESENT) &&
        !(pdu_session_modification_request->presencemask &
            OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_QOS_FLOW_DESCRIPTIONS_PRESENT);

    if (pdu_session_modification_request->presencemask &
        OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_5GSM_CAUSE_PRESENT) {
        /* Nothing to do */
    }

    if (pdu_session_modification_request->presencemask &
        OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_MBS_CONTAINER_PRESENT) {
        smf_mbs_nas_session_info_t *mbs_nas_session_info = NULL;
        int num_of_mbs_nas_session_info;

        has_mbs_container = true;

        num_of_mbs_nas_session_info = smf_mbs_nas_parse_requested_mbs_container(
                &pdu_session_modification_request->requested_mbs_container,
                &mbs_nas_session_info_list);

        ogs_info("[%s:%d] Requested MBS container: %d multicast MBS "
                "session information entries",
                smf_ue->supi, sess->psi, num_of_mbs_nas_session_info);

        /* [Implementation-defined] Jaime (UPV): At most twice
         * maxnoofMBSSessions entries (TS 38.413 clause 9.3.1.212), the joins
         * and the leaves of the MBS sessions of one PDU session, so that the
         * Received MBS information of each fits in the PDU SESSION MODIFICATION
         * COMMAND. */
        if (num_of_mbs_nas_session_info > 2 * NGAP_maxnoofMBSSessions) {
            ogs_warn("[%s:%d] Requested MBS container: more than %d entries",
                    smf_ue->supi, sess->psi, 2 * NGAP_maxnoofMBSSessions);
            smf_mbs_nas_session_info_list_free(&mbs_nas_session_info_list);

            n1smbuf = gsm_build_pdu_session_modification_reject(
                    sess, OGS_5GSM_CAUSE_INSUFFICIENT_RESOURCES);
            ogs_assert(n1smbuf);

            smf_sbi_send_sm_context_update_error_n1_n2_message(
                    stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                    n1smbuf, OpenAPI_n2_sm_info_type_NULL, NULL);

            return OGS_OK;
        }

        num_joined = smf_mbs_num_sessions_joined_by(sess->id) +
                smf_mbs_ctx_cons_num_joined_by(sess->id);

        ogs_list_for_each(&mbs_nas_session_info_list, mbs_nas_session_info) {
            if (mbs_nas_session_info->has_ssm) {
                smf_mbs_sess_t *by_ssm =
                    smf_mbs_sess_find_by_ssm(&mbs_nas_session_info->ssm);

                /* [Implementation-defined] Jaime (UPV): The Received MBS
                 * information names its session by a TMGI, so an SSM of no MBS
                 * session gets none. */
                if (by_ssm && by_ssm->tmgi)
                    smf_mbs_nas_session_info_set_tmgi(
                            mbs_nas_session_info, by_ssm->tmgi);
                else
                    ogs_warn("[%s:%d] Requested MBS container: SSM of no MBS "
                            "session, no Received MBS information for it",
                            smf_ue->supi, sess->psi);
            }
            if (mbs_nas_session_info->recognized) {
                smf_mbs_sess_t *mbs_sess;
                char *mcc = ogs_plmn_id_mcc_string(
                        &mbs_nas_session_info->tmgi.plmn_id);
                char *mnc = ogs_plmn_id_mnc_string(
                        &mbs_nas_session_info->tmgi.plmn_id);

                ogs_info("[%s:%d] Requested MBS container: TMGI "
                        "[MBS Service ID:%s,MCC:%s,MNC:%s] operation [%s]",
                        smf_ue->supi, sess->psi,
                        mbs_nas_session_info->tmgi.mbs_service_id, mcc, mnc,
                        mbs_nas_session_info->operation ==
                                SMF_MBS_NAS_OPERATION_JOIN ? "Join" : "Leave");

                ogs_free(mcc);
                ogs_free(mnc);

                if (!smf_mbs_sess_find_by_tmgi(&mbs_nas_session_info->tmgi) &&
                        smf_mbs_ctx_cons_is_ready(smf_mbs_ctx_cons_find_by_tmgi(&mbs_nas_session_info->tmgi))) {
                    /* The session is one of another MB-SMF: the SMF holds the context it subscribed to (mbs-ctxcons.h),
                     * and the join is authorized with what that MB-SMF reported (the Any UE indication). Basis: 3GPP
                     * TS 23.247 V19.3.0, clause 7.2.1.3. */
                    smf_mbs_ctx_cons_t *cons = smf_mbs_ctx_cons_find_by_tmgi(&mbs_nas_session_info->tmgi);

                    mbs_nas_session_info->mbs_sess_found = true;
                    if (mbs_nas_session_info->operation == SMF_MBS_NAS_OPERATION_JOIN) {
                        bool authorized = smf_ue_mbs_join_authorized(smf_ue, &mbs_nas_session_info->tmgi, NULL,
                                cons->has_any_ue_ind && cons->any_ue_ind);
                        bool joined = smf_mbs_ctx_cons_has_joined_ue(cons, sess->id);
                        /* a UE outside the area(s) that the MB-SMF reported is refused, as for a session of this SMF.
                         * Basis: 3GPP TS 23.247 V19.3.0, clauses 7.2.4.2.1 and 7.2.4.3.2. */
                        smf_mbs_cons_place_e place = smf_mbs_cons_locate_ue(cons, &sess->nr_tai, &sess->nr_cgi,
                                &mbs_nas_session_info->has_area_session_id, &mbs_nas_session_info->area_session_id,
                                &mbs_nas_session_info->service_area_copy);

                        if (place == SMF_MBS_CONS_PLACE_OUTSIDE) {
                            mbs_nas_session_info->rejection_cause = SMF_MBS_NAS_CAUSE_OUTSIDE_LOCAL_AREA;
                            mbs_nas_session_info->service_area = mbs_nas_session_info->service_area_copy;
                            ogs_warn("[%s:%d] MBS Session of another MB-SMF: join REJECTED, the UE is outside of its MBS service area(s)",
                                    smf_ue->supi, sess->psi);
                        } else if (authorized && !joined && num_joined >= NGAP_maxnoofMBSSessions) {
                            mbs_nas_session_info->rejection_cause = SMF_MBS_NAS_CAUSE_INSUFFICIENT_RESOURCES;
                            ogs_warn("[%s:%d] MBS Session of another MB-SMF: join REJECTED, the PDU session has joined %d MBS "
                                    "sessions", smf_ue->supi, sess->psi, NGAP_maxnoofMBSSessions);
                        } else if (authorized && !joined && smf_mbs_timer_early_join_rejected(cons->start_time,
                                    &mbs_nas_session_info->has_back_off, &mbs_nas_session_info->back_off)) {
                            /* it starts later than the operator's limit: the UE is told, with the back-off timer if there is one */
                            mbs_nas_session_info->rejection_cause = SMF_MBS_NAS_CAUSE_NOT_STARTED;
                            mbs_nas_session_info->service_area = mbs_nas_session_info->service_area_copy;
                            ogs_warn("[%s:%d] MBS Session of another MB-SMF: join REJECTED, the session starts at %s",
                                    smf_ue->supi, sess->psi, cons->start_time);
                        } else if (authorized) {
                            if (!joined)
                                num_joined++;
                            mbs_nas_session_info->accepted = true;
                            mbs_nas_session_info->service_area = mbs_nas_session_info->service_area_copy;
                            if (mbs_only)
                                smf_mbs_assoc_flows_join_cons(sess, &mbs_nas_session_info->tmgi, &cons->flow_list);
                        } else {
                            mbs_nas_session_info->rejection_cause = SMF_MBS_NAS_CAUSE_NOT_AUTHORIZED;
                            ogs_warn("[%s:%d] MBS Session of another MB-SMF: join REJECTED, not authorized",
                                    smf_ue->supi, sess->psi);
                        }
                    } else {
                        mbs_nas_session_info->accepted = smf_mbs_ctx_cons_has_joined_ue(cons, sess->id);
                        if (mbs_nas_session_info->accepted && mbs_only)
                            smf_mbs_assoc_flows_leave(sess, &mbs_nas_session_info->tmgi);
                    }
                    continue;
                }
                mbs_sess = smf_mbs_sess_find_by_tmgi(
                        &mbs_nas_session_info->tmgi);
                /* [Implementation-defined] Jaime (UPV): Only a multicast MBS
                 * session is joined or left (TS 24.501 clause 9.11.4.30):
                 * another one is answered as one the SMF holds no context for. */
                if (mbs_sess && ogs_strcasecmp(
                            mbs_sess->service_type, "MULTICAST")) {
                    ogs_warn("[%s:%d] Requested MBS container: MBS "
                            "Session[%d] is not multicast",
                            smf_ue->supi, sess->psi, mbs_sess->index);
                    mbs_sess = NULL;
                }
                /* [Implementation-defined] Jaime (UPV): An MBS session named
                 * again in the container is answered for its first entry only. */
                if (mbs_sess && mbs_sess_named_before(
                            &mbs_nas_session_info_list,
                            mbs_nas_session_info, mbs_sess)) {
                    ogs_warn("[%s:%d] Requested MBS container: MBS "
                            "Session[%d] named again, entry skipped",
                            smf_ue->supi, sess->psi, mbs_sess->index);
                    mbs_nas_session_info->recognized = false;
                    continue;
                }
                if (mbs_sess) {
                    /* Recorded so a downstream NGAP-transfer builder
                     * (ngap_build_pdu_session_resource_modify_request_
                     * transfer(), src/smf/ngap-build.c) can tell a
                     * successfully-correlated entry apart from one this SMF
                     * merely parsed but holds no MBS Session Context for --
                     * see mbs_sess_found's own doc comment, mbs-nas.h. */
                    mbs_nas_session_info->mbs_sess_found = true;
                }
                /* TS 23.247 V19.3.0 clause 7.2.4.2.1: "The SMF check
                 * whether the UE is inside MBS service areas of the location
                 * dependent MBS session by comparing the User Location
                 * Information of the UE provided by the AMF with the MBS
                 * service areas received from the NRF." A join takes the
                 * part of the TMGI that covers the UE, a leave the part the
                 * PDU session joined. */
                /* [Implementation-defined] Jaime (UPV): The location is checked
                 * before the authorization. */
                if (mbs_sess && mbs_sess->location_dependent) {
                    smf_mbs_sess_t *part =
                        mbs_nas_session_info->operation ==
                                SMF_MBS_NAS_OPERATION_JOIN ?
                        smf_mbs_sess_find_by_tmgi_and_location(
                                &mbs_nas_session_info->tmgi,
                                &sess->nr_tai, &sess->nr_cgi) :
                        smf_mbs_sess_find_joined_by_tmgi(
                                &mbs_nas_session_info->tmgi, sess->id);

                    if (part) {
                        mbs_sess = part;
                        mbs_nas_session_info->has_area_session_id = true;
                        mbs_nas_session_info->area_session_id =
                            part->area_session_id;
                    } else if (mbs_nas_session_info->operation ==
                            SMF_MBS_NAS_OPERATION_JOIN) {
                        /* "If the UE is out of all MBS service area of the
                         * location dependent MBS session, the SMF reject the
                         * multicast session join request." */
                        mbs_nas_session_info->rejection_cause =
                            SMF_MBS_NAS_CAUSE_OUTSIDE_LOCAL_AREA;
                        ogs_warn("[%s:%d] MBS Session[%d]: join REJECTED, the "
                                "UE is outside of all its MBS service areas",
                                smf_ue->supi, sess->psi, mbs_sess->index);
                        continue;
                    }
                }
                /* A UE outside the MBS service area of a local multicast MBS session is refused, and the reject names the area.
                 * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.4.3.2. */
                if (mbs_sess && mbs_nas_session_info->operation == SMF_MBS_NAS_OPERATION_JOIN &&
                        smf_mbs_sess_is_local(mbs_sess) &&
                        !smf_mbs_sess_covers_location(mbs_sess, &sess->nr_tai, &sess->nr_cgi)) {
                    mbs_nas_session_info->rejection_cause = SMF_MBS_NAS_CAUSE_OUTSIDE_LOCAL_AREA;
                    mbs_nas_session_info->service_area = mbs_sess->mbs_service_area;
                    ogs_warn("[%s:%d] MBS Session[%d]: join REJECTED, the UE is outside of its MBS service area",
                            smf_ue->supi, sess->psi, mbs_sess->index);
                    continue;
                }
                if (!mbs_sess) {
                    /* TS 23.247 V18.8.0 cl.7.2.1.3 step 2's own "[Conditional]"
                     * MB-SMF-discovery path is not implemented by this SMF
                     * (out of this item's scope, see the plan document) --
                     * this SMF only recognises a join/leave for an MBS
                     * Session Context it already holds. A real, spec-legal
                     * outcome (the MBS Session may not exist yet in this
                     * 5GC, or was never created here), not a fault. */
                    ogs_warn("[%s:%d] Requested MBS container: no MBS "
                            "Session Context found for this TMGI in this "
                            "SMF, ignoring entry",
                            smf_ue->supi, sess->psi);
                } else if (mbs_nas_session_info->operation ==
                        SMF_MBS_NAS_OPERATION_JOIN) {
                    /* TS 23.247 V18.8.0 cl.7.2.1.3 step 4's own
                     * authorization check -- see
                     * smf_ue_mbs_join_authorized()'s own comment (mbs-
                     * join.h) for the verbatim citation, what it checks,
                     * and this slice's own recorded scope (the proactive
                     * UDM fetch only, no on-demand retry). */
                    bool authorized = smf_ue_mbs_join_authorized(smf_ue,
                                &mbs_nas_session_info->tmgi, mbs_sess->ssm,
                                mbs_sess->any_ue_ind);
                    bool joined =
                        smf_mbs_sess_has_joined_ue(mbs_sess, sess->id);

                    if (authorized && !joined &&
                            num_joined >= NGAP_maxnoofMBSSessions) {
                        /* [Implementation-defined] Jaime (UPV): A PDU session
                         * joins up to maxnoofMBSSessions MBS sessions
                         * (TS 38.413 clause 9.3.1.212); a join beyond is
                         * rejected with "Insufficient resources". */
                        mbs_nas_session_info->rejection_cause =
                            SMF_MBS_NAS_CAUSE_INSUFFICIENT_RESOURCES;
                        ogs_warn("[%s:%d] MBS Session[%d]: join REJECTED, the "
                                "PDU session has joined %d MBS sessions",
                                smf_ue->supi, sess->psi, mbs_sess->index,
                                NGAP_maxnoofMBSSessions);
                    } else if (authorized && !joined && smf_mbs_timer_early_join_rejected(mbs_sess->start_time,
                                &mbs_nas_session_info->has_back_off, &mbs_nas_session_info->back_off)) {
                        /* The session starts later than the operator's limit: the UE is told so, with the MBS service area (it knows
                         * where to join once the session has started) and the back-off timer if there is one. The UE that is not
                         * authorized is not told the area. Basis: 3GPP TS 24.501 V19.9.0, clause 6.3.2.2. */
                        mbs_nas_session_info->rejection_cause = SMF_MBS_NAS_CAUSE_NOT_STARTED;
                        if (!mbs_sess->location_dependent)
                            mbs_nas_session_info->service_area = mbs_sess->mbs_service_area;
                        ogs_warn("[%s:%d] MBS Session[%d]: join REJECTED, the session starts at %s",
                                smf_ue->supi, sess->psi, mbs_sess->index, mbs_sess->start_time);
                    } else if (authorized) {
                        if (!joined)
                            num_joined++;
                        mbs_nas_session_info->accepted = true;
                        /* with a QoS flow dedicated for multicast for each of its QoS flows. Basis: 3GPP TS 24.501 V19.9.0, clause 6.3.2.2. */
                        if (mbs_only)
                            smf_mbs_assoc_flows_join(sess, &mbs_nas_session_info->tmgi, &mbs_sess->mbs_qos_flow_list);
                        /* TS 24.501 V19.8.0 clause 6.3.2.2: "For an
                         * multicast MBS session that has multiple MBS service
                         * areas, the MBS service areas are indicated to the UE
                         * using MBS service announcement as described in 3GPP
                         * TS 23.247 [53], which is out of scope of this
                         * specification." */
                        if (!mbs_sess->location_dependent)
                            mbs_nas_session_info->service_area =
                                mbs_sess->mbs_service_area;
                    } else {
                        /* Do not add this UE as joined: its entry of the
                         * Received MBS container says so, with the cause.
                         * Basis: 3GPP TS 24.501 V19.9.0, clause 6.3.2.2. */
                        mbs_nas_session_info->rejection_cause =
                            SMF_MBS_NAS_CAUSE_NOT_AUTHORIZED;
                        ogs_warn("[%s:%d] MBS Session[%d]: join REJECTED, "
                                "not authorized (TS 23.247 cl.7.2.1.3 step "
                                "4)",
                                smf_ue->supi, sess->psi, mbs_sess->index);
                    }
                } else { /* SMF_MBS_NAS_OPERATION_LEAVE */
                    /* NG-RAN releases only a session the PDU session joined */
                    mbs_nas_session_info->accepted =
                        smf_mbs_sess_has_joined_ue(mbs_sess, sess->id);
                    /* its QoS flows dedicated for multicast go. Basis: 3GPP TS 24.501 V19.9.0, clause 6.3.2.2. */
                    if (mbs_nas_session_info->accepted && mbs_only)
                        smf_mbs_assoc_flows_leave(sess, &mbs_nas_session_info->tmgi);
                }
            } else {
                ogs_warn("[%s:%d] Requested MBS container: skipped an "
                        "unrecognized/unsupported multicast MBS session "
                        "information entry (see mbs-nas.c logs above for why)",
                        smf_ue->supi, sess->psi);
            }
        }

        /* mbs_nas_session_info_list is applied and freed by
         * gsm_mbs_joins_and_leaves_apply() once the request is decided --
         * not here, since the response branches below still read it. */
    }

    /* The joins and the leaves of the Requested MBS container are applied
     * once the request is decided: a rejected join leaves the UE as it was
     * (TS 23.247 V19.3.0 clause 7.2.1.3 step 4). */
    if (has_mbs_container)
        mbs_list = &mbs_nas_session_info_list;

    /*
     * A rate that cannot be accepted is refused before any part of the
     * request is applied; the PDU session stays.
     */
    if (pdu_session_modification_request->presencemask &
        OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_QOS_FLOW_DESCRIPTIONS_PRESENT) {
        uint8_t gsm_cause = OGS_5GSM_CAUSE_INVALID_MANDATORY_INFORMATION;

        rv = gsm_check_requested_qos_flow_descriptions(
                sess, requested_qos_flow_descriptions, &gsm_cause);
        if (rv != OGS_OK) {
            ogs_warn("[%s:%d] Requested QoS flow descriptions not accepted",
                    smf_ue->supi, sess->psi);
            gsm_mbs_joins_and_leaves_apply(sess, mbs_list, false);
            n1smbuf = gsm_build_pdu_session_modification_reject(
                    sess, gsm_cause);
            ogs_assert(n1smbuf);

            smf_sbi_send_sm_context_update_error_n1_n2_message(
                    stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                    n1smbuf, OpenAPI_n2_sm_info_type_NULL, NULL);

            return OGS_OK;
        }
    }

    if (has_mbs_container && mbs_only) {
        /* MBS-only request: the Requested MBS container was present and
         * carried no QoS rules/flow descriptions at all. The existing
         * QoS/PFCP path below requires exactly one qos_flow_to_modify_list
         * entry (its own `!= 1` guard further down) and would wrongly reject
         * this as a malformed request, since no QoS flow was ever modified --
         * this branch exists to avoid that, and to send a real N2 SM info
         * transfer carrying the MBS Session Setup or Modify Request List IE
         * back to the AMF on this same already-open SM context transaction
         * (TS 23.247 V18.8.0 cl.7.2.1.3 step 5; not re-quoted here -- see
         * MULTICAST-IMPLEMENTATION-PLAN-2026-08-24.md's own item-10 entry
         * for the verbatim citation this was scoped against).
         *
         * NOT covered here (S12, a separate later item): a Requested MBS
         * container combined with QoS rules/flow descriptions in the same
         * message. That case falls through to the existing QoS/PFCP path
         * unchanged below -- the MBS join/leave state above is still
         * tracked, but no MBS content is relayed to the gNB for it in this
         * pass.
         *
         * The answer is a PDU SESSION MODIFICATION COMMAND with the Received
         * MBS container, in which each entry has its decision: a join that
         * is refused has the decision "MBS join is rejected" and its cause,
         * and the N2 SM information goes with it only when an entry is
         * for the NG-RAN node.
         * Basis: 3GPP TS 24.501 V19.9.0, clause 6.3.2.2. */
        ogs_pkbuf_t *n2smbuf = NULL;

        n1smbuf = gsm_build_pdu_session_modification_command_mbs(
                sess, &mbs_nas_session_info_list);
        ogs_assert(n1smbuf);

        /* A join that is rejected has no N2 SM information. Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.1.3. */
        if (smf_mbs_nas_names_session_to_ngran(&mbs_nas_session_info_list)) {
            n2smbuf = ngap_build_pdu_session_resource_modify_request_transfer_mbs_qos(
                    sess, &mbs_nas_session_info_list);
            ogs_assert(n2smbuf);
        }
        gsm_send_pdu_session_modification_command(sess, stream, n1smbuf, n2smbuf, mbs_list);

        return OGS_OK;
    }

    if (pdu_session_modification_request->presencemask &
        OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_QOS_RULES_PRESENT) {
        rv = gsm_handle_pdu_session_modification_qos_rules(
                sess, requested_qos_rules, &pfcp_flags);
        if (rv != OGS_OK) {
            ogs_error("gsm_handle_pdu_session_modification_qos_rules() failed");
            goto cleanup;
        }
    }

    if (pdu_session_modification_request->presencemask &
        OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_QOS_FLOW_DESCRIPTIONS_PRESENT) {
        rv = gsm_handle_pdu_session_modification_qos_flow_descriptions(
                sess, requested_qos_flow_descriptions, &pfcp_flags);
        if (rv != OGS_OK) {
            ogs_error("gsm_handle_pdu_session_modification_"
                    "qos_flow_descriptions() failed");
            goto cleanup;
        }
    }

    if (ogs_list_count(&sess->qos_flow_to_modify_list) != 1) {
        /*
         * The request names a QoS flow that does
         * not exist (any more, the PCF may have released it): reject the
         * request, the PDU session stays.
         */
        ogs_warn("[%s:%d] Invalid modification request [modify:%d]",
                smf_ue->supi, sess->psi,
                ogs_list_count(&sess->qos_flow_to_modify_list));
        gsm_mbs_joins_and_leaves_apply(sess, mbs_list, false);
        n1smbuf = gsm_build_pdu_session_modification_reject(sess,
            OGS_5GSM_CAUSE_SEMANTIC_ERROR_IN_THE_QOS_OPERATION);
        ogs_assert(n1smbuf);

        smf_sbi_send_sm_context_update_error_n1_n2_message(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                n1smbuf, OpenAPI_n2_sm_info_type_NULL, NULL);

        return OGS_OK;
    }

    if (pfcp_flags & OGS_PFCP_MODIFY_REMOVE) {
        ogs_assert((pfcp_flags &
                    (OGS_PFCP_MODIFY_TFT_NEW|OGS_PFCP_MODIFY_TFT_ADD|
                    OGS_PFCP_MODIFY_TFT_REPLACE|OGS_PFCP_MODIFY_TFT_DELETE|
                    OGS_PFCP_MODIFY_QOS_MODIFY)) == 0);

    } else if (pfcp_flags &
                (OGS_PFCP_MODIFY_TFT_NEW|OGS_PFCP_MODIFY_TFT_ADD|
                OGS_PFCP_MODIFY_TFT_REPLACE|OGS_PFCP_MODIFY_TFT_DELETE|
                OGS_PFCP_MODIFY_QOS_MODIFY)) {

        ogs_assert((pfcp_flags & OGS_PFCP_MODIFY_REMOVE) == 0);

    } else {
        ogs_fatal("Unknown PFCP-Flags : [0x%llx]", (long long)pfcp_flags);
        ogs_assert_if_reached();
    }

    /* The joins and the leaves are answered, and applied, with the QoS
     * operations once the UPF takes them (TS 24.501 V19.8.0 clause 6.3.2.2) */
    smf_mbs_nas_session_info_list_free(&sess->mbs_request_list);
    if (mbs_list)
        ogs_list_copy(&sess->mbs_request_list, mbs_list);

    ogs_assert(OGS_OK ==
            smf_5gc_pfcp_send_qos_flow_list_modification_request(
                sess, stream,
                OGS_PFCP_MODIFY_UE_REQUESTED|pfcp_flags, 0));

    return OGS_OK;

cleanup:
    gsm_mbs_joins_and_leaves_apply(sess, mbs_list, false);
    n1smbuf = gsm_build_pdu_session_modification_reject(sess,
        OGS_5GSM_CAUSE_INVALID_MANDATORY_INFORMATION);
    ogs_assert(n1smbuf);

    smf_sbi_send_sm_context_update_error_n1_n2_message(
            stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
            n1smbuf, OpenAPI_n2_sm_info_type_NULL, NULL);

    /* The REJECT leaves the PDU session as it is: an error return would
     * clear it without a PDU SESSION RELEASE COMMAND (TS 24.501 6.3.3.2) */
    return OGS_OK;
}
