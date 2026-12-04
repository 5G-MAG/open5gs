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
#include "sbi-path.h"
#include "pfcp-path.h"
#include "ngap-build.h"
#include "mbs-nas.h"
#include "mbs-join.h"

#include "ipfw/ipfw2.h"

#undef OGS_LOG_DOMAIN
#define OGS_LOG_DOMAIN __gsm_log_domain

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
 * REQUEST (table 8.3.7.1.1). TS 24.007 V19.5.0 clause 11.4.2: "An IE is defined to be syntactically incorrect in a message if it
 * contains at least one value defined as "reserved", or if its value part violates syntactic rules given in the specification of
 * the value part."
 *
 * ogs_nas_parse_qos_rules() and ogs_nas_parse_qos_flow_descriptions() (lib/nas/5gs/types.c) return 0 for every failure alike: for
 * an IE that is syntactically incorrect, and for one that only exceeds a limit of this implementation (more than OGS_NAS_MAX_NUM_OF_
 * QOS_RULE rules, more than OGS_NAS_MAX_NUM_OF_QOS_FLOW_DESCRIPTION descriptions or OGS_NAS_MAX_NUM_OF_QOS_FLOW_PARAMETER
 * parameters, more than OGS_NAS_MAX_NUM_OF_PACKET_FILTER_COMPONENT components), or that holds a value it does not support (an
 * assigned packet filter component type it has no case for, an unknown parameter identifier, a bit rate unit it does not accept).
 * The text does not make these an error of the IE: TS 24.007 V19.5.0 clause 11.4.2: "A message is defined to have semantically
 * incorrect contents if it contains information which, possibly dependant on the state of the receiver, is in contradiction to the
 * resources of the receiver and/or to the procedural part." The functions below decide the first class only, from the rules of the
 * value part (TS 24.501 V19.8.0 clauses 9.11.4.13 and 9.11.4.12): a length field of the value part that the contents do not fit, a
 * value that the table defines as reserved, a field that the table says shall or shall not be included. They are asked only after
 * the parser failed: what the parser accepts is not changed, and what they do not decide is handled as before.
 *
 * Not decided here, handled as before: an IE of length 0, and octets after the last complete rule or description that are too few
 * to hold its header (TS 24.007 V19.5.0 clause 11.4.2: "extra bits shall be ignored" for a length indicator greater than possible).
 */
#define QOS_IE_SYNTAX_ERROR(reason) do { *why = (reason); return true; } while (0)

/* Length of the value field that follows the packet filter component type identifier (TS 24.501 V19.8.0 table 9.11.4.13.1): -1 for a
 * value that the table does not assign (all other values are reserved), -2 where the length is not fixed */
static int qos_pf_component_value_length(uint8_t type)
{
    switch (type) {
    case 0x01: return 0;                            /* match-all */
    case 0x10: case 0x11: return 8;                 /* IPv4 remote, local address and mask */
    case 0x21: case 0x23: return 17;                /* IPv6 remote, local address and prefix length */
    case 0x30: return 1;                            /* protocol identifier, next header */
    case 0x40: case 0x50: return 2;                 /* single local, remote port */
    case 0x41: case 0x51: return 4;                 /* local, remote port range */
    case 0x60: return 4;                            /* security parameter index */
    case 0x70: return 2;                            /* type of service, traffic class and mask */
    case 0x80: return 3;                            /* flow label */
    case 0x81: case 0x82: return 6;                 /* destination, source MAC address */
    case 0x83: case 0x84: return 2;                 /* 802.1Q C-TAG, S-TAG VID */
    case 0x85: case 0x86: case 0x8A: case 0x8B: return 1;   /* 802.1Q C-TAG, S-TAG PCP/DEI, extended */
    case 0x87: return 2;                            /* ethertype */
    case 0x88: case 0x89: return 12;                /* destination, source MAC address range */
    case 0x91: return -2;                           /* (S)RTP multiplexed media identification information */
    default: return -1;
    }
}

static bool qos_rules_ie_is_syntactically_incorrect(const uint8_t *buffer, uint16_t length, const char **why)
{
    uint32_t size = 0;

    while (size < length) {
        const uint8_t *p;
        uint32_t rest, rule_length;
        uint8_t code, num_of_pf;
        int i;

        /* the identifier and the length of a QoS rule (figure 9.11.4.13.2) do not fit: not decided */
        if (length - size < 3)
            return false;
        rule_length = ((uint32_t)buffer[size + 1] << 8) | buffer[size + 2];
        size += 3;
        if (rule_length == 0)
            QOS_IE_SYNTAX_ERROR("the length of a QoS rule is 0, the rule has no octet 7");
        if (rule_length > length - size)
            QOS_IE_SYNTAX_ERROR("a QoS rule is longer than the IE");

        p = buffer + size;
        size += rule_length;
        code = p[0] >> 5;
        num_of_pf = p[0] & 0x0f;
        p++;
        rest = rule_length - 1;

        if (code == 0 || code == 7)
            QOS_IE_SYNTAX_ERROR("reserved rule operation code");
        if ((code == OGS_NAS_QOS_CODE_DELETE_EXISTING_QOS_RULE ||
             code == OGS_NAS_QOS_CODE_MODIFY_EXISTING_QOS_RULE_WITHOUT_MODIFYING_PACKET_FILTERS) && num_of_pf != 0)
            QOS_IE_SYNTAX_ERROR("a number of packet filters other than 0 for an operation that has none");

        if (code == OGS_NAS_QOS_CODE_MODIFY_EXISTING_QOS_RULE_AND_DELETE_PACKET_FILTERS) {
            /* the packet filter list is the packet filter identifiers, one octet each */
            if (num_of_pf > rest)
                QOS_IE_SYNTAX_ERROR("the packet filter identifiers do not fit in the QoS rule");
            p += num_of_pf;
            rest -= num_of_pf;
        } else {
            for (i = 0; i < num_of_pf; i++) {
                uint32_t remaining;
                uint8_t contents_length;
                const uint8_t *c;

                if (rest < 2)
                    QOS_IE_SYNTAX_ERROR("a packet filter does not fit in the QoS rule");
                contents_length = p[1];
                if (contents_length == 0)
                    QOS_IE_SYNTAX_ERROR("a packet filter has no packet filter component");
                if ((uint32_t)contents_length + 2 > rest)
                    QOS_IE_SYNTAX_ERROR("the contents of a packet filter do not fit in the QoS rule");

                c = p + 2;
                remaining = contents_length;
                while (remaining) {
                    int value_length = qos_pf_component_value_length(c[0]);

                    if (value_length == -1)
                        QOS_IE_SYNTAX_ERROR("a packet filter component type identifier that is reserved");
                    if (value_length == -2)
                        break;
                    if (remaining < 1 + (uint32_t)value_length)
                        QOS_IE_SYNTAX_ERROR("the value of a packet filter component does not fit in the packet filter contents");
                    c += 1 + value_length;
                    remaining -= 1 + value_length;
                }
                p += 2 + contents_length;
                rest -= 2 + contents_length;
            }
        }

        /* what follows the packet filter list is the QoS rule precedence (octet m+1) and the QFI (octet m+2) */
        if (code == OGS_NAS_QOS_CODE_DELETE_EXISTING_QOS_RULE) {
            if (rest != 0)
                QOS_IE_SYNTAX_ERROR("a delete operation with the precedence or the QFI included, or with a length that is too large");
        } else {
            if (rest > 2)
                QOS_IE_SYNTAX_ERROR("the length of a QoS rule exceeds its contents");
            if (code == OGS_NAS_QOS_CODE_CREATE_NEW_QOS_RULE && rest != 2)
                QOS_IE_SYNTAX_ERROR("a create operation without the precedence and the QFI");
        }
    }
    return false;
}

static bool qos_flow_descriptions_ie_is_syntactically_incorrect(const uint8_t *buffer, uint16_t length, const char **why)
{
    uint32_t size = 0;

    while (size < length) {
        uint8_t num_of_parameter;
        int j;

        /* the header of a QoS flow description (figure 9.11.4.12.2) does not fit: not decided */
        if (length - size < 3)
            return false;
        num_of_parameter = buffer[size + 2] & 0x3f;
        size += 3;

        for (j = 0; j < num_of_parameter; j++) {
            uint8_t identifier, contents_length;
            int expected;

            if (length - size < 2)
                QOS_IE_SYNTAX_ERROR("a parameter does not fit in the IE");
            identifier = buffer[size];
            contents_length = buffer[size + 1];
            size += 2;
            if (contents_length > length - size)
                QOS_IE_SYNTAX_ERROR("the contents of a parameter do not fit in the IE");

            switch (identifier) {
            case 0x01: expected = 1; break;                         /* 5QI */
            case 0x02: case 0x03: case 0x04: case 0x05: expected = 3; break;    /* GFBR, MFBR: unit and value */
            case 0x06: expected = 2; break;                         /* averaging window */
            case 0x07: expected = 1; break;                         /* EPS bearer identity */
            default: expected = -1; break;                          /* not supported: discarded, not an error of the IE */
            }
            if (expected >= 0 && contents_length != expected)
                QOS_IE_SYNTAX_ERROR("the length of the contents of a parameter is not the one that the parameter defines");
            size += contents_length;
        }
    }
    return false;
}

#undef QOS_IE_SYNTAX_ERROR

/* Clears the presence of the optional QoS IEs of the request that the parser rejected and that are syntactically incorrect */
static void ignore_syntactically_incorrect_qos_ies(smf_ue_t *smf_ue, smf_sess_t *sess,
        ogs_nas_5gs_pdu_session_modification_request_t *request)
{
    const char *why = NULL;

    if ((request->presencemask & OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_QOS_RULES_PRESENT) &&
            request->requested_qos_rules.buffer) {
        ogs_nas_qos_rule_t rules[OGS_NAS_MAX_NUM_OF_QOS_RULE];

        if (ogs_nas_parse_qos_rules(rules, &request->requested_qos_rules) < 0 &&
                qos_rules_ie_is_syntactically_incorrect(request->requested_qos_rules.buffer,
                    request->requested_qos_rules.length, &why)) {
            ogs_warn("[%s:%d] Requested QoS rules IE is syntactically incorrect (%s), treated as not present "
                    "(TS 24.501 clause 7.7.1)", smf_ue->supi, sess->psi, why);
            request->presencemask &= ~OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_QOS_RULES_PRESENT;
        }
    }

    if ((request->presencemask & OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_QOS_FLOW_DESCRIPTIONS_PRESENT) &&
            request->requested_qos_flow_descriptions.buffer) {
        ogs_nas_qos_flow_description_t descriptions[OGS_NAS_MAX_NUM_OF_QOS_FLOW_DESCRIPTION];

        if (ogs_nas_parse_qos_flow_descriptions(descriptions, &request->requested_qos_flow_descriptions) < 0 &&
                qos_flow_descriptions_ie_is_syntactically_incorrect(request->requested_qos_flow_descriptions.buffer,
                    request->requested_qos_flow_descriptions.length, &why)) {
            ogs_warn("[%s:%d] Requested QoS flow descriptions IE is syntactically incorrect (%s), treated as not present "
                    "(TS 24.501 clause 7.7.1)", smf_ue->supi, sess->psi, why);
            request->presencemask &= ~OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_QOS_FLOW_DESCRIPTIONS_PRESENT;
        }
    }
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

    /* Set when any recognized, correlated JOIN entry in this same Requested
     * MBS container fails TS 23.247 V18.8.0 cl.7.2.1.3 step 4's own
     * authorization check (smf_ue_mbs_join_authorized(), mbs-join.h) --
     * consulted by the MBS-only response branch below to decide whether to
     * reject the whole PDU Session Modification Request. See that branch's
     * own comment for why a whole-message reject was chosen over a
     * per-entry silent drop. */
    bool any_join_unauthorized = false;

    ogs_assert(sess);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);
    ogs_assert(stream);
    ogs_assert(pdu_session_modification_request);

    ogs_list_init(&sess->qos_flow_to_modify_list);

    ignore_syntactically_incorrect_qos_ies(smf_ue, sess, pdu_session_modification_request);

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

        ogs_list_for_each(&mbs_nas_session_info_list, mbs_nas_session_info) {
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

                mbs_sess = smf_mbs_sess_find_by_tmgi(
                        &mbs_nas_session_info->tmgi);
                if (mbs_sess) {
                    /* Recorded so a downstream NGAP-transfer builder
                     * (ngap_build_pdu_session_resource_modify_request_
                     * transfer(), src/smf/ngap-build.c) can tell a
                     * successfully-correlated entry apart from one this SMF
                     * merely parsed but holds no MBS Session Context for --
                     * see mbs_sess_found's own doc comment, mbs-nas.h. */
                    mbs_nas_session_info->mbs_sess_found = true;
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
                    if (smf_ue_mbs_join_authorized(smf_ue,
                                &mbs_nas_session_info->tmgi,
                                mbs_sess->any_ue_ind)) {
                        smf_mbs_sess_add_joined_ue(mbs_sess, sess->id);
                        ogs_info("[%s:%d] MBS Session[%d]: joined "
                                "(authorized)",
                                smf_ue->supi, sess->psi, mbs_sess->index);
                    } else {
                        /* Do not add this UE as joined. Whether the whole
                         * PDU Session Modification Request is rejected (not
                         * just this one entry) is decided at the MBS-only
                         * response branch below -- see its own comment. */
                        any_join_unauthorized = true;
                        ogs_warn("[%s:%d] MBS Session[%d]: join REJECTED, "
                                "not authorized (TS 23.247 cl.7.2.1.3 step "
                                "4)",
                                smf_ue->supi, sess->psi, mbs_sess->index);
                    }
                } else { /* SMF_MBS_NAS_OPERATION_LEAVE */
                    smf_mbs_sess_remove_joined_ue(mbs_sess, sess->id);
                    ogs_info("[%s:%d] MBS Session[%d]: left",
                            smf_ue->supi, sess->psi, mbs_sess->index);
                }
            } else {
                ogs_warn("[%s:%d] Requested MBS container: skipped an "
                        "unrecognized/unsupported multicast MBS session "
                        "information entry (see mbs-nas.c logs above for why)",
                        smf_ue->supi, sess->psi);
            }
        }

        /* mbs_nas_session_info_list is freed below, once it is known whether
         * the MBS-only response branch needs it first -- not here, since
         * that branch (immediately following this block) still reads it. */
    }

    if (has_mbs_container &&
        !(pdu_session_modification_request->presencemask &
            OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_QOS_RULES_PRESENT) &&
        !(pdu_session_modification_request->presencemask &
            OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_QOS_FLOW_DESCRIPTIONS_PRESENT)) {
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
         * TS 23.247 cl.7.2.1.3 step 4 describes rejecting a single MBS
         * Session ID's own join, via a PDU Session Modification Reject --
         * a whole-transaction response, not a per-entry one. The primary
         * text does not explicitly say what happens when one NAS message
         * carries several session IDs and only one fails authorization.
         * Design choice made here, not derived from a clause: if ANY
         * recognized, correlated JOIN entry in this message is
         * unauthorized, this whole PDU Session Modification Request is
         * rejected -- no entry in it is accepted, even one that
         * individually authorized successfully -- rather than silently
         * dropping just the unauthorized entry and accepting the rest.
         * This matches the existing structure immediately below, which
         * already builds exactly one response for the whole message (a
         * single N1/N2 pair), and avoids inventing a partial-accept shape
         * this branch did not have before. A per-entry silent drop is
         * equally defensible and was not chosen only because the existing
         * code has no notion of "accept some entries, drop others" to
         * extend. */
        ogs_pkbuf_t *n2smbuf;

        if (any_join_unauthorized) {
            n1smbuf = gsm_build_pdu_session_modification_reject(sess,
                OGS_5GSM_CAUSE_USER_AUTHENTICATION_OR_AUTHORIZATION_FAILED);
            ogs_assert(n1smbuf);

            smf_mbs_nas_session_info_list_free(&mbs_nas_session_info_list);

            /* TS 29.502's own SmContextUpdateError does not carry a 5GSM-
             * cause-specific status code table this SMF's reading found;
             * OGS_SBI_HTTP_STATUS_FORBIDDEN is used here (403), not the
             * existing cleanup: label's 400 BAD_REQUEST (that one is for
             * structurally invalid NAS content, a different failure kind)
             * -- matching this same SMF's own existing convention for a
             * subscription-based denial: smf_nudm_sdm_handle_get()'s own
             * DNN-not-allowed rejection (src/smf/nudm-handler.c) also uses
             * 403, not 400. */
            smf_sbi_send_sm_context_update_error_n1_n2_message(
                    stream, OGS_SBI_HTTP_STATUS_FORBIDDEN,
                    n1smbuf, OpenAPI_n2_sm_info_type_NULL, NULL);

            /* The request is answered and the PDU session is left as it is.
             * Any other return value makes the state machine (SMF_EVT_5GSM_
             * MESSAGE in gsm-sm.c) enter smf_gsm_state_exception, which
             * clears the PDU session without a PDU SESSION RELEASE COMMAND,
             * so that the UE (which keeps its PDU session after a PDU
             * SESSION MODIFICATION REJECT) and the SMF no longer agree.
             * The other refusal of a request in this function (below, no
             * QoS flow of the request exists) returns OGS_OK for the same
             * reason. No clause of TS 24.501 V19.8.0, TS 23.247 V18.8.0 or
             * TS 23.502 V19.9.0 says what a refused join does to the PDU
             * session: labelled choice, not a clause. */
            return OGS_OK;
        }

        n1smbuf = gsm_build_pdu_session_modification_command_mbs(
                sess, &mbs_nas_session_info_list);
        ogs_assert(n1smbuf);

        n2smbuf = ngap_build_pdu_session_resource_modify_request_transfer(
                sess, false, &mbs_nas_session_info_list);
        ogs_assert(n2smbuf);

        smf_sbi_send_sm_context_updated_data_n1_n2_message(
                sess, stream, n1smbuf,
                OpenAPI_n2_sm_info_type_PDU_RES_MOD_REQ, n2smbuf);

        smf_mbs_nas_session_info_list_free(&mbs_nas_session_info_list);

        return OGS_OK;
    }

    if (has_mbs_container)
        smf_mbs_nas_session_info_list_free(&mbs_nas_session_info_list);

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

    ogs_assert(OGS_OK ==
            smf_5gc_pfcp_send_qos_flow_list_modification_request(
                sess, stream,
                OGS_PFCP_MODIFY_UE_REQUESTED|pfcp_flags, 0));

    return OGS_OK;

cleanup:
    n1smbuf = gsm_build_pdu_session_modification_reject(sess,
        OGS_5GSM_CAUSE_INVALID_MANDATORY_INFORMATION);
    ogs_assert(n1smbuf);

    smf_sbi_send_sm_context_update_error_n1_n2_message(
            stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
            n1smbuf, OpenAPI_n2_sm_info_type_NULL, NULL);

    return OGS_ERROR;
}
