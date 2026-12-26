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
#include "pfcp-path.h"
#include "gtp-path.h"
#include "qos-monitoring.h"
#include "mbs-n19mb.h"
#include "smf-set.h"
#include "tsn-tl.h"
#include "nw-tt.h"
#include "n4-handler.h"

/* Create SRR and Update SRR: start or change the QoS monitoring of a QoS flow (TS 29.244 V19.6.0 clause 5.39.2) */
static void upf_n4_handle_srr(upf_sess_t *sess, bool create, ogs_tlv_octet_t *srr_id,
        ogs_tlv_octet_t *control, uint8_t *cause_value, uint16_t *offending_ie_value)
{
    ogs_pfcp_srr_t *srr = ogs_pfcp_handle_srr(&sess->pfcp, create, srr_id, control, cause_value, offending_ie_value);

    if (srr)
        upf_qos_monitoring_configure(sess, srr);
}

static void upf_n4_handle_create_urr(upf_sess_t *sess, ogs_pfcp_tlv_create_urr_t *create_urr_arr,
                              uint8_t *cause_value, uint16_t *offending_ie_value)
{
    int i;
    ogs_pfcp_urr_t *urr;

    *cause_value = OGS_PFCP_CAUSE_REQUEST_ACCEPTED;

    for (i = 0; i < OGS_MAX_NUM_OF_URR; i++) {
        urr = ogs_pfcp_handle_create_urr(&sess->pfcp, &create_urr_arr[i],
                    cause_value, offending_ie_value);
        if (!urr)
            return;

        /* TODO: enable counters somewhere else if ISTM not set, upon first pkt received */
        if (urr->meas_info.istm) {
            upf_sess_urr_acc_timers_setup(sess, urr);
        }
    }
}

/*
 * SUMPC stops, RUMUC resumes, the usage measurement of all the URRs with ASPOC, whatever stopped it before.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 5.30.
 */
static void upf_n4_pause_charging(upf_sess_t *sess, bool pause)
{
    ogs_pfcp_urr_t *urr = NULL;

    ogs_list_for_each(&sess->pfcp.urr_list, urr)
        if (urr->meas_info.aspoc)
            urr->inactive = pause;
}

void upf_n4_handle_session_establishment_request(
        upf_sess_t *sess, ogs_pfcp_xact_t *xact,
        ogs_pfcp_session_establishment_request_t *req)
{
    ogs_pfcp_pdr_t *pdr = NULL;
    ogs_pfcp_far_t *far = NULL;
    ogs_pfcp_pdr_t *created_pdr[OGS_MAX_NUM_OF_PDR];
    int num_of_created_pdr = 0;
    uint8_t cause_value = 0;
    uint16_t offending_ie_value = 0;
    int i;

    ogs_pfcp_sereq_flags_t sereq_flags;
    bool restoration_indication = false;

    upf_metrics_inst_global_inc(UPF_METR_GLOB_CTR_SM_N4SESSIONESTABREQ);

    ogs_assert(xact);
    ogs_assert(req);

    ogs_debug("Session Establishment Request");

    cause_value = OGS_PFCP_CAUSE_REQUEST_ACCEPTED;

    if (!sess) {
        ogs_error("No Context");
        ogs_pfcp_send_error_message(xact, 0,
                OGS_PFCP_SESSION_ESTABLISHMENT_RESPONSE_TYPE,
                OGS_PFCP_CAUSE_MANDATORY_IE_MISSING, 0);
        upf_metrics_inst_by_cause_add(OGS_PFCP_CAUSE_MANDATORY_IE_MISSING,
                UPF_METR_CTR_SM_N4SESSIONESTABFAIL, 1);
        return;
    }

    memset(&sereq_flags, 0, sizeof(sereq_flags));
    if (req->pfcpsereq_flags.presence == 1)
        sereq_flags.value = req->pfcpsereq_flags.u8;

    for (i = 0; i < OGS_MAX_NUM_OF_PDR; i++) {
        created_pdr[i] = ogs_pfcp_handle_create_pdr(&sess->pfcp,
                &req->create_pdr[i], &sereq_flags,
                &cause_value, &offending_ie_value);
        if (created_pdr[i] == NULL)
            break;
    }
    num_of_created_pdr = i;
    if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
        goto cleanup;

    for (i = 0; i < OGS_MAX_NUM_OF_FAR; i++) {
        if (ogs_pfcp_handle_create_far(&sess->pfcp, &req->create_far[i],
                    &cause_value, &offending_ie_value) == NULL)
            break;
    }
    if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
        goto cleanup;

    upf_n4_handle_create_urr(sess, &req->create_urr[0], &cause_value, &offending_ie_value);
    if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
        goto cleanup;

    if (sereq_flags.stop_of_usage_measurement_to_pause_charging)
        upf_n4_pause_charging(sess, true);

    if (req->create_srr.presence) {
        upf_n4_handle_srr(sess, true, &req->create_srr.srr_id,
                &req->create_srr.qos_monitoring_per_qos_flow_control_information,
                &cause_value, &offending_ie_value);
        if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
            goto cleanup;
    }

    if (req->apn_dnn.presence) {
        char apn_dnn[OGS_MAX_DNN_LEN+1];

        if (ogs_fqdn_parse(apn_dnn, req->apn_dnn.data,
            ogs_min(req->apn_dnn.len, OGS_MAX_DNN_LEN)) <= 0) {
            ogs_error("Invalid APN");
            cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
            goto cleanup;
        }

        if (sess->apn_dnn)
            ogs_free(sess->apn_dnn);
        sess->apn_dnn = ogs_strdup(apn_dnn);
        ogs_assert(sess->apn_dnn);
    }

    for (i = 0; i < OGS_MAX_NUM_OF_QER; i++) {
        if (ogs_pfcp_handle_create_qer(&sess->pfcp, &req->create_qer[i],
                    &cause_value, &offending_ie_value) == NULL)
            break;
        upf_metrics_inst_by_dnn_add(sess->apn_dnn,
                UPF_METR_GAUGE_UPF_QOSFLOWS, 1);
    }
    if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
        goto cleanup;

    ogs_pfcp_handle_create_bar(&sess->pfcp, &req->create_bar,
                &cause_value, &offending_ie_value);
    if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
        goto cleanup;

    /* Setup GTP Node */
    ogs_list_for_each(&sess->pfcp.far_list, far) {
        if (OGS_ERROR == ogs_pfcp_setup_far_gtpu_node(far)) {
            ogs_fatal("CHECK CONFIGURATION: upf.gtpu");
            ogs_fatal("ogs_pfcp_setup_far_gtpu_node() failed");
            goto cleanup;
        }
        if (far->gnode)
            ogs_pfcp_far_f_teid_hash_set(far);
    }

    /* PFCPSEReq-Flags */
    if (sereq_flags.restoration_indication == 1) {
        for (i = 0; i < num_of_created_pdr; i++) {
            pdr = created_pdr[i];
            ogs_assert(pdr);

    /*
     * Only perform TEID restoration via swap when F-TEID.ch is false.
     *
     * When F-TEID.ch is false, it means the TEID has already been assigned, and
     * the restoration process can safely perform the swap.
     *
     * If F-TEID.ch is true, it indicates that the UPF needs to assign
     * a new TEID for the first time, so performing a swap is not appropriate
     * in this case.
     */
            /* the TEID of a PDR that receives MBS data is the one of the N19mb DL tunnel, which the PDR does not own */
            if (pdr->f_teid_len > 0 && pdr->f_teid.ch == false && !pdr->mbs.presence) {
                cause_value = ogs_pfcp_pdr_swap_teid(pdr);
                if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
                    goto cleanup;
            }
        }
        restoration_indication = true;
    }

    for (i = 0; i < num_of_created_pdr; i++) {
        pdr = created_pdr[i];
        ogs_assert(pdr);

        /* Setup UE IP address */
        if (pdr->ue_ip_addr_len) {
            if (req->pdn_type.presence == 1) {
                cause_value = upf_sess_set_ue_ip(sess, req->pdn_type.u8, pdr);
                if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
                    goto cleanup;
            } else {
                ogs_error("No PDN Type");
            }
        }

        if (pdr->ipv4_framed_routes) {
            cause_value =
                upf_sess_set_ue_ipv4_framed_routes(sess,
                        pdr->ipv4_framed_routes);
            if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
                goto cleanup;
        }

        if (pdr->ipv6_framed_routes) {
            cause_value =
                upf_sess_set_ue_ipv6_framed_routes(sess,
                        pdr->ipv6_framed_routes);
            if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
                goto cleanup;
        }

        /* Setup UPF-N3-TEID & QFI Hash: not for the N19mb DL tunnel, which the MBS session owns */
        if (pdr->f_teid_len && !pdr->mbs.presence) {
            cause_value = ogs_pfcp_object_teid_hash_set(
                    OGS_PFCP_OBJ_SESS_TYPE, pdr, restoration_indication);
            if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
                goto cleanup;
        }
    }

    /* The PFCP session receives the MBS data of the MBS sessions its DL PDRs name, over one N19mb DL tunnel for each.
     * Basis: 3GPP TS 29.244 V19.6.0, clause 5.34.3.2. */
    cause_value = upf_n19mb_sess_sync(sess, req->mbs_session_n4_control_information,
            OGS_ARRAY_SIZE(req->mbs_session_n4_control_information), &offending_ie_value);
    if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
        goto cleanup;

    /* the Get Request of the SMF/CUC for the End Station parameters of the CN-TL.
     * Basis: 3GPP TS 29.244 V19.6.0, clause 5.26A.1. */
    upf_tsn_handle_container(sess, &req->tl_container);

    /* Send Buffered Packet to gNB/SGW */
    ogs_list_for_each(&sess->pfcp.pdr_list, pdr) {
        if (pdr->src_if == OGS_PFCP_INTERFACE_CORE) { /* Downlink */
            ogs_pfcp_send_buffered_gtpu(pdr);
        }
    }

    if (restoration_indication == true ||
        ogs_pfcp_self()->up_function_features.ftup == 0)
        ogs_assert(OGS_OK ==
            upf_pfcp_send_session_establishment_response(
                xact, sess, NULL, 0));
    else
        ogs_assert(OGS_OK ==
            upf_pfcp_send_session_establishment_response(
                xact, sess, created_pdr, num_of_created_pdr));

    return;

cleanup:
    upf_metrics_inst_by_cause_add(cause_value,
            UPF_METR_CTR_SM_N4SESSIONESTABFAIL, 1);
    upf_sess_urr_acc_remove_all(sess);
    ogs_pfcp_sess_clear(&sess->pfcp);
    ogs_pfcp_send_error_message(xact, sess ? sess->smf_n4_f_seid.seid : 0,
            OGS_PFCP_SESSION_ESTABLISHMENT_RESPONSE_TYPE,
            cause_value, offending_ie_value);
}

/* TS 29.244 V19.6.0 clause 5.2.2.3.1: “When being instructed to remove a URR or the last PDR associated to a URR, the UP function shall stop its ongoing measurements for the URR and include a Usage Report in the PFCP Session Modification Response or in an additional PFCP Session Report Request if there are non-null measurements to report for the URR.” */
void upf_n4_report_removed_urr(upf_sess_t *sess, ogs_pfcp_tlv_remove_urr_t *message, ogs_pfcp_user_plane_report_t *usage)
{
    ogs_pfcp_urr_t *urr = NULL;
    unsigned int idx = usage->num_of_usage_report;

    if (!message->presence || !message->urr_id.presence)
        return;
    urr = ogs_pfcp_urr_find(&sess->pfcp, message->urr_id.u32);
    if (!urr || idx == OGS_ARRAY_SIZE(usage->usage_report) - 1)     /* the last one is for the Query URR */
        return;
    upf_sess_urr_acc_fill_usage_report(sess, urr, usage, idx);
    if (!usage->usage_report[idx].vol_measurement.total_volume &&
            !((urr->meas_method & OGS_PFCP_MEASUREMENT_METHOD_DURATION) && usage->usage_report[idx].dur_measurement)) {
        memset(&usage->usage_report[idx], 0, sizeof(usage->usage_report[idx]));
        return;
    }
    usage->usage_report[idx].rep_trigger.termination_report = 1;
    usage->num_of_usage_report++;
    upf_sess_urr_acc_snapshot(sess, urr);
}

void upf_n4_handle_session_modification_request(
        upf_sess_t *sess, ogs_pfcp_xact_t *xact,
        ogs_pfcp_session_modification_request_t *req)
{
    ogs_pfcp_pdr_t *pdr = NULL;
    ogs_pfcp_far_t *far = NULL;
    ogs_pfcp_pdr_t *created_pdr[OGS_MAX_NUM_OF_PDR];
    int num_of_created_pdr = 0;
    uint8_t cause_value = 0;
    uint16_t offending_ie_value = 0;
    int i;
    ogs_pfcp_user_plane_report_t usage;
    ogs_pfcp_urr_t *queried = NULL;

    ogs_assert(xact);
    ogs_assert(req);

    memset(&usage, 0, sizeof(usage));

    ogs_debug("Session Modification Request");

    cause_value = OGS_PFCP_CAUSE_REQUEST_ACCEPTED;

    if (!sess) {
        ogs_error("No Context");
        ogs_pfcp_send_error_message(xact, 0,
                OGS_PFCP_SESSION_MODIFICATION_RESPONSE_TYPE,
                OGS_PFCP_CAUSE_SESSION_CONTEXT_NOT_FOUND, 0);
        return;
    }

    /* the SMF of the SMF set that gives its CP F-SEID controls the session from now on */
    if (!upf_smf_set_session_modified(sess, xact->node, &req->cp_f_seid, &cause_value, &offending_ie_value)) {
        ogs_pfcp_send_error_message(xact, sess->smf_n4_f_seid.seid,
                OGS_PFCP_SESSION_MODIFICATION_RESPONSE_TYPE,
                cause_value, offending_ie_value);
        return;
    }

    for (i = 0; i < OGS_MAX_NUM_OF_PDR; i++) {
        created_pdr[i] = ogs_pfcp_handle_create_pdr(&sess->pfcp,
                &req->create_pdr[i], NULL, &cause_value, &offending_ie_value);
        if (created_pdr[i] == NULL)
            break;
    }
    num_of_created_pdr = i;
    if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
        goto cleanup;

    for (i = 0; i < OGS_MAX_NUM_OF_PDR; i++) {
        if (ogs_pfcp_handle_update_pdr(&sess->pfcp, &req->update_pdr[i],
                    &cause_value, &offending_ie_value) == NULL)
            break;
    }
    if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
        goto cleanup;

    for (i = 0; i < OGS_MAX_NUM_OF_PDR; i++) {
        if (ogs_pfcp_handle_remove_pdr(&sess->pfcp, &req->remove_pdr[i],
                &cause_value, &offending_ie_value) == false)
            break;
    }
    if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
        goto cleanup;

    for (i = 0; i < OGS_MAX_NUM_OF_FAR; i++) {
        if (ogs_pfcp_handle_create_far(&sess->pfcp, &req->create_far[i],
                    &cause_value, &offending_ie_value) == NULL)
            break;
    }
    if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
        goto cleanup;

    for (i = 0; i < OGS_MAX_NUM_OF_FAR; i++) {
        if (ogs_pfcp_handle_update_far_flags(&sess->pfcp, &req->update_far[i],
                    &cause_value, &offending_ie_value) == NULL)
            break;
    }
    if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
        goto cleanup;

    /* Send End Marker to gNB */
    ogs_list_for_each(&sess->pfcp.pdr_list, pdr) {
        if (pdr->src_if == OGS_PFCP_INTERFACE_CORE) { /* Downlink */
            far = pdr->far;
            if (far && far->smreq_flags.send_end_marker_packets)
                ogs_assert(OGS_ERROR != ogs_pfcp_send_end_marker(pdr));
        }
    }
    /* Clear PFCPSMReq-Flags */
    ogs_list_for_each(&sess->pfcp.far_list, far)
        far->smreq_flags.value = 0;

    for (i = 0; i < OGS_MAX_NUM_OF_FAR; i++) {
        if (ogs_pfcp_handle_update_far(&sess->pfcp, &req->update_far[i],
                    &cause_value, &offending_ie_value) == NULL)
            break;
    }
    if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
        goto cleanup;

    for (i = 0; i < OGS_MAX_NUM_OF_FAR; i++) {
        if (ogs_pfcp_handle_remove_far(&sess->pfcp, &req->remove_far[i],
                &cause_value, &offending_ie_value) == false)
            break;
    }
    if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
        goto cleanup;

    upf_n4_handle_create_urr(sess, &req->create_urr[0], &cause_value, &offending_ie_value);
    if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
        goto cleanup;

    for (i = 0; i < OGS_MAX_NUM_OF_URR; i++) {
        if (ogs_pfcp_handle_update_urr(&sess->pfcp, &req->update_urr[i],
                    &cause_value, &offending_ie_value) == NULL)
            break;
    }
    if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
        goto cleanup;

    for (i = 0; i < OGS_MAX_NUM_OF_URR; i++) {
        upf_n4_report_removed_urr(sess, &req->remove_urr[i], &usage);
        if (req->remove_urr[i].presence && req->remove_urr[i].urr_id.presence)
            upf_sess_urr_acc_timers_stop(sess, req->remove_urr[i].urr_id.u32);
        if (ogs_pfcp_handle_remove_urr(&sess->pfcp, &req->remove_urr[i],
                &cause_value, &offending_ie_value) == false)
            break;
    }
    if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
        goto cleanup;

    /* SUMPC and RUMUC come in the PFCPSMReq-Flags, which do not have both set. Basis: 3GPP TS 29.244 V19.6.0, clause 8.2.31. */
    if (req->pfcpsmreq_flags.presence) {
        ogs_pfcp_smreq_flags_t smreq_flags;

        smreq_flags.value = req->pfcpsmreq_flags.u8;
        if (smreq_flags.stop_of_usage_measurement_to_pause_charging &&
                smreq_flags.resume_of_usage_measurement_to_un_pause_of_charging) {
            ogs_error("PFCPSMReq-Flags have SUMPC and RUMUC both set");
            cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
            offending_ie_value = OGS_PFCP_PFCPSMREQ_FLAGS_TYPE;
            goto cleanup;
        }
        if (smreq_flags.stop_of_usage_measurement_to_pause_charging)
            upf_n4_pause_charging(sess, true);
        else if (smreq_flags.resume_of_usage_measurement_to_un_pause_of_charging)
            upf_n4_pause_charging(sess, false);
    }

    /* the Set Request of the SMF/CUC for a TN stream of the CN-TL. Basis: 3GPP TS 29.244 V19.6.0, clause 5.26A.1. */
    upf_tsn_handle_container(sess, &req->tl_container);

    /* the UMIC of the TSN AF for the NW-TT, in the TSC Management Information IE. Basis: 3GPP TS 29.244 V19.6.0, clause 5.26.3.1. */
    upf_nwtt_handle_container(sess, &req->tsc_management_information);

    if (req->remove_srr.presence && req->remove_srr.srr_id.len >= 1) {
        uint8_t srr_id = ((uint8_t *)req->remove_srr.srr_id.data)[0];
        ogs_pfcp_srr_t *srr = NULL;

        upf_qos_monitoring_stop(sess, srr_id);
        srr = ogs_pfcp_srr_find(&sess->pfcp, srr_id);
        if (srr)
            ogs_pfcp_srr_remove(srr);
    }
    if (req->create_srr.presence) {
        upf_n4_handle_srr(sess, true, &req->create_srr.srr_id,
                &req->create_srr.qos_monitoring_per_qos_flow_control_information,
                &cause_value, &offending_ie_value);
        if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
            goto cleanup;
    }
    if (req->update_srr.presence) {
        upf_n4_handle_srr(sess, false, &req->update_srr.srr_id,
                &req->update_srr.qos_monitoring_per_qos_flow_control_information,
                &cause_value, &offending_ie_value);
        if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
            goto cleanup;
    }

    for (i = 0; i < OGS_MAX_NUM_OF_QER; i++) {
        if (ogs_pfcp_handle_create_qer(&sess->pfcp, &req->create_qer[i],
                    &cause_value, &offending_ie_value) == NULL)
            break;
        upf_metrics_inst_by_dnn_add(sess->apn_dnn,
                UPF_METR_GAUGE_UPF_QOSFLOWS, 1);
    }
    if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
        goto cleanup;

    for (i = 0; i < OGS_MAX_NUM_OF_QER; i++) {
        if (ogs_pfcp_handle_update_qer(&sess->pfcp, &req->update_qer[i],
                    &cause_value, &offending_ie_value) == NULL)
            break;
    }
    if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
        goto cleanup;

    for (i = 0; i < OGS_MAX_NUM_OF_QER; i++) {
        if (ogs_pfcp_handle_remove_qer(&sess->pfcp, &req->remove_qer[i],
                &cause_value, &offending_ie_value) == false)
            break;
        upf_metrics_inst_by_dnn_add(sess->apn_dnn,
                UPF_METR_GAUGE_UPF_QOSFLOWS, -1);
    }
    if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
        goto cleanup;

    ogs_pfcp_handle_create_bar(&sess->pfcp, &req->create_bar,
                &cause_value, &offending_ie_value);
    if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
        goto cleanup;

    ogs_pfcp_handle_remove_bar(&sess->pfcp, &req->remove_bar,
            &cause_value, &offending_ie_value);
    if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
        goto cleanup;

    /* Setup GTP Node */
    ogs_list_for_each(&sess->pfcp.far_list, far) {
        if (OGS_ERROR == ogs_pfcp_setup_far_gtpu_node(far)) {
            ogs_fatal("CHECK CONFIGURATION: upf.gtpu");
            ogs_fatal("ogs_pfcp_setup_far_gtpu_node() failed");
            goto cleanup;
        }
        if (far->gnode)
            ogs_pfcp_far_f_teid_hash_set(far);
    }

    for (i = 0; i < num_of_created_pdr; i++) {
        pdr = created_pdr[i];
        ogs_assert(pdr);

        /* Setup UPF-N3-TEID & QFI Hash: not for the N19mb DL tunnel, which the MBS session owns */
        if (pdr->f_teid_len && !pdr->mbs.presence) {
            cause_value = ogs_pfcp_object_teid_hash_set(
                    OGS_PFCP_OBJ_SESS_TYPE, pdr, false);
            if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
                goto cleanup;
        }
    }

    /* The PFCP session receives the MBS data of the MBS sessions its DL PDRs name, over one N19mb DL tunnel for each.
     * Basis: 3GPP TS 29.244 V19.6.0, clause 5.34.3.2. */
    cause_value = upf_n19mb_sess_sync(sess, req->mbs_session_n4_control_information,
            OGS_ARRAY_SIZE(req->mbs_session_n4_control_information), &offending_ie_value);
    if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
        goto cleanup;

    /* Send Buffered Packet to gNB/SGW */
    ogs_list_for_each(&sess->pfcp.pdr_list, pdr) {
        if (pdr->src_if == OGS_PFCP_INTERFACE_CORE) { /* Downlink */
            ogs_pfcp_send_buffered_gtpu(pdr);
        }
    }

    /* TS 29.244 clause 7.5.4.4: Query URR asks for the usage report of a URR at once, which starts a new report period */
    if (req->query_urr[0].presence && req->query_urr[0].urr_id.presence) {
        queried = ogs_pfcp_urr_find(&sess->pfcp, req->query_urr[0].urr_id.u32);
        if (queried) {
            upf_sess_urr_acc_fill_usage_report(sess, queried, &usage, usage.num_of_usage_report);
            usage.usage_report[usage.num_of_usage_report].rep_trigger.immediate_report = 1;
            usage.num_of_usage_report++;
            upf_sess_urr_acc_snapshot(sess, queried);
        } else {
            ogs_warn("Query URR: no URR[%d]", req->query_urr[0].urr_id.u32);
        }
    }

    if (ogs_pfcp_self()->up_function_features.ftup == 0)
        ogs_assert(OGS_OK ==
            upf_pfcp_send_session_modification_response(
                xact, sess, NULL, 0, &usage));
    else
        ogs_assert(OGS_OK ==
            upf_pfcp_send_session_modification_response(
                xact, sess, created_pdr, num_of_created_pdr, &usage));
    return;

cleanup:
    upf_sess_urr_acc_remove_all(sess);
    ogs_pfcp_sess_clear(&sess->pfcp);
    ogs_pfcp_send_error_message(xact, sess ? sess->smf_n4_f_seid.seid : 0,
            OGS_PFCP_SESSION_MODIFICATION_RESPONSE_TYPE,
            cause_value, offending_ie_value);
}

void upf_n4_handle_session_deletion_request(
        upf_sess_t *sess, ogs_pfcp_xact_t *xact,
        ogs_pfcp_session_deletion_request_t *req)
{
    ogs_pfcp_qer_t *qer = NULL;

    ogs_assert(xact);
    ogs_assert(req);

    ogs_debug("Session Deletion Request");

    if (!sess) {
        ogs_error("No Context");
        ogs_pfcp_send_error_message(xact, 0,
                OGS_PFCP_SESSION_DELETION_RESPONSE_TYPE,
                OGS_PFCP_CAUSE_SESSION_CONTEXT_NOT_FOUND, 0);
        return;
    }
    /* The last PFCP session that was associated with an N19mb DL tunnel tells the SMF that it is removed.
     * Basis: 3GPP TS 29.244 V19.6.0, clause 5.34.3.2. */
    upf_n19mb_sess_remove(sess);
    upf_pfcp_send_session_deletion_response(xact, sess);

    ogs_list_for_each(&sess->pfcp.qer_list, qer) {
        upf_metrics_inst_by_dnn_add(sess->apn_dnn,
                UPF_METR_GAUGE_UPF_QOSFLOWS, -1);
    }
    upf_sess_remove(sess);
}

void upf_n4_handle_session_report_response(
        upf_sess_t *sess, ogs_pfcp_xact_t *xact,
        ogs_pfcp_session_report_response_t *rsp)
{
    uint8_t cause_value = 0;
    void *move = upf_smf_set_move_of(xact);
    ogs_pfcp_node_t *answering = xact->node;

    ogs_assert(xact);
    ogs_assert(rsp);

    ogs_pfcp_xact_commit(xact);

    ogs_debug("Session Report Response");

    cause_value = OGS_PFCP_CAUSE_REQUEST_ACCEPTED;

    if (!sess) {
        ogs_warn("No Context");
        cause_value = OGS_PFCP_CAUSE_SESSION_CONTEXT_NOT_FOUND;
    }

    if (rsp->cause.presence) {
        if (rsp->cause.u8 != OGS_PFCP_CAUSE_REQUEST_ACCEPTED) {
            ogs_error("PFCP Cause[%d] : Not Accepted", rsp->cause.u8);
            cause_value = rsp->cause.u8;
        }
    } else {
        ogs_error("No Cause");
        cause_value = OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
    }

    /* the request that moves the session goes on to the entity that the SMF redirects it to */
    if (upf_smf_set_move_answered(move, cause_value, rsp, answering))
        return;

    if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED) {
        ogs_error("Cause request not accepted[%d]", cause_value);
        return;
    } else {
        upf_metrics_inst_global_inc(UPF_METR_GLOB_CTR_SM_N4SESSIONREPORTSUCC);
    }

    /* the (MB-)SMF that took the PFCP session over from another one of its set gives the CP F-SEID it assigned: the session is controlled by it */
    upf_smf_set_session_taken_over(sess, answering, rsp);

}
