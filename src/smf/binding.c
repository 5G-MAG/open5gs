/*
 * Copyright (C) 2019 by Sukchan Lee <acetcom@gmail.com>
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

#include "binding.h"
#include "s5c-build.h"
#include "pfcp-path.h"
#include "gtp-path.h"
#include "sbi-path.h"

#include "ipfw/ipfw2.h"

static void gtp_bearer_timeout(ogs_gtp_xact_t *xact, void *data)
{
    smf_bearer_t *bearer = NULL;
    ogs_pool_id_t bearer_id = OGS_INVALID_POOL_ID;
    smf_sess_t *sess = NULL;
    smf_ue_t *smf_ue = NULL;
    uint8_t type = 0;

    ogs_assert(xact);
    type = xact->seq[0].type;

    ogs_assert(data);
    bearer_id = OGS_POINTER_TO_UINT(data);
    ogs_assert(bearer_id >= OGS_MIN_POOL_ID && bearer_id <= OGS_MAX_POOL_ID);

    bearer = smf_bearer_find_by_id(bearer_id);
    if (!bearer) {
        ogs_warn("Bearer has already been removed [%d]", type);
        return;
    }

    sess = smf_sess_find_by_id(bearer->sess_id);
    ogs_assert(sess);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);

    switch (type) {
    case OGS_GTP2_CREATE_BEARER_REQUEST_TYPE:
        ogs_error("[%s] No Create Bearer Response", smf_ue->imsi_bcd);
        ogs_assert(OGS_OK ==
            smf_epc_pfcp_send_one_bearer_modification_request(
                bearer, OGS_INVALID_POOL_ID, OGS_PFCP_MODIFY_REMOVE,
                OGS_NAS_PROCEDURE_TRANSACTION_IDENTITY_UNASSIGNED,
                OGS_GTP2_CAUSE_UNDEFINED_VALUE));
        break;
    case OGS_GTP2_UPDATE_BEARER_REQUEST_TYPE:
        ogs_error("[%s] No Update Bearer Response", smf_ue->imsi_bcd);
        break;
    default:
        ogs_error("GTP Timeout : IMSI[%s] Message-Type[%d]",
                smf_ue->imsi_bcd, type);
        break;
    }
}

/*
 * Issue #338
 *
 * <DOWNLINK/BI-DIRECTIONAL>
 * RULE : Source <P-CSCF_RTP_IP> <P-CSCF_RTP_PORT> Destination <UE_IP> <UE_PORT>
 * TFT : Local <UE_IP> <UE_PORT> REMOTE <P-CSCF_RTP_IP> <P-CSCF_RTP_PORT>
 *
 * <UPLINK>
 * RULE : Source <UE_IP> <UE_PORT> Destination <P-CSCF_RTP_IP> <P-CSCF_RTP_PORT>
 * TFT : Local <UE_IP> <UE_PORT> REMOTE <P-CSCF_RTP_IP> <P-CSCF_RTP_PORT>
 */
static void encode_traffic_flow_template(
        ogs_gtp2_tft_t *tft, smf_bearer_t *bearer, uint8_t tft_operation_code)
{
    int i;
    smf_pf_t *pf = NULL;

    ogs_assert(tft);
    ogs_assert(bearer);

    memset(tft, 0, sizeof(*tft));
    tft->code = tft_operation_code;

    i = 0;
    if (tft_operation_code != OGS_GTP2_TFT_CODE_DELETE_EXISTING_TFT &&
        tft_operation_code != OGS_GTP2_TFT_CODE_NO_TFT_OPERATION) {
        ogs_list_for_each_entry(&bearer->pf_to_add_list, pf, to_add_node) {
            ogs_assert(i < OGS_MAX_NUM_OF_FLOW_IN_GTP);
            tft->pf[i].identifier = pf->identifier - 1;

            /* Deletion of packet filters
             * from existing requires only the identifier */
            if (tft_operation_code !=
                OGS_GTP2_TFT_CODE_DELETE_PACKET_FILTERS_FROM_EXISTING) {

                tft->pf[i].direction = pf->direction;
                tft->pf[i].precedence = pf->precedence - 1;

                ogs_pf_content_from_ipfw_rule(
                        pf->direction, &tft->pf[i].content, &pf->ipfw_rule,
                        ogs_global_conf()->parameter.
                        no_ipv4v6_local_addr_in_packet_filter);
            }

            i++;
        }
    }
    tft->num_of_packet_filter = i;
}

void smf_bearer_binding(smf_sess_t *sess)
{
    int rv;
    int i, j;

    ogs_assert(sess);

    for (i = 0; i < sess->policy.num_of_pcc_rule; i++) {
        smf_bearer_t *bearer = NULL;
        ogs_pcc_rule_t *pcc_rule = &sess->policy.pcc_rule[i];

        ogs_assert(pcc_rule);
        if (pcc_rule->name == NULL) {
            ogs_error("No PCC Rule Name");
            continue;
        }

        if (pcc_rule->type == OGS_PCC_RULE_TYPE_INSTALL) {
            bool bearer_created = false;
            bool qos_presence = false;

            bearer = smf_bearer_find_by_pcc_rule_name(sess, pcc_rule->name);
            if (!bearer) {
                ogs_pfcp_pdr_t *dl_pdr = NULL, *ul_pdr = NULL;

                if (pcc_rule->num_of_flow == 0) {
                    /* TFT is mandatory in
                     * activate dedicated EPS bearer context request */
                    ogs_error("No flow in PCC Rule");
                    continue;
                }

                if (ogs_list_count(&sess->bearer_list) >=
                        OGS_MAX_NUM_OF_BEARER) {
                    ogs_error("Bearer Overflow[%d]",
                            ogs_list_count(&sess->bearer_list));
                    continue;
                }

                bearer = smf_bearer_add(sess);
                ogs_assert(bearer);

                dl_pdr = bearer->dl_pdr;
                ogs_assert(dl_pdr);
                ul_pdr = bearer->ul_pdr;
                ogs_assert(ul_pdr);

                /* Precedence is set to the order in which it was created */
                dl_pdr->precedence = dl_pdr->id;
                ul_pdr->precedence = ul_pdr->id;

                ogs_assert(sess->pfcp_node);
                if (sess->pfcp_node->up_function_features.ftup) {

           /* TS 129 244 V16.5.0 8.2.3
            *
            * At least one of the V4 and V6 flags shall be set to "1",
            * and both may be set to "1" for both scenarios:
            *
            * - when the CP function is providing F-TEID, i.e.
            *   both IPv4 address field and IPv6 address field may be present;
            *   or
            * - when the UP function is requested to allocate the F-TEID,
            *   i.e. when CHOOSE bit is set to "1",
            *   and the IPv4 address and IPv6 address fields are not present.
            */

                    ul_pdr->f_teid.ipv4 = 1;
                    ul_pdr->f_teid.ipv6 = 1;
                    ul_pdr->f_teid.ch = 1;
                    ul_pdr->f_teid_len = 1;
                } else {
                    ogs_assert(sess->pfcp_node->addr_list);
                    if (sess->pfcp_node->addr_list->ogs_sa_family ==
                            AF_INET)
                        ogs_assert(OGS_OK ==
                            ogs_copyaddrinfo(&bearer->pgw_s5u_addr,
                                sess->pfcp_node->addr_list));
                    else if (sess->pfcp_node->addr_list->ogs_sa_family ==
                            AF_INET6)
                        ogs_assert(OGS_OK ==
                            ogs_copyaddrinfo(&bearer->pgw_s5u_addr6,
                                sess->pfcp_node->addr_list));
                    else
                        ogs_assert_if_reached();

                    bearer->pgw_s5u_teid = ul_pdr->teid;

                    ogs_assert(OGS_OK ==
                        ogs_pfcp_sockaddr_to_f_teid(
                            bearer->pgw_s5u_addr, bearer->pgw_s5u_addr6,
                            &ul_pdr->f_teid, &ul_pdr->f_teid_len));
                    ul_pdr->f_teid.teid = bearer->pgw_s5u_teid;
                }

                bearer->pcc_rule.name = ogs_strdup(pcc_rule->name);
                ogs_assert(bearer->pcc_rule.name);

                memcpy(&bearer->qos, &pcc_rule->qos, sizeof(ogs_qos_t));

                bearer_created = true;

            } else {
                ogs_assert(strcmp(bearer->pcc_rule.name, pcc_rule->name) == 0);

                if ((pcc_rule->qos.mbr.downlink &&
                    bearer->qos.mbr.downlink != pcc_rule->qos.mbr.downlink) ||
                    (pcc_rule->qos.mbr.uplink &&
                     bearer->qos.mbr.uplink != pcc_rule->qos.mbr.uplink) ||
                    (pcc_rule->qos.gbr.downlink &&
                    bearer->qos.gbr.downlink != pcc_rule->qos.gbr.downlink) ||
                    (pcc_rule->qos.gbr.uplink &&
                    bearer->qos.gbr.uplink != pcc_rule->qos.gbr.uplink)) {
                    /* Update QoS parameter */
                    memcpy(&bearer->qos, &pcc_rule->qos, sizeof(ogs_qos_t));

                    /* Update Bearer Request encodes updated QoS parameter */
                    qos_presence = true;
                }
            }

        /*
         * We only use the method of adding a flow to an existing tft.
         *
         * EPC: OGS_GTP2_TFT_CODE_ADD_PACKET_FILTERS_TO_EXISTING_TFT
         * 5GC: OGS_NAS_QOS_CODE_MODIFY_EXISTING_QOS_RULE_AND_ADD_PACKET_FILTERS
         */
            ogs_list_init(&bearer->pf_to_add_list);

            for (j = 0; j < pcc_rule->num_of_flow; j++) {
                smf_pf_t *pf = NULL;
                ogs_flow_t *flow = &pcc_rule->flow[j];

                if (!flow) {
                    ogs_error("No Flow");
                    return;
                }
                if (!flow->description) {
                    ogs_error("No Flow-Description");
                    return;
                }

                /*
                 * To add a flow to an existing tft.
                 * duplicated flows are not added
                 */
                if (smf_pf_find_by_flow(
                    bearer, flow->direction, flow->description) != NULL) {
                    continue;
                }

                /*
                 * To add a flow to an existing tft.
                 *
                 * Only new flows are added to the PF list.
                 * Then, in the PF list, there are all flows
                 * from the beginning to the present.
                 */
                pf = smf_pf_add(bearer);
                if (!pf) {
                    ogs_error("Overflow: PacketFilter in Bearer");
                    break;
                }

                pf->direction = flow->direction;
                pf->flow_description = ogs_strdup(flow->description);
                ogs_assert(pf->flow_description);
                smf_pf_set_mpx(pf, pcc_rule->mpx[j].dl, pcc_rule->mpx[j].ul);

                rv = ogs_ipfw_compile_rule(
                        &pf->ipfw_rule, pf->flow_description);
/*
 * Refer to lib/ipfw/ogs-ipfw.h
 * Issue #338
 *
 * <DOWNLINK/BI-DIRECTIONAL>
 * GX : permit out from <P-CSCF_RTP_IP> <P-CSCF_RTP_PORT> to <UE_IP> <UE_PORT>
 * -->
 * RULE : Source <P-CSCF_RTP_IP> <P-CSCF_RTP_PORT> Destination <UE_IP> <UE_PORT>
 *
 * <UPLINK>
 * GX : permit out from <P-CSCF_RTP_IP> <P-CSCF_RTP_PORT> to <UE_IP> <UE_PORT>
 * -->
 * RULE : Source <UE_IP> <UE_PORT> Destination <P-CSCF_RTP_IP> <P-CSCF_RTP_PORT>
 */
                if (flow->direction == OGS_FLOW_UPLINK_ONLY)
                    ogs_ipfw_rule_swap(&pf->ipfw_rule);

                if (rv != OGS_OK) {
                    ogs_error("Invalid Flow-Description[%s]",
                            pf->flow_description);
                    smf_pf_remove(pf);
                    break;
                }

                /*
                 * To add a flow to an existing tft.
                 *
                 * 'pf_to_add_list' now has the added flow.
                 */
                ogs_list_add(&bearer->pf_to_add_list, &pf->to_add_node);
            }

            if (bearer_created == false &&
                qos_presence == false &&
                ogs_list_count(&bearer->pf_to_add_list) == 0) {
                ogs_warn("No need to send 'Update Bearer Request'");
                ogs_warn("bearer_created:%d, qos_presence:%d, rule_count:%d",
                    bearer_created, qos_presence,
                    ogs_list_count(&bearer->pf_to_add_list));
                continue;
            }

            if (bearer_created == true) {

                smf_bearer_tft_update(bearer);
                smf_bearer_qos_update(bearer);

                ogs_assert(OGS_OK ==
                    smf_epc_pfcp_send_one_bearer_modification_request(
                        bearer, OGS_INVALID_POOL_ID, OGS_PFCP_MODIFY_CREATE,
                        OGS_NAS_PROCEDURE_TRANSACTION_IDENTITY_UNASSIGNED,
                        OGS_GTP2_CAUSE_UNDEFINED_VALUE));
            } else {
                uint64_t pfcp_flags = OGS_PFCP_MODIFY_NETWORK_REQUESTED;

                if (ogs_list_count(&bearer->pf_to_add_list) > 0) {
                    pfcp_flags |= OGS_PFCP_MODIFY_EPC_TFT_UPDATE;
                    smf_bearer_tft_update(bearer);
                }
                if (qos_presence == true) {
                    pfcp_flags |= OGS_PFCP_MODIFY_EPC_QOS_UPDATE;
                    smf_bearer_qos_update(bearer);
                }
                ogs_assert(OGS_OK ==
                    smf_epc_pfcp_send_one_bearer_modification_request(
                        bearer, OGS_INVALID_POOL_ID, pfcp_flags,
                        OGS_NAS_PROCEDURE_TRANSACTION_IDENTITY_UNASSIGNED,
                        OGS_GTP2_CAUSE_UNDEFINED_VALUE));
            }

        } else if (pcc_rule->type == OGS_PCC_RULE_TYPE_REMOVE) {
            bearer = smf_bearer_find_by_pcc_rule_name(sess, pcc_rule->name);

            if (!bearer) {
                ogs_warn("No need to send 'Delete Bearer Request'");
                ogs_warn("  - Bearer[Name:%s] has already been removed.",
                        pcc_rule->name);
                continue;
            }

            /*
             * TS23.214
             * 6.3.1.7 Procedures with modification of bearer
             * p50
             * 2.  ...
             * For "PGW/MME initiated bearer deactivation procedure",
             * PGW-C shall indicate PGW-U to stop counting and stop
             * forwarding downlink packets for the affected bearer(s).
             */
            ogs_assert(OGS_OK ==
                smf_epc_pfcp_send_one_bearer_modification_request(
                    bearer, OGS_INVALID_POOL_ID,
                    OGS_PFCP_MODIFY_DL_ONLY|OGS_PFCP_MODIFY_DEACTIVATE,
                    OGS_NAS_PROCEDURE_TRANSACTION_IDENTITY_UNASSIGNED,
                    OGS_GTP2_CAUSE_UNDEFINED_VALUE));
        } else {
            ogs_error("Invalid Type[%d]", pcc_rule->type);
        }
    }
}

int smf_gtp2_send_create_bearer_request(smf_bearer_t *bearer)
{
    int rv;

    smf_sess_t *sess = NULL;
    ogs_gtp_xact_t *xact = NULL;

    ogs_gtp2_header_t h;
    ogs_pkbuf_t *pkbuf = NULL;
    ogs_gtp2_tft_t tft;

    ogs_assert(bearer);
    sess = smf_sess_find_by_id(bearer->sess_id);
    ogs_assert(sess);

    h.type = OGS_GTP2_CREATE_BEARER_REQUEST_TYPE;
    h.teid = sess->sgw_s5c_teid;

    memset(&tft, 0, sizeof tft);
    encode_traffic_flow_template(
            &tft, bearer, OGS_GTP2_TFT_CODE_CREATE_NEW_TFT);

    pkbuf = smf_s5c_build_create_bearer_request(h.type, bearer, &tft);
    if (!pkbuf) {
        ogs_error("smf_s5c_build_create_bearer_request() failed");
        return OGS_ERROR;
    }

    xact = ogs_gtp_xact_local_create(
            sess->gnode, &h, pkbuf, gtp_bearer_timeout,
            OGS_UINT_TO_POINTER(bearer->id));
    if (!xact) {
        ogs_error("ogs_gtp_xact_local_create() failed");
        return OGS_ERROR;
    }
    xact->local_teid = sess->smf_n4_teid;

    rv = ogs_gtp_xact_commit(xact);
    ogs_expect(rv == OGS_OK);

    return rv;
}

int smf_gtp2_send_update_bearer_request(smf_bearer_t *bearer)
{
    int rv;

    smf_sess_t *sess = NULL;
    ogs_gtp_xact_t *xact = NULL;

    ogs_gtp2_header_t h;
    ogs_pkbuf_t *pkbuf = NULL;
    ogs_gtp2_tft_t tft;

    ogs_assert(bearer);
    sess = smf_sess_find_by_id(bearer->sess_id);
    ogs_assert(sess);

    memset(&h, 0, sizeof(ogs_gtp2_header_t));
    h.type = OGS_GTP2_UPDATE_BEARER_REQUEST_TYPE;
    h.teid = sess->sgw_s5c_teid;

    memset(&tft, 0, sizeof tft);
    if (ogs_list_count(&bearer->pf_to_add_list) > 0) {
        encode_traffic_flow_template(&tft, bearer,
            OGS_GTP2_TFT_CODE_ADD_PACKET_FILTERS_TO_EXISTING_TFT);
    }

    pkbuf = smf_s5c_build_update_bearer_request(
                        h.type, bearer,
                        OGS_NAS_PROCEDURE_TRANSACTION_IDENTITY_UNASSIGNED,
                        (ogs_list_count(&bearer->pf_to_add_list) > 0) ?
                            &tft : NULL, true);
    if (!pkbuf) {
        ogs_error("smf_s5c_build_update_bearer_request() failed");
        return OGS_ERROR;
    }

    xact = ogs_gtp_xact_local_create(
            sess->gnode, &h, pkbuf, gtp_bearer_timeout,
            OGS_UINT_TO_POINTER(bearer->id));
    if (!xact) {
        ogs_error("ogs_gtp_xact_local_create() failed");
        return OGS_ERROR;
    }
    xact->local_teid = sess->smf_n4_teid;
    xact->update_flags |= OGS_GTP_MODIFY_QOS_UPDATE;
    if (ogs_list_count(&bearer->pf_to_add_list) > 0)
        xact->update_flags |= OGS_GTP_MODIFY_TFT_UPDATE;

    rv = ogs_gtp_xact_commit(xact);
    ogs_expect(rv == OGS_OK);

    return rv;
}

/*
 * The gate of a QoS flow (TS 29.512 clause 5.6.2.10 flowStatus; the QER gate status, TS 29.244 clause 8.2.7): a flow that is
 * enabled in one direction only has the other direction closed, a disabled flow has both closed.
 */
static void qos_flow_gate_update(smf_bearer_t *qos_flow, int flow_status)
{
    ogs_assert(qos_flow);
    if (!qos_flow->qer) return;

    qos_flow->qer->gate_status.uplink = OGS_PFCP_GATE_OPEN;
    qos_flow->qer->gate_status.downlink = OGS_PFCP_GATE_OPEN;
    switch (flow_status) {
    case OGS_DIAM_RX_FLOW_STATUS_ENABLED_UPLINK:
        qos_flow->qer->gate_status.downlink = OGS_PFCP_GATE_CLOSE;
        break;
    case OGS_DIAM_RX_FLOW_STATUS_ENABLED_DOWNLINK:
        qos_flow->qer->gate_status.uplink = OGS_PFCP_GATE_CLOSE;
        break;
    case OGS_DIAM_RX_FLOW_STATUS_DISABLED:
        qos_flow->qer->gate_status.uplink = OGS_PFCP_GATE_CLOSE;
        qos_flow->qer->gate_status.downlink = OGS_PFCP_GATE_CLOSE;
        break;
    default:
        break;
    }
}

/*
 * The QoS monitoring of the flow follows the rule: a rule with QoS monitoring data has it created (or changed when it differs) at the
 * UPF as a Session Reporting Rule, a rule that comes without it ends it.
 */
/*
 * TS 29.512 V19.7.0 clause 4.2.6.2.21: a rule with l4sInd enables ECN marking for L4S of its QoS flow. The UP function that has the
 * feature does the marking (TS 29.244 V19.6.0 QER Indications EML4S) and the NG-RAN is asked to report the congestion information.
 * Returns true when the flow has to be told (PFCP QER and NGAP).
 */
/*
 * TS 29.244 V19.6.0 clause 5.38.3: the DL PDR of a QoS flow may carry the Protocol Description of the traffic (the protoDescDl of the PCC rule)
 * that the UP function uses to identify PDU Sets. Returns true if what the PDR carries changed.
 */
static bool qos_flow_protocol_description_update(smf_bearer_t *qos_flow, ogs_pcc_rule_t *pcc_rule)
{
    ogs_pfcp_pdr_t *dl_pdr = qos_flow->dl_pdr;
    typeof(dl_pdr->protocol_description) desc;
    OpenAPI_protocol_description_t *proto = NULL;
    cJSON *json = NULL;

    ogs_assert(dl_pdr);
    memset(&desc, 0, sizeof(desc));
    if (pcc_rule->proto_desc_dl[0] && (json = cJSON_Parse(pcc_rule->proto_desc_dl))) {
        proto = OpenAPI_protocol_description_parseFromJSON(json);
        cJSON_Delete(json);
    }
    if (proto) {
        OpenAPI_lnode_t *node = NULL;

        desc.presence = true;
        desc.transport_protocol = proto->transport_proto;
        if (proto->rtp_header_ext_info && proto->rtp_header_ext_info->is_rtp_header_ext_id &&
                proto->rtp_header_ext_info->rtp_header_ext_id >= 1 && proto->rtp_header_ext_info->rtp_header_ext_id <= 255) {
            desc.rtp_he_type = proto->rtp_header_ext_info->rtp_header_ext_type;
            desc.rtp_he_id = proto->rtp_header_ext_info->rtp_header_ext_id;
        }
        if (proto->rtp_payload_info_list && proto->rtp_payload_info_list->count) {
            OpenAPI_rtp_payload_info_t *info = proto->rtp_payload_info_list->first->data;

            desc.payload_format = info->rtp_payload_format;
            /* more payload types than the IE list holds: none is sent, and the UP function parses all the RTP packets (table 7.5.2.2-7, NOTE 1) */
            if (info->rtp_payload_type_list && info->rtp_payload_type_list->count <= OGS_PFCP_MAX_RTP_PAYLOAD_TYPE) {
                OpenAPI_list_for_each(info->rtp_payload_type_list, node) {
                    double pt = *(double *)node->data;

                    if (pt >= 0 && pt <= 127)
                        desc.payload_type[desc.num_of_payload_type++] = (uint8_t)pt;
                }
            } else if (info->rtp_payload_type_list)
                ogs_warn("[%s] %ld RTP payload types: the Protocol Description lists none", pcc_rule->id, (long)info->rtp_payload_type_list->count);
        }
        /* the RTP Payload Type IE shall be present when the RTP Payload Format is (table 7.5.2.2-9) */
        if (!desc.num_of_payload_type)
            desc.payload_format = 0;
        OpenAPI_protocol_description_free(proto);
    }
    if (!memcmp(&dl_pdr->protocol_description, &desc, sizeof(desc)))
        return false;
    memcpy(&dl_pdr->protocol_description, &desc, sizeof(desc));
    return true;
}

static bool qos_flow_l4s_update(smf_sess_t *sess, smf_bearer_t *qos_flow, ogs_pcc_rule_t *pcc_rule)
{
    int ind = OGS_PCC_RULE_L4S_NONE;
    bool upf = false, on;

    if (!qos_flow->qer)
        return false;
    if (sess->pfcp_node && sess->pfcp_node->up_function_features.eml4s) {
        ind = pcc_rule->l4s_ind;
        upf = true;
    }
    /* an NG-RAN node that reports the congestion information as not active leaves nothing to mark for (TS 29.244 V19.6.0 clause 5.38.1) */
    on = upf && ind != OGS_PCC_RULE_L4S_NONE && qos_flow->l4s.ran_status != 2;
    if (qos_flow->l4s.ind == ind && qos_flow->qer->ecn_marking_l4s == on)
        return false;

    qos_flow->l4s.stop = (ind == OGS_PCC_RULE_L4S_NONE && qos_flow->l4s.ind != OGS_PCC_RULE_L4S_NONE);
    qos_flow->l4s.ind = ind;
    qos_flow->qer->ecn_marking_l4s = on;
    if (ind == OGS_PCC_RULE_L4S_NONE)
        qos_flow->l4s.ran_status = 0;
    return true;
}

/*
 * TS 29.512 V19.7.0 clauses 4.2.6.10.6 and 4.2.6.10.9: the datBurstSizeInd and timetoNextBurstInd of the Traffic Control Data of a rule make the
 * SMF request the UP function to detect and send the Data Burst Size and the Time to Next Burst (TS 29.244 V19.6.0 clause 5.38.5, QER Indications
 * DBSMI and TNBMI). Only a UP function that indicates the DYNTR feature is asked. Returns true when the QER has to be told.
 */
static bool qos_flow_burst_marking_update(smf_sess_t *sess, smf_bearer_t *qos_flow, ogs_pcc_rule_t *pcc_rule)
{
    bool upf = sess->pfcp_node && sess->pfcp_node->up_function_features.dyntr;
    bool dbs = upf && pcc_rule->dat_burst_size_ind;
    bool ttnb = upf && pcc_rule->time_to_next_burst_ind;

    if (!qos_flow->qer)
        return false;
    if (qos_flow->qer->data_burst_size_marking == dbs && qos_flow->qer->time_to_next_burst_marking == ttnb)
        return false;
    qos_flow->qer->data_burst_size_marking = dbs;
    qos_flow->qer->time_to_next_burst_marking = ttnb;
    return true;
}

/*
 * What the PCC rule asks of the QoS monitoring of its flow, as the control information of one Session Reporting Rule for each type of
 * the parameter (TS 29.244 V19.6.0 table 7.5.2.9-3 and clauses 5.24.4.2, 5.39.3.3, 5.39.3.4): the Packet Delay Thresholds, the Reporting
 * Thresholds, the Minimum Wait Time (event triggered reporting) and the Measurement Period.
 *
 * Implementation choices where the specifications are silent or ask for more than the policy gives:
 * - Reporting threshold (TS 29.244 clause 5.39.2: "a Reporting threshold for each parameter in Requested QoS Monitoring IE and a Minimum
 *   Wait Time IE shall be provided as well, if not specified otherwise in this specification for specific QoS parameters"; table 7.5.2.9-3,
 *   Reporting Thresholds: "shall be present if the Reporting Frequency indicates event triggered QoS monitoring reporting is used and the
 *   Requested QoS Monitoring indicates UL and/or DL congestion information monitoring or UL and/or DL data rate monitoring"), while the
 *   threshold attributes of TS 29.512 table 5.6.2.40-1 and TS 29.514 table 5.6.2.34-1 are optional: with an event triggered reporting every
 *   requested parameter gets a threshold, and 0 (the least that is valid: every result matches it) when the policy gives none.
 * - Minimum Wait Time: waitTime (TS 29.512 table 5.6.2.40-1: "the minimum waiting time between subsequent reports") has no default; a
 *   missing one is OGS_PFCP_QOS_MONITORING_DEFAULT_MIN_WAIT seconds, not 0, which would have the UPF report on every event.
 * - Measurement Period: table 7.5.2.9-3 asks for it with a periodic reporting and, for the packet delay, also with an event triggered one
 *   (to detect a measurement failure), while repPeriod (TS 29.512 table 5.6.2.40-1) is optional without a default: an absent one is
 *   SMF_QOS_MON_DEFAULT_PERIOD seconds for the packet delay and for a periodic data rate.
 * - The percentage of the congestion information is in hundredths of a percent at the UPF (TS 29.244 clause 8.2.240, two decimal points)
 *   and an integer percent in the policy (TS 29.512 table 5.6.2.40-1, TS 29.514 table 5.6.2.37-1: 0 to 100): the threshold is the
 *   percent times 100, a value above 100 is taken as 100.
 * - One Session Reporting Rule for each type of the parameter, the SRR ID being the QFI plus 64 times the type (clause 5.39.2 allows the
 *   parameters in one control IE or in separate ones; NOTE 2: "It is up to the UPF implementation to derive how to perform the QoS
 *   measurements for QoS monitoring if multiple SRRs are provisioned for QoS monitoring for the same QoS flow").
 */
#define SMF_QOS_MON_DEFAULT_PERIOD 10

static bool qos_flow_qos_monitoring_update(smf_sess_t *sess, smf_bearer_t *qos_flow, ogs_pcc_rule_t *pcc_rule)
{
    ogs_pfcp_qos_monitoring_control_t control;
    int t, ran_req = 0, ran_freq = 0, con_req = 0;
    bool ran_changed = false;

    ogs_assert(qos_flow);
    ogs_assert(pcc_rule);

    for (t = 0; t < OGS_PCC_RULE_NUM_QOS_MON; t++) {
        bool wanted = pcc_rule->qos_mon[t].presence;
        bool event = pcc_rule->qos_mon[t].event_triggered;
        uint64_t thr_dl = pcc_rule->qos_mon[t].thr_dl_presence ? pcc_rule->qos_mon[t].thr_dl : 0;
        uint64_t thr_ul = pcc_rule->qos_mon[t].thr_ul_presence ? pcc_rule->qos_mon[t].thr_ul : 0;
        uint64_t thr_rt = pcc_rule->qos_mon[t].thr_rt_presence ? pcc_rule->qos_mon[t].thr_rt : 0;

        /*
         * The congestion information is not monitored when ECN marking for L4S is on for the flow: TS 29.514 table 5.6.2.7-1 NOTE 3 ("the
         * indication of L4S and the subscription to congestion monitoring shall not be provided simultaneously") and TS 38.413 clause 9.3.1.266
         * (one alternative of the request for each flow). Which of the two gives way rests on TS 23.501 clause 5.45.3, which this code does not
         * hold in its specifications: the marking is kept. It is logged, as the request is not met.
         */
        if (wanted && t == OGS_PCC_RULE_QOS_MON_CONGESTION && pcc_rule->l4s_ind != OGS_PCC_RULE_L4S_NONE &&
                sess->pfcp_node && sess->pfcp_node->up_function_features.eml4s) {
            ogs_warn("[%s] QoS monitoring of the congestion information is not done: ECN marking for L4S is on for the flow", pcc_rule->id);
            wanted = false;
        }

        if (wanted) {
            memset(&control, 0, sizeof(control));
            control.qfi = qos_flow->qfi;
            control.event_triggered = event;
            control.periodic = pcc_rule->qos_mon[t].periodic;
            if (event) {
                control.min_wait_presence = true;
                control.min_wait = pcc_rule->qos_mon[t].wait_time_presence ? pcc_rule->qos_mon[t].wait_time : OGS_PFCP_QOS_MONITORING_DEFAULT_MIN_WAIT;
            }
            switch (t) {
            case OGS_PCC_RULE_QOS_MON_DELAY:
                control.dl_delay = pcc_rule->qos_mon[t].dl;
                control.ul_delay = pcc_rule->qos_mon[t].ul;
                control.rt_delay = pcc_rule->qos_mon[t].rt;
                if (event) {
                    control.thr_dl_presence = control.dl_delay; control.thr_dl = thr_dl;
                    control.thr_ul_presence = control.ul_delay; control.thr_ul = thr_ul;
                    control.thr_rt_presence = control.rt_delay; control.thr_rt = thr_rt;
                }
                /* the period of the periodic reports and of the detection of a measurement failure */
                control.period_presence = true;
                control.period = pcc_rule->qos_mon[t].rep_period_presence ? pcc_rule->qos_mon[t].rep_period : SMF_QOS_MON_DEFAULT_PERIOD;
                break;
            case OGS_PCC_RULE_QOS_MON_CONGESTION:
                control.dl_congestion = pcc_rule->qos_mon[t].dl;
                control.ul_congestion = pcc_rule->qos_mon[t].ul;
                /* the Measurement Period is absent (clause 5.39.3.3) */
                if (event) {
                    control.thr_con_dl_presence = control.dl_congestion;
                    control.thr_con_dl = thr_dl > 100 ? 10000 : thr_dl * 100;
                    control.thr_con_ul_presence = control.ul_congestion;
                    control.thr_con_ul = thr_ul > 100 ? 10000 : thr_ul * 100;
                }
                break;
            case OGS_PCC_RULE_QOS_MON_DATA_RATE:
                control.dl_data_rate = pcc_rule->qos_mon[t].dl;
                control.ul_data_rate = pcc_rule->qos_mon[t].ul;
                if (event) {
                    control.thr_rate_dl_presence = control.dl_data_rate; control.thr_rate_dl = thr_dl;
                    control.thr_rate_ul_presence = control.ul_data_rate; control.thr_rate_ul = thr_ul;
                }
                if (control.periodic) {
                    control.period_presence = true;
                    control.period = pcc_rule->qos_mon[t].rep_period_presence ? pcc_rule->qos_mon[t].rep_period : SMF_QOS_MON_DEFAULT_PERIOD;
                }
                break;
            }

            /* the NG-RAN gives the congestion information of the flow when it is asked to (TS 38.413 clause 9.3.1.266) */
            if (t == OGS_PCC_RULE_QOS_MON_CONGESTION)
                con_req = (control.dl_congestion ? 2 : 0) | (control.ul_congestion ? 1 : 0);
            /*
             * The NG-RAN measures its part of the packet delay: the directions of the delay that the rule asks for (the round trip needs
             * both), and QoS Monitoring Reporting Frequency of TS 38.413 clause 9.3.1.12 ("the reporting frequency for RAN part delay for QoS
             * monitoring", in seconds, 1 to 1800). Implementation choice, as the link to the period of the UPF rests on TS 23.501 clause
             * 5.33.3.2, which this code does not hold: the frequency is the Measurement Period of the UPF.
             */
            if (t == OGS_PCC_RULE_QOS_MON_DELAY) {
                ran_req = ((control.dl_delay || control.rt_delay) ? 2 : 0) | ((control.ul_delay || control.rt_delay) ? 1 : 0);
                ran_freq = control.period_presence ? (int)control.period : SMF_QOS_MON_DEFAULT_PERIOD;
                if (ran_freq < 1) ran_freq = 1;
                if (ran_freq > 1800) ran_freq = 1800;
            }

            if (!qos_flow->qos_mon[t].presence || memcmp(&qos_flow->qos_mon[t].control, &control, sizeof(control))) {
                qos_flow->qos_mon[t].presence = true;
                memcpy(&qos_flow->qos_mon[t].control, &control, sizeof(control));
                qos_flow->qos_mon[t].to_send = true;
            }
        } else if (qos_flow->qos_mon[t].presence) {
            qos_flow->qos_mon[t].presence = false;
            qos_flow->qos_mon[t].to_send = true;
        }
    }

    if (ran_req != qos_flow->qos_mon_ran.req || ran_freq != qos_flow->qos_mon_ran.freq) {
        qos_flow->qos_mon_ran.stop = (ran_req == 0 && qos_flow->qos_mon_ran.req != 0);
        qos_flow->qos_mon_ran.req = ran_req;
        qos_flow->qos_mon_ran.freq = ran_freq;
        ran_changed = true;
    }
    if (con_req != qos_flow->qos_mon_con.req) {
        qos_flow->qos_mon_con.stop = (con_req == 0 && qos_flow->qos_mon_con.req != 0);
        qos_flow->qos_mon_con.req = con_req;
        ran_changed = true;
    }
    return ran_changed;
}

void smf_qos_flow_binding(smf_sess_t *sess)
{
    int rv;
    int i, j, t;

    uint64_t pfcp_flags, check;
    bool list_reset;
    bool resume, defer_install;

    ogs_assert(sess);

    /*
     * One Session Modification Request cannot both create and remove QoS flows. A decision that does both removes first; the
     * creations are taken up again when the removal is answered (binding_install_deferred).
     */
    resume = sess->binding_install_deferred;
    sess->binding_install_deferred = false;

    defer_install = false;
    if (!resume) {
        bool will_create = false, will_remove = false;

        for (i = 0; i < sess->policy.num_of_pcc_rule; i++) {
            ogs_pcc_rule_t *rule = &sess->policy.pcc_rule[i];

            if (rule->id == NULL)
                continue;
            if (rule->type == OGS_PCC_RULE_TYPE_INSTALL &&
                !smf_qos_flow_find_by_pcc_rule_id(sess, rule->id))
                will_create = true;
            else if (rule->type == OGS_PCC_RULE_TYPE_REMOVE &&
                smf_qos_flow_find_by_pcc_rule_id(sess, rule->id))
                will_remove = true;
        }
        defer_install = will_create && will_remove;
        sess->binding_install_deferred = defer_install;
    }

    pfcp_flags = OGS_PFCP_MODIFY_NETWORK_REQUESTED;

    /*
     * The list belongs to the Session Modification Request in flight until its answer is handled. A decision that changes no QoS
     * flow leaves it alone; it is taken anew (list_reset) when this decision adds the first flow to it.
     */
    list_reset = false;

    for (i = 0; i < sess->policy.num_of_pcc_rule; i++) {
        smf_bearer_t *qos_flow = NULL;
        ogs_pcc_rule_t *pcc_rule = &sess->policy.pcc_rule[i];

        ogs_assert(pcc_rule);
        if (pcc_rule->id == NULL) {
            ogs_error("No PCC Rule Id");
            continue;
        }

        if (pcc_rule->type == OGS_PCC_RULE_TYPE_INSTALL) {
            smf_pf_t *pf = NULL;
            ogs_pfcp_pdr_t *dl_pdr = NULL, *ul_pdr = NULL;

            bool qos_flow_created = false;
            bool qos_presence = false;

            qos_flow = smf_qos_flow_find_by_pcc_rule_id(sess, pcc_rule->id);
            if (qos_flow && resume)
                continue; /* changed by the first part of this decision */
            if (!qos_flow && defer_install)
                continue; /* created once the removal is answered */
            if (!qos_flow) {
                if (pcc_rule->num_of_flow == 0) {
                    /* TFT is mandatory in
                     * activate dedicated EPS bearer context request */
                    ogs_error("No flow in PCC Rule");
                    continue;
                }

                if (ogs_list_count(&sess->bearer_list) >=
                        OGS_MAX_NUM_OF_BEARER) {
                    ogs_error("QosFlow Overflow[%d]",
                            ogs_list_count(&sess->bearer_list));
                    continue;
                }

                qos_flow = smf_qos_flow_add(sess);
                ogs_assert(qos_flow);

                dl_pdr = qos_flow->dl_pdr;
                ogs_assert(dl_pdr);
                ul_pdr = qos_flow->ul_pdr;
                ogs_assert(ul_pdr);

                /* Precedence is derived from PCC Rule Precedence */
                dl_pdr->precedence = pcc_rule->precedence;
                ul_pdr->precedence = pcc_rule->precedence;

                /* Set UPF-N3 TEID & ADDR to the UL PDR */
                ogs_assert(sess->pfcp_node);
                if (sess->pfcp_node->up_function_features.ftup) {

           /* TS 129 244 V16.5.0 8.2.3
            *
            * At least one of the V4 and V6 flags shall be set to "1",
            * and both may be set to "1" for both scenarios:
            *
            * - when the CP function is providing F-TEID, i.e.
            *   both IPv4 address field and IPv6 address field may be present;
            *   or
            * - when the UP function is requested to allocate the F-TEID,
            *   i.e. when CHOOSE bit is set to "1",
            *   and the IPv4 address and IPv6 address fields are not present.
            */

                    ul_pdr->f_teid.ipv4 = 1;
                    ul_pdr->f_teid.ipv6 = 1;
                    ul_pdr->f_teid.ch = 1;
                    ul_pdr->f_teid.chid = 1;
                    ul_pdr->f_teid.choose_id = OGS_PFCP_DEFAULT_CHOOSE_ID;
                    ul_pdr->f_teid_len = 2;
                } else {
                    ogs_assert(OGS_OK ==
                        ogs_pfcp_sockaddr_to_f_teid(
                            sess->local_ul_addr, sess->local_ul_addr6,
                            &ul_pdr->f_teid, &ul_pdr->f_teid_len));
                    ul_pdr->f_teid.teid = sess->local_ul_teid;
                }

                qos_flow->pcc_rule.id = ogs_strdup(pcc_rule->id);
                ogs_assert(qos_flow->pcc_rule.id);
                qos_flow->pcc_rule.flow_status = pcc_rule->flow_status;

                memcpy(&qos_flow->qos, &pcc_rule->qos, sizeof(ogs_qos_t));
                memcpy(&qos_flow->alt_qos, &pcc_rule->alt_qos, sizeof(ogs_alt_qos_t));
                qos_flow->pdu_set_dl = pcc_rule->pdu_set_dl;
                qos_flow->pdu_set_ul = pcc_rule->pdu_set_ul;
                qos_flow_protocol_description_update(qos_flow, pcc_rule);

                qos_flow_created = true;

            } else {
                ogs_assert(strcmp(qos_flow->pcc_rule.id, pcc_rule->id) == 0);

                /* a new gate status (TS 29.512 clause 5.6.2.10) is an update of the QER */
                if (qos_flow->pcc_rule.flow_status != pcc_rule->flow_status) {
                    qos_flow->pcc_rule.flow_status = pcc_rule->flow_status;
                    qos_presence = true;
                }

                /*
                 * Check if any MBR/GBR value is non-zero. This indicates that
                 * the flow might require GBR/MBR-specific handling.
                 */
                if (pcc_rule->qos.mbr.downlink || pcc_rule->qos.mbr.uplink ||
                    pcc_rule->qos.gbr.downlink || pcc_rule->qos.gbr.uplink) {

                    /*
                     * If the rule carries packet filters, or if any MBR/GBR
                     * field differs from what is currently set, then we must
                     * update the QoS parameters. A rule without packet filters
                     * and with the same rates (for example one that only
                     * refers to usage monitoring data) changes no QoS flow.
                     */
                    if ((pcc_rule->num_of_flow > 0) ||
                        (qos_flow->qos.mbr.downlink != pcc_rule->qos.mbr.downlink) ||
                        (qos_flow->qos.mbr.uplink != pcc_rule->qos.mbr.uplink) ||
                        (qos_flow->qos.gbr.downlink != pcc_rule->qos.gbr.downlink) ||
                        (qos_flow->qos.gbr.uplink != pcc_rule->qos.gbr.uplink) ||
                        (qos_flow->qos.qnc != pcc_rule->qos.qnc)) {

                        /*
                         * Update the QoS parameters so that the GBR QoS Flow
                         * Information IE is properly encoded in the upcoming
                         * signaling (NGAP/PFCP) messages.
                         */
                        memcpy(&qos_flow->qos, &pcc_rule->qos, sizeof(ogs_qos_t));

                        /*
                         * Setting 'qos_presence' to true triggers encoding of
                         * the QoS IE in the subsequent Bearer Request message.
                         */
                        qos_presence = true;
                    }
                }
            }

            /* new Alternative QoS parameter sets or PDU Set QoS parameters are an update of the QoS profile of the flow */
            if (!qos_flow_created && (memcmp(&qos_flow->alt_qos, &pcc_rule->alt_qos, sizeof(ogs_alt_qos_t)) ||
                    memcmp(&qos_flow->pdu_set_dl, &pcc_rule->pdu_set_dl, sizeof(ogs_pdu_set_qos_t)) ||
                    memcmp(&qos_flow->pdu_set_ul, &pcc_rule->pdu_set_ul, sizeof(ogs_pdu_set_qos_t)))) {
                memcpy(&qos_flow->alt_qos, &pcc_rule->alt_qos, sizeof(ogs_alt_qos_t));
                qos_flow->pdu_set_dl = pcc_rule->pdu_set_dl;
                qos_flow->pdu_set_ul = pcc_rule->pdu_set_ul;
                qos_presence = true;
                /* a flow that no longer has PDU Set QoS parameters is no longer marked (TS 29.244 V19.6.0 clause 5.38.3), not at the next N2 response */
                if (qos_flow->qer && qos_flow->qer->pdu_set_marking && !qos_flow->pdu_set_dl.presence) {
                    qos_flow->qer->pdu_set_marking = false;
                    ogs_assert(OGS_OK == smf_5gc_pfcp_send_l4s_request(sess, qos_flow));
                }
            }

            /* a changed protoDescDl goes to the UP function in the DL PDR; a new flow carries it in its Create PDR */
            if (qos_flow_protocol_description_update(qos_flow, pcc_rule) && !qos_flow_created && qos_flow->qer)
                ogs_assert(OGS_OK == smf_5gc_pfcp_send_l4s_request(sess, qos_flow));

            /* TS 29.512 V19.7.0 clause 4.2.3.25: the QoS monitoring of the packet delay that the rule asks for, or none any more */
            if (qos_flow_qos_monitoring_update(sess, qos_flow, pcc_rule) && !qos_flow_created)
                qos_presence = true;
            if (qos_flow_l4s_update(sess, qos_flow, pcc_rule) && !qos_flow_created)
                qos_presence = true;

            /* a flow that exists is told in a Session Modification Request of its own; a new flow carries it in its Create QER */
            if (qos_flow_burst_marking_update(sess, qos_flow, pcc_rule) && !qos_flow_created)
                ogs_assert(OGS_OK == smf_5gc_pfcp_send_l4s_request(sess, qos_flow));

            /*
             * TS 29.512 V19.7.0 clause 4.2.4.10: the PDRs of a rule that refers to a usage monitoring control instance report to
             * its URR. For a flow that exists the PDRs are told in a Session Modification Request of their own.
             */
            if (pcc_rule->um_id) {
                int um = smf_um_find(sess, pcc_rule->um_id);

                if (um >= 0 && sess->policy.um[um].urr && qos_flow->dl_pdr && qos_flow->ul_pdr) {
                    ogs_pfcp_pdr_associate_urr(qos_flow->dl_pdr, sess->policy.um[um].urr);
                    ogs_pfcp_pdr_associate_urr(qos_flow->ul_pdr, sess->policy.um[um].urr);
                    if (!qos_flow_created && (!qos_flow->pcc_rule.um_id ||
                                strcmp(qos_flow->pcc_rule.um_id, pcc_rule->um_id)))
                        sess->policy.um[um].pdr_pending = true;
                    if (qos_flow->pcc_rule.um_id)
                        ogs_free(qos_flow->pcc_rule.um_id);
                    qos_flow->pcc_rule.um_id = ogs_strdup(pcc_rule->um_id);
                } else if (um < 0) {
                    ogs_warn("PCC rule [%s] refers to the unknown usage monitoring data [%s]", pcc_rule->id, pcc_rule->um_id);
                }
            }

        /*
         * We only use the method of adding a flow to an existing tft.
         *
         * EPC: OGS_GTP2_TFT_CODE_ADD_PACKET_FILTERS_TO_EXISTING_TFT
         * 5GC: OGS_NAS_QOS_CODE_MODIFY_EXISTING_QOS_RULE_AND_ADD_PACKET_FILTERS
         */
            ogs_list_init(&qos_flow->pf_to_add_list);

            for (j = 0; j < pcc_rule->num_of_flow; j++) {
                ogs_flow_t *flow = &pcc_rule->flow[j];

                if (!flow) {
                    ogs_error("No Flow");
                    return;
                }
                if (!flow->description) {
                    ogs_error("No Flow-Description");
                    return;
                }

                /*
                 * To add a flow to an existing tft.
                 * duplicated flows are not added
                 */
                if (smf_pf_find_by_flow(
                    qos_flow, flow->direction, flow->description) != NULL) {
                    continue;
                }

                /*
                 * To add a flow to an existing tft.
                 *
                 * Only new flows are added to the PF list.
                 * Then, in the PF list, there are all flows
                 * from the beginning to the present.
                 */
                pf = smf_pf_add(qos_flow);
                if (!pf) {
                    ogs_error("Overflow: PacketFilter in Bearer");
                    break;
                }

                pf->direction = flow->direction;
                pf->flow_description = ogs_strdup(flow->description);
                ogs_assert(pf->flow_description);
                smf_pf_set_mpx(pf, pcc_rule->mpx[j].dl, pcc_rule->mpx[j].ul);

                rv = ogs_ipfw_compile_rule(
                        &pf->ipfw_rule, pf->flow_description);
/*
 * Refer to lib/ipfw/ogs-ipfw.h
 * Issue #338
 *
 * <DOWNLINK/BI-DIRECTIONAL>
 * GX : permit out from <P-CSCF_RTP_IP> <P-CSCF_RTP_PORT> to <UE_IP> <UE_PORT>
 * -->
 * RULE : Source <P-CSCF_RTP_IP> <P-CSCF_RTP_PORT> Destination <UE_IP> <UE_PORT>
 *
 * <UPLINK>
 * GX : permit out from <P-CSCF_RTP_IP> <P-CSCF_RTP_PORT> to <UE_IP> <UE_PORT>
 * -->
 * RULE : Source <UE_IP> <UE_PORT> Destination <P-CSCF_RTP_IP> <P-CSCF_RTP_PORT>
 */
                if (flow->direction == OGS_FLOW_UPLINK_ONLY)
                    ogs_ipfw_rule_swap(&pf->ipfw_rule);

                if (rv != OGS_OK) {
                    ogs_error("Invalid Flow-Description[%s]",
                            pf->flow_description);
                    smf_pf_remove(pf);
                    break;
                }

                /*
                 * To add a flow to an existing tft.
                 *
                 * 'pf_to_add_list' now has the added flow.
                 */
                ogs_list_add(&qos_flow->pf_to_add_list, &pf->to_add_node);
            }

            if (qos_flow_created == false &&
                qos_presence == false &&
                ogs_list_count(&qos_flow->pf_to_add_list) == 0) {
                ogs_warn("No need to send 'Session Modification Request'");
                ogs_warn("qos_flow_created:%d, qos_presence:%d, rule_count:%d",
                    qos_flow_created, qos_presence,
                    ogs_list_count(&qos_flow->pf_to_add_list));
                continue;
            }

            if (qos_flow_created == true) {
                smf_bearer_tft_update(qos_flow);
                smf_bearer_qos_update(qos_flow);
                qos_flow_gate_update(qos_flow, pcc_rule->flow_status);

                pfcp_flags |= OGS_PFCP_MODIFY_CREATE;

                if (!list_reset) {
                    ogs_list_init(&sess->qos_flow_to_modify_list);
                    list_reset = true;
                }
                ogs_list_add(&sess->qos_flow_to_modify_list,
                                &qos_flow->to_modify_node);
            } else {
                pfcp_flags |= OGS_PFCP_MODIFY_NETWORK_REQUESTED;

                if (ogs_list_count(&qos_flow->pf_to_add_list) > 0) {
                    pfcp_flags |= OGS_PFCP_MODIFY_TFT_ADD;
                    smf_bearer_tft_update(qos_flow);
                }
                if (qos_presence == true) {
                    pfcp_flags |= OGS_PFCP_MODIFY_QOS_MODIFY;
                    smf_bearer_qos_update(qos_flow);
                    qos_flow_gate_update(qos_flow, pcc_rule->flow_status);
                }

                if (!list_reset) {
                    ogs_list_init(&sess->qos_flow_to_modify_list);
                    list_reset = true;
                }
                ogs_list_add(&sess->qos_flow_to_modify_list,
                                &qos_flow->to_modify_node);
            }
        } else if (pcc_rule->type == OGS_PCC_RULE_TYPE_REMOVE) {
            qos_flow = smf_qos_flow_find_by_pcc_rule_id(sess, pcc_rule->id);

            if (!qos_flow) {
                ogs_warn("No need to send 'Session Modification Request'");
                ogs_warn("  - QosFlow[Id:%s] has already been removed.",
                        pcc_rule->id);
                continue;
            }

            /* the rule is gone: so is the QoS monitoring of its flow */
            for (t = 0; t < OGS_PCC_RULE_NUM_QOS_MON; t++) {
                if (qos_flow->qos_mon[t].created) {
                    qos_flow->qos_mon[t].presence = false;
                    qos_flow->qos_mon[t].to_send = true;
                }
            }

            pfcp_flags |= OGS_PFCP_MODIFY_REMOVE;

            if (!list_reset) {
                ogs_list_init(&sess->qos_flow_to_modify_list);
                list_reset = true;
            }
            ogs_list_add(&sess->qos_flow_to_modify_list,
                            &qos_flow->to_modify_node);

        } else {
            ogs_error("Invalid Type[%d]", pcc_rule->type);
            ogs_assert_if_reached();
        }
    }

    check = pfcp_flags & (OGS_PFCP_MODIFY_CREATE|OGS_PFCP_MODIFY_REMOVE);
    if (check != 0 &&
        check != OGS_PFCP_MODIFY_CREATE && check != OGS_PFCP_MODIFY_REMOVE) {
        ogs_fatal("Invalid flags[%d]", (int)pfcp_flags);
        ogs_assert_if_reached();
    }

    if (list_reset && ogs_list_count(&sess->qos_flow_to_modify_list)) {
        ogs_assert(OGS_OK ==
                smf_5gc_pfcp_send_qos_flow_list_modification_request(
                    sess, NULL,
                    HOME_ROUTED_ROAMING_IN_HSMF(sess) ?
                        OGS_PFCP_MODIFY_HOME_ROUTED_ROAMING|pfcp_flags :
                        pfcp_flags, 0));
    }    else {
        /* nothing was sent: no answer will resume the decision */
        sess->binding_install_deferred = false;
    }
    /* the QoS monitoring of the flows that changed goes to the UP function, one Session Modification Request for each flow */
    {
        smf_bearer_t *qos_flow = NULL;

        ogs_list_for_each(&sess->bearer_list, qos_flow) {
            int type;
            bool pending = false;

            for (type = 0; type < OGS_PCC_RULE_NUM_QOS_MON; type++)
                if (qos_flow->qos_mon[type].to_send)
                    pending = true;
            if (pending)
                ogs_assert(OGS_OK == smf_5gc_pfcp_send_qos_monitoring_request(sess, qos_flow));
        }
    }
    /* what is pending for the usage monitoring control instances (create, thresholds, PDRs, query) goes to the UP function */
    for (i = 0; i < sess->policy.num_of_um; i++) {
        if ((sess->policy.um[i].urr && !sess->policy.um[i].created &&
                sess->policy.um[i].pdr_pending) ||
            sess->policy.um[i].update_pending ||
            sess->policy.um[i].pdr_pending ||
            (sess->policy.um[i].query_pending && sess->policy.um[i].created)) {
            ogs_assert(OGS_OK == smf_5gc_pfcp_send_usage_monitoring_request(sess));
            break;
        }
    }
}
