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

#include "context.h"
#include "n4-build.h"
#include "n4mb-build.h"
#include "n4mb-ids.h"
#include "mbs-indiv.h"

ogs_pkbuf_t *smf_n4_build_session_establishment_request(
        uint8_t type, smf_sess_t *sess, ogs_pfcp_xact_t *xact)
{
    ogs_pfcp_message_t *pfcp_message = NULL;
    ogs_pfcp_session_establishment_request_t *req = NULL;
    ogs_pkbuf_t *pkbuf = NULL;

    ogs_pfcp_pdr_t *pdr = NULL;
    ogs_pfcp_far_t *far = NULL;
    ogs_pfcp_urr_t *urr = NULL;
    ogs_pfcp_qer_t *qer = NULL;
    int i, rv;

    ogs_pfcp_node_id_t node_id;
    ogs_pfcp_f_seid_t f_seid;
    char apn_dnn[OGS_MAX_DNN_LEN+1];
    ogs_s_nssai_t s_nssai;
    int len;

    smf_ue_t *smf_ue = NULL;
    ogs_pfcp_user_id_t user_id;
    char user_id_buf[sizeof(ogs_pfcp_user_id_t)];

    ogs_debug("Session Establishment Request");
    ogs_assert(sess);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);
    ogs_assert(xact);

    /* a UP function with NSPOC gets the URRs that are for charging marked with ASPOC */
    smf_charging_pause_mark_urrs(sess);

    pfcp_message = ogs_calloc(1, sizeof(*pfcp_message));
    if (!pfcp_message) {
        ogs_error("ogs_calloc() failed");
        return NULL;
    }

    req = &pfcp_message->pfcp_session_establishment_request;

    /* Node ID */
    rv = ogs_pfcp_sockaddr_to_node_id(&node_id, &len);
    if (rv != OGS_OK) {
        ogs_error("ogs_pfcp_sockaddr_to_node_id() failed");
        ogs_free(pfcp_message);
        return NULL;
    }
    req->node_id.presence = 1;
    req->node_id.data = &node_id;
    req->node_id.len = len;

    /* F-SEID */
    rv = ogs_pfcp_sockaddr_to_f_seid(&f_seid, &len);
    if (rv != OGS_OK) {
        ogs_error("ogs_pfcp_sockaddr_to_f_seid() failed");
        ogs_free(pfcp_message);
        return NULL;
    }
    f_seid.seid = htobe64(sess->smf_n4_seid);
    req->cp_f_seid.presence = 1;
    req->cp_f_seid.data = &f_seid;
    req->cp_f_seid.len = len;

    ogs_pfcp_pdrbuf_init();

    /* Create PDR */
    i = 0;
    ogs_list_for_each(&sess->pfcp.pdr_list, pdr) {
        /* The DL PDRs of an MBS session's data go with the MBS Session N4 Control Information, which an association sends. */
        if (pdr->mbs.presence)
            continue;
        ogs_pfcp_build_create_pdr(&req->create_pdr[i], i, pdr);
        i++;
    }

    /* Create FAR */
    i = 0;
    ogs_list_for_each(&sess->pfcp.far_list, far) {
        ogs_pfcp_build_create_far(&req->create_far[i], i, far);
        i++;
    }

    /* Create URR */
    i = 0;
    ogs_list_for_each(&sess->pfcp.urr_list, urr) {
        ogs_pfcp_build_create_urr(&req->create_urr[i], i, urr);
        i++;
    }

    /* Create QER */
    i = 0;
    ogs_list_for_each(&sess->pfcp.qer_list, qer) {
        ogs_pfcp_build_create_qer(&req->create_qer[i], i, qer);
        i++;
    }

    /* Create BAR */
    if (sess->pfcp.bar) {
        ogs_pfcp_build_create_bar(&req->create_bar, sess->pfcp.bar);
    }

    /* PDN Type */
    if (sess->session.session_type) {
        req->pdn_type.presence = 1;
        req->pdn_type.u8 = sess->session.session_type;
    }

    /* User ID */
    memset(&user_id, 0, sizeof(ogs_pfcp_user_id_t));
    if (smf_ue->imsi_len) {
        user_id.imsif = 1;
        user_id.imsi_len = smf_ue->imsi_len;
        ogs_assert(smf_ue->imsi_len <= OGS_MAX_IMSI_LEN);
        memcpy(user_id.imsi, smf_ue->imsi, smf_ue->imsi_len);
    }
    if (smf_ue->imeisv_len) {
        user_id.imeif = 1;
        user_id.imeisv_len = smf_ue->imeisv_len;
        ogs_assert(smf_ue->imeisv_len <= OGS_MAX_IMEISV_LEN);
        memcpy(user_id.imeisv, smf_ue->imeisv, smf_ue->imeisv_len);
    }
    if (smf_ue->msisdn_len) {
        user_id.msisdnf = 1;
        user_id.msisdn_len = smf_ue->msisdn_len;
        ogs_assert(smf_ue->msisdn_len <= OGS_MAX_MSISDN_LEN);
        memcpy(user_id.msisdn, smf_ue->msisdn, smf_ue->msisdn_len);
    }

    if (user_id.flags) {
        ogs_pfcp_build_user_id(
            &req->user_id, &user_id, user_id_buf, sizeof(user_id_buf));
        req->user_id.presence = 1;
    }

    /* APN/DNN */
    len = ogs_fqdn_build(apn_dnn, sess->session.name, strlen(sess->session.name));
    req->apn_dnn.presence = 1;
    req->apn_dnn.len = len;
    req->apn_dnn.data = apn_dnn;

    /* S-NSSAI, with the SD most significant octet first (TS 29.244 clauses 7.1 and 8.2.176) */
    if (!sess->epc) {
        s_nssai.sst = sess->s_nssai.sst;
        s_nssai.sd = ogs_htobe24(sess->s_nssai.sd);
        req->s_nssai.presence = 1;
        req->s_nssai.len = 4;
        req->s_nssai.data = &s_nssai;
    }

    /* the Get Request of the SMF/CUC for the End Station parameters of the CN-TL. Basis: 3GPP TS 29.244 V19.6.0, clause 5.26A.1. */
    if (sess->tsn.get_requested && sess->tsn.request_len > 0) {
        req->tl_container.presence = 1;
        req->tl_container.data = sess->tsn.request;
        req->tl_container.len = sess->tsn.request_len;
    }

    /* Restoration Indication, and the HR-SBO mode of the PDU session */
    if ((xact->create_flags & OGS_PFCP_CREATE_RESTORATION_INDICATION) || sess->hr_sbo_mode) {
        ogs_pfcp_sereq_flags_t sereq_flags;
        sereq_flags.value = 0;

        if (xact->create_flags & OGS_PFCP_CREATE_RESTORATION_INDICATION)
            sereq_flags.restoration_indication = 1;
        /* the V-SMF tells the V-UPF acting as Local PSA that the PDU session works in HR-SBO mode.
         * Basis: 3GPP TS 29.244 V19.6.0, clause 7.5.2.1. */
        if (sess->hr_sbo_mode)
            sereq_flags.hr_sbo_mode = 1;
        req->pfcpsereq_flags.presence = 1;
        req->pfcpsereq_flags.u8 = sereq_flags.value;
    }

    pfcp_message->h.type = type;
    pkbuf = ogs_pfcp_build_msg(pfcp_message);
    ogs_expect(pkbuf);

    ogs_pfcp_pdrbuf_clear();
    ogs_free(pfcp_message);

    return pkbuf;
}

/*
 * The V-SMF tells the V-UPF acting as Local PSA in the VPLMN that the PDU session works in HR-SBO mode, in the PFCPSMReq-Flags.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 7.5.4.1.
 */
static void set_hr_sbo_mode(smf_sess_t *sess, ogs_pfcp_tlv_pfcpsmreq_flags_t *ie)
{
    ogs_pfcp_smreq_flags_t flags;

    if (!sess->hr_sbo_mode)
        return;

    flags.value = ie->presence ? ie->u8 : 0;
    flags.hr_sbo_mode = 1;
    ie->presence = 1;
    ie->u8 = flags.value;
}

ogs_pkbuf_t *smf_n4_build_pdr_to_modify_list(
        uint8_t type, smf_sess_t *sess, ogs_pfcp_xact_t *xact)
{
    ogs_pfcp_pdr_t *pdr = NULL;
    ogs_pfcp_urr_t *urr = NULL;

    ogs_pfcp_message_t *pfcp_message = NULL;
    ogs_pfcp_session_modification_request_t *req = NULL;
    ogs_pkbuf_t *pkbuf = NULL;

    int num_of_remove_pdr = 0;
    int num_of_remove_far = 0;
    int num_of_create_pdr = 0;
    int num_of_create_far = 0;
    int num_of_update_pdr = 0;
    int num_of_update_far = 0;
    int num_of_update_qer = 0;
    int num_of_update_urr = 0;

    uint64_t modify_flags = 0;

    ogs_debug("Session Modification Request");
    ogs_assert(sess);
    ogs_assert(xact);
    modify_flags = xact->modify_flags;
    ogs_assert(modify_flags);

    pfcp_message = ogs_calloc(1, sizeof(*pfcp_message));
    if (!pfcp_message) {
        ogs_error("ogs_calloc() failed");
        return NULL;
    }

    req = &pfcp_message->pfcp_session_modification_request;

    if (modify_flags & OGS_PFCP_MODIFY_CREATE) {
        ogs_pfcp_pdrbuf_init();
    }

    ogs_list_for_each_entry(&sess->pdr_to_modify_list, pdr, to_modify_node) {
        ogs_pfcp_far_t *far = pdr->far;
        ogs_assert(far);

        if (((modify_flags &
              (OGS_PFCP_MODIFY_DL_ONLY|
               OGS_PFCP_MODIFY_UL_ONLY|
               OGS_PFCP_MODIFY_INDIRECT)) == 0) ||

            ((modify_flags & OGS_PFCP_MODIFY_DL_ONLY) &&
             (pdr->src_if == OGS_PFCP_INTERFACE_CORE) &&
             (far->dst_if == OGS_PFCP_INTERFACE_ACCESS)) ||

            ((modify_flags & OGS_PFCP_MODIFY_UL_ONLY) &&
             (pdr->src_if == OGS_PFCP_INTERFACE_ACCESS) &&
             (far->dst_if == OGS_PFCP_INTERFACE_CORE)) ||

            ((modify_flags & OGS_PFCP_MODIFY_INDIRECT) &&
             (pdr->src_if == OGS_PFCP_INTERFACE_ACCESS) &&
             (far->dst_if == OGS_PFCP_INTERFACE_ACCESS))) {

            if (modify_flags & OGS_PFCP_MODIFY_REMOVE) {
                ogs_pfcp_tlv_remove_pdr_t *remove_pdr = NULL;
                ogs_pfcp_tlv_remove_far_t *remove_far = NULL;

                remove_pdr = &req->remove_pdr[num_of_remove_pdr];
                remove_pdr->presence = 1;
                remove_pdr->pdr_id.presence = 1;
                remove_pdr->pdr_id.u16 = pdr->id;
                num_of_remove_pdr++;

                remove_far = &req->remove_far[num_of_remove_far];
                remove_far->presence = 1;
                remove_far->far_id.presence = 1;
                remove_far->far_id.u32 = far->id;
                num_of_remove_far++;
            } else if (modify_flags & OGS_PFCP_MODIFY_CREATE) {
                ogs_pfcp_build_create_pdr(
                        &req->create_pdr[num_of_create_pdr],
                        num_of_create_pdr, pdr);
                num_of_create_pdr++;

                ogs_list_add(&xact->pdr_to_create_list, &pdr->to_create_node);

                ogs_pfcp_build_create_far(
                        &req->create_far[num_of_create_far],
                        num_of_create_far, far);

                num_of_create_far++;
            }

            if (modify_flags & OGS_PFCP_MODIFY_DEACTIVATE) {
                ogs_pfcp_build_update_far_deactivate(
                        &req->update_far[num_of_update_far],
                        num_of_update_far, far);
                num_of_update_far++;
            } else if (modify_flags & OGS_PFCP_MODIFY_ACTIVATE) {
                if (far->apply_action & OGS_PFCP_APPLY_ACTION_FORW) {

                    if (modify_flags & OGS_PFCP_MODIFY_END_MARKER) {
                        far->smreq_flags.send_end_marker_packets = 1;
                    }

                    ogs_pfcp_build_update_far_activate(
                            &req->update_far[num_of_update_far],
                            num_of_update_far, far);

                    /* Clear all FAR flags */
                    far->smreq_flags.value = 0;

                    num_of_update_far++;
                }
            }

            if (modify_flags &
                    (OGS_PFCP_MODIFY_TFT_NEW|OGS_PFCP_MODIFY_TFT_ADD|
                     OGS_PFCP_MODIFY_TFT_REPLACE|OGS_PFCP_MODIFY_TFT_DELETE|
                     OGS_PFCP_MODIFY_EPC_TFT_UPDATE|
                     OGS_PFCP_MODIFY_OUTER_HEADER_REMOVAL)) {
                /* Update PDR */
                ogs_pfcp_build_update_pdr(
                        &req->update_pdr[num_of_update_pdr],
                        num_of_update_pdr, pdr, modify_flags);
                num_of_update_pdr++;
            }
            if (modify_flags &
                    (OGS_PFCP_MODIFY_QOS_MODIFY|
                     OGS_PFCP_MODIFY_EPC_QOS_UPDATE)) {
                /* Update QER */
                if (pdr->qer) {
                    ogs_pfcp_build_update_qer(
                            &req->update_qer[num_of_update_qer],
                            num_of_update_qer, pdr->qer, modify_flags);
                    num_of_update_qer++;
                }
            }
        }
    }

    if (modify_flags &
            (OGS_PFCP_MODIFY_URR_MEAS_METHOD|
             OGS_PFCP_MODIFY_URR_REPORT_TRIGGER|
             OGS_PFCP_MODIFY_URR_VOLUME_THRESH|
             OGS_PFCP_MODIFY_URR_VOLUME_QUOTA|
             OGS_PFCP_MODIFY_URR_TIME_THRESH|
             OGS_PFCP_MODIFY_URR_TIME_QUOTA|
             OGS_PFCP_MODIFY_URR_QUOTA_VALIDITY_TIME)) {
        /* Update URR */
        ogs_list_for_each(&sess->pfcp.urr_list, urr) {
            ogs_pfcp_build_update_urr(
                    &req->update_urr[num_of_update_urr],
                    num_of_update_urr, urr, modify_flags);
            num_of_update_urr++;
        }
    }
    ogs_assert(num_of_remove_pdr + num_of_remove_far + num_of_create_pdr +
            num_of_create_far + num_of_update_pdr + num_of_update_far +
            num_of_update_qer + num_of_update_urr);

    set_hr_sbo_mode(sess, &req->pfcpsmreq_flags);
    pfcp_message->h.type = type;
    pkbuf = ogs_pfcp_build_msg(pfcp_message);
    ogs_expect(pkbuf);

    if (modify_flags & OGS_PFCP_MODIFY_CREATE) {
        ogs_pfcp_pdrbuf_clear();
    }

    ogs_free(pfcp_message);

    return pkbuf;
}

ogs_pkbuf_t *smf_n4_build_qos_flow_to_modify_list(
        uint8_t type, smf_sess_t *sess, ogs_pfcp_xact_t *xact)
{
    ogs_pfcp_message_t *pfcp_message = NULL;
    ogs_pfcp_session_modification_request_t *req = NULL;
    ogs_pkbuf_t *pkbuf = NULL;

    smf_bearer_t *qos_flow = NULL;

    int num_of_remove_pdr = 0;
    int num_of_remove_far = 0;
    int num_of_remove_qer = 0;
    int num_of_remove_urr = 0;
    int num_of_create_pdr = 0;
    int num_of_create_far = 0;
    int num_of_create_qer = 0;
    int num_of_create_urr = 0;
    int num_of_update_pdr = 0;
    int num_of_update_far = 0;
    int num_of_update_qer = 0;
    int num_of_update_urr = 0;

    uint64_t modify_flags = 0;

    ogs_debug("Bearer Modification Request");

    ogs_assert(sess);
    ogs_assert(xact);
    modify_flags = xact->modify_flags;
    ogs_assert(modify_flags);

    pfcp_message = ogs_calloc(1, sizeof(*pfcp_message));
    if (!pfcp_message) {
        ogs_error("ogs_calloc() failed");
        return NULL;
    }

    req = &pfcp_message->pfcp_session_modification_request;

    if (modify_flags &
            (OGS_PFCP_MODIFY_CREATE|
             OGS_PFCP_MODIFY_TFT_NEW|OGS_PFCP_MODIFY_TFT_ADD|
             OGS_PFCP_MODIFY_TFT_REPLACE|OGS_PFCP_MODIFY_TFT_DELETE|
             OGS_PFCP_MODIFY_EPC_TFT_UPDATE|
             OGS_PFCP_MODIFY_OUTER_HEADER_REMOVAL)) {
        ogs_pfcp_pdrbuf_init();
    }

    ogs_list_for_each_entry(
            &sess->qos_flow_to_modify_list, qos_flow, to_modify_node) {

        if (modify_flags & OGS_PFCP_MODIFY_REMOVE) {
            /* Remove PDR */
            if ((modify_flags & OGS_PFCP_MODIFY_UL_ONLY) == 0 &&
                qos_flow->dl_pdr) {
                ogs_pfcp_tlv_remove_pdr_t *message =
                    &req->remove_pdr[num_of_remove_pdr];

                message->presence = 1;
                message->pdr_id.presence = 1;
                message->pdr_id.u16 = qos_flow->dl_pdr->id;
                num_of_remove_pdr++;
            }
            if ((modify_flags & OGS_PFCP_MODIFY_DL_ONLY) == 0 &&
                qos_flow->ul_pdr) {
                ogs_pfcp_tlv_remove_pdr_t *message =
                    &req->remove_pdr[num_of_remove_pdr];

                message->presence = 1;
                message->pdr_id.presence = 1;
                message->pdr_id.u16 = qos_flow->ul_pdr->id;
                num_of_remove_pdr++;
            }

            /* Remove FAR */
            if ((modify_flags & OGS_PFCP_MODIFY_UL_ONLY) == 0 &&
                qos_flow->dl_far) {
                ogs_pfcp_tlv_remove_far_t *message =
                    &req->remove_far[num_of_remove_far];

                message->presence = 1;
                message->far_id.presence = 1;
                message->far_id.u32 = qos_flow->dl_far->id;
                num_of_remove_far++;
            }
            if ((modify_flags & OGS_PFCP_MODIFY_DL_ONLY) == 0 &&
                qos_flow->ul_far) {
                ogs_pfcp_tlv_remove_far_t *message =
                    &req->remove_far[num_of_remove_far];

                message->presence = 1;
                message->far_id.presence = 1;
                message->far_id.u32 = qos_flow->ul_far->id;
                num_of_remove_far++;
            }

            /* Remove QER */
            if (qos_flow->qer) {
                ogs_pfcp_tlv_remove_qer_t *message =
                    &req->remove_qer[num_of_remove_qer];

                message->presence = 1;
                message->qer_id.presence = 1;
                message->qer_id.u32 = qos_flow->qer->id;
                num_of_remove_qer++;
            }

            /* Remove URR */
            if (qos_flow->urr) {
                ogs_pfcp_tlv_remove_urr_t *message =
                    &req->remove_urr[num_of_remove_urr];

                message->presence = 1;
                message->urr_id.presence = 1;
                message->urr_id.u32 = qos_flow->urr->id;
                num_of_remove_urr++;
            }

        } else if (modify_flags & OGS_PFCP_MODIFY_CREATE) {
            /* Create PDR */
            if ((modify_flags & OGS_PFCP_MODIFY_UL_ONLY) == 0 &&
                qos_flow->dl_pdr) {
                ogs_pfcp_build_create_pdr(
                        &req->create_pdr[num_of_create_pdr],
                        num_of_create_pdr, qos_flow->dl_pdr);
                num_of_create_pdr++;

                ogs_list_add(&xact->pdr_to_create_list,
                                &qos_flow->dl_pdr->to_create_node);
            }
            if ((modify_flags & OGS_PFCP_MODIFY_DL_ONLY) == 0 &&
                qos_flow->ul_pdr) {
                ogs_pfcp_build_create_pdr(
                        &req->create_pdr[num_of_create_pdr],
                        num_of_create_pdr, qos_flow->ul_pdr);
                num_of_create_pdr++;

                ogs_list_add(&xact->pdr_to_create_list,
                                &qos_flow->ul_pdr->to_create_node);
            }

            /* Create FAR */
            if ((modify_flags & OGS_PFCP_MODIFY_UL_ONLY) == 0 &&
                qos_flow->dl_far) {
                ogs_pfcp_build_create_far(
                        &req->create_far[num_of_create_far],
                        num_of_create_far, qos_flow->dl_far);
                num_of_create_far++;
            }
            if ((modify_flags & OGS_PFCP_MODIFY_DL_ONLY) == 0 &&
                qos_flow->ul_far) {
                ogs_pfcp_build_create_far(
                        &req->create_far[num_of_create_far],
                        num_of_create_far, qos_flow->ul_far);
                num_of_create_far++;
            }

            /* Create QER */
            if (qos_flow->qer) {
                ogs_pfcp_build_create_qer(
                        &req->create_qer[num_of_create_qer],
                        num_of_create_qer, qos_flow->qer);
                num_of_create_qer++;
            }

            /* Create URR */
            if (qos_flow->urr) {
                ogs_pfcp_build_create_urr(
                        &req->create_urr[num_of_create_urr],
                        num_of_create_urr, qos_flow->urr);
                num_of_create_urr++;
            }

            /* Create the URRs of the usage monitoring instances that the PDRs refer to and that the UP function does not have yet */
            if (qos_flow->dl_pdr) {
                int k, um;

                for (k = 0; k < qos_flow->dl_pdr->num_of_urr; k++) {
                    ogs_pfcp_urr_t *um_urr = qos_flow->dl_pdr->urr[k];

                    if (um_urr == qos_flow->urr) continue;
                    um = smf_um_find_by_urr(sess, um_urr->id);
                    if (um < 0 || sess->policy.um[um].created) continue;
                    if (num_of_create_urr >= OGS_ARRAY_SIZE(req->create_urr)) break;
                    ogs_pfcp_build_create_urr(
                            &req->create_urr[num_of_create_urr],
                            num_of_create_urr, um_urr);
                    num_of_create_urr++;
                    sess->policy.um[um].created = true;
                    sess->policy.um[um].update_pending = false;
                }
            }
        }

        if (modify_flags & OGS_PFCP_MODIFY_DEACTIVATE) {
            if ((modify_flags & OGS_PFCP_MODIFY_UL_ONLY) == 0 &&
                qos_flow->dl_far) {
                ogs_pfcp_build_update_far_deactivate(
                        &req->update_far[num_of_update_far],
                        num_of_update_far, qos_flow->dl_far);
                num_of_update_far++;
            }
            if ((modify_flags & OGS_PFCP_MODIFY_DL_ONLY) == 0 &&
                qos_flow->ul_far) {
                ogs_pfcp_build_update_far_deactivate(
                        &req->update_far[num_of_update_far],
                        num_of_update_far, qos_flow->ul_far);
                num_of_update_far++;
            }
        } else if (modify_flags & OGS_PFCP_MODIFY_ACTIVATE) {
            if ((modify_flags & OGS_PFCP_MODIFY_UL_ONLY) == 0 &&
                qos_flow->dl_far) {
                if (qos_flow->dl_far->apply_action &
                        OGS_PFCP_APPLY_ACTION_FORW) {

                    if (modify_flags & OGS_PFCP_MODIFY_END_MARKER) {
                        qos_flow->dl_far->
                            smreq_flags.send_end_marker_packets = 1;
                    }

                    ogs_pfcp_build_update_far_activate(
                            &req->update_far[num_of_update_far],
                            num_of_update_far, qos_flow->dl_far);
                    num_of_update_far++;

                    /* Clear all FAR flags */
                    qos_flow->dl_far->smreq_flags.value = 0;
                }
            }
            if ((modify_flags & OGS_PFCP_MODIFY_DL_ONLY) == 0 &&
                qos_flow->ul_far) {
                if (qos_flow->ul_far->apply_action &
                        OGS_PFCP_APPLY_ACTION_FORW) {

                    if (modify_flags & OGS_PFCP_MODIFY_END_MARKER) {
                        qos_flow->ul_far->
                            smreq_flags.send_end_marker_packets = 1;
                    }

                    ogs_pfcp_build_update_far_activate(
                            &req->update_far[num_of_update_far],
                            num_of_update_far, qos_flow->ul_far);
                    num_of_update_far++;

                    /* Clear all FAR flags */
                    qos_flow->ul_far->smreq_flags.value = 0;
                }
            }
        }

        if (modify_flags &
                (OGS_PFCP_MODIFY_TFT_NEW|OGS_PFCP_MODIFY_TFT_ADD|
                 OGS_PFCP_MODIFY_TFT_REPLACE|OGS_PFCP_MODIFY_TFT_DELETE|
                 OGS_PFCP_MODIFY_EPC_TFT_UPDATE|
                 OGS_PFCP_MODIFY_OUTER_HEADER_REMOVAL)) {
            /* Update PDR */
            if ((modify_flags & OGS_PFCP_MODIFY_UL_ONLY) == 0 &&
                qos_flow->dl_pdr) {
                ogs_pfcp_build_update_pdr(
                        &req->update_pdr[num_of_update_pdr],
                        num_of_update_pdr, qos_flow->dl_pdr, modify_flags);
                num_of_update_pdr++;
            }
            if ((modify_flags & OGS_PFCP_MODIFY_DL_ONLY) == 0 &&
                qos_flow->ul_pdr) {
                ogs_pfcp_build_update_pdr(
                        &req->update_pdr[num_of_update_pdr],
                        num_of_update_pdr, qos_flow->ul_pdr, modify_flags);
                num_of_update_pdr++;
            }
        }
        if (modify_flags &
                (OGS_PFCP_MODIFY_QOS_MODIFY|
                 OGS_PFCP_MODIFY_EPC_QOS_UPDATE)) {
            /* Update QER */
            if (qos_flow->qer) {
                ogs_pfcp_build_update_qer(
                        &req->update_qer[num_of_update_qer],
                        num_of_update_qer, qos_flow->qer, modify_flags);
                num_of_update_qer++;
            }
        }
        if (modify_flags &
                (OGS_PFCP_MODIFY_URR_MEAS_METHOD|
                 OGS_PFCP_MODIFY_URR_REPORT_TRIGGER|
                 OGS_PFCP_MODIFY_URR_VOLUME_THRESH|
                 OGS_PFCP_MODIFY_URR_VOLUME_QUOTA|
                 OGS_PFCP_MODIFY_URR_TIME_THRESH|
                 OGS_PFCP_MODIFY_URR_TIME_QUOTA|
                 OGS_PFCP_MODIFY_URR_QUOTA_VALIDITY_TIME)) {
            /* Update URR */
            if (qos_flow->urr) {
                ogs_pfcp_build_update_urr(
                        &req->update_urr[num_of_update_urr],
                        num_of_update_urr, qos_flow->urr, modify_flags);
                num_of_update_urr++;
            }
        }
    }

    ogs_assert(num_of_remove_pdr + num_of_remove_far + num_of_remove_qer +
            num_of_remove_urr + num_of_create_pdr + num_of_create_far +
            num_of_create_qer + num_of_create_urr + num_of_update_pdr +
            num_of_update_far + num_of_update_qer + num_of_update_urr);

    set_hr_sbo_mode(sess, &req->pfcpsmreq_flags);
    pfcp_message->h.type = type;
    pkbuf = ogs_pfcp_build_msg(pfcp_message);
    ogs_expect(pkbuf);

    if (modify_flags &
            (OGS_PFCP_MODIFY_CREATE|
             OGS_PFCP_MODIFY_TFT_NEW|OGS_PFCP_MODIFY_TFT_ADD|
             OGS_PFCP_MODIFY_TFT_REPLACE|OGS_PFCP_MODIFY_TFT_DELETE|
             OGS_PFCP_MODIFY_EPC_TFT_UPDATE|
             OGS_PFCP_MODIFY_OUTER_HEADER_REMOVAL)) {
        ogs_pfcp_pdrbuf_clear();
    }

    ogs_free(pfcp_message);

    return pkbuf;
}

/*
 * The S-NSSAI of the PDU session changed after the UP function was given the first one: a request that has the S-NSSAI IE alone.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 7.5.4.1.
 */
ogs_pkbuf_t *smf_n4_build_s_nssai_update_request(
        uint8_t type, smf_sess_t *sess, ogs_pfcp_xact_t *xact)
{
    ogs_pfcp_message_t *pfcp_message = NULL;
    ogs_pfcp_session_modification_request_t *req = NULL;
    ogs_pkbuf_t *pkbuf = NULL;
    ogs_s_nssai_t s_nssai;

    ogs_assert(sess);
    ogs_assert(xact);

    pfcp_message = ogs_calloc(1, sizeof(*pfcp_message));
    if (!pfcp_message) {
        ogs_error("ogs_calloc() failed");
        return NULL;
    }
    req = &pfcp_message->pfcp_session_modification_request;

    /* the SD with its most significant octet first (TS 29.244 clauses 7.1 and 8.2.176), as in the establishment */
    s_nssai.sst = sess->s_nssai.sst;
    s_nssai.sd = ogs_htobe24(sess->s_nssai.sd);
    req->s_nssai.presence = 1;
    req->s_nssai.len = 4;
    req->s_nssai.data = &s_nssai;

    pfcp_message->h.type = type;
    pkbuf = ogs_pfcp_build_msg(pfcp_message);
    ogs_expect(pkbuf);
    ogs_free(pfcp_message);

    return pkbuf;
}

/*
 * The pause of charging starts (SUMPC) or stops (RUMUC): a request that has the PFCPSMReq-Flags IE alone.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 7.5.4.1.
 */
ogs_pkbuf_t *smf_n4_build_charging_pause_request(
        uint8_t type, smf_sess_t *sess, ogs_pfcp_xact_t *xact)
{
    ogs_pfcp_message_t *pfcp_message = NULL;
    ogs_pfcp_session_modification_request_t *req = NULL;
    ogs_pfcp_smreq_flags_t smreq_flags;
    ogs_pkbuf_t *pkbuf = NULL;

    ogs_assert(sess);
    ogs_assert(xact);

    pfcp_message = ogs_calloc(1, sizeof(*pfcp_message));
    if (!pfcp_message) {
        ogs_error("ogs_calloc() failed");
        return NULL;
    }
    req = &pfcp_message->pfcp_session_modification_request;

    smreq_flags.value = 0;
    if (sess->charging_paused)
        smreq_flags.stop_of_usage_measurement_to_pause_charging = 1;
    else
        smreq_flags.resume_of_usage_measurement_to_un_pause_of_charging = 1;
    req->pfcpsmreq_flags.presence = 1;
    req->pfcpsmreq_flags.u8 = smreq_flags.value;

    pfcp_message->h.type = type;
    pkbuf = ogs_pfcp_build_msg(pfcp_message);
    ogs_expect(pkbuf);
    ogs_free(pfcp_message);

    return pkbuf;
}

/*
 * A TL-Container IE with the Set Request that the SMF/CUC has pending for the CN-TL.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 5.26A.1.
 */
ogs_pkbuf_t *smf_n4_build_tl_container_request(
        uint8_t type, smf_sess_t *sess, ogs_pfcp_xact_t *xact)
{
    ogs_pfcp_message_t *pfcp_message = NULL;
    ogs_pfcp_session_modification_request_t *req = NULL;
    ogs_pkbuf_t *pkbuf = NULL;

    ogs_assert(sess);
    ogs_assert(xact);
    ogs_assert(sess->tsn.request_len > 0);

    pfcp_message = ogs_calloc(1, sizeof(*pfcp_message));
    if (!pfcp_message) {
        ogs_error("ogs_calloc() failed");
        return NULL;
    }
    req = &pfcp_message->pfcp_session_modification_request;

    req->tl_container.presence = 1;
    req->tl_container.data = sess->tsn.request;
    req->tl_container.len = sess->tsn.request_len;

    pfcp_message->h.type = type;
    pkbuf = ogs_pfcp_build_msg(pfcp_message);
    ogs_expect(pkbuf);
    ogs_free(pfcp_message);

    return pkbuf;
}

/*
 * The UMIC of the PCF in the TSC Management Information IE.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 5.26.3.1.
 */
ogs_pkbuf_t *smf_n4_build_umic_request(
        uint8_t type, smf_sess_t *sess, ogs_pfcp_xact_t *xact)
{
    ogs_pfcp_message_t *pfcp_message = NULL;
    ogs_pfcp_session_modification_request_t *req = NULL;
    ogs_pkbuf_t *pkbuf = NULL;

    ogs_assert(sess);
    ogs_assert(xact);
    ogs_assert(sess->umic.request && sess->umic.request_len > 0);

    pfcp_message = ogs_calloc(1, sizeof(*pfcp_message));
    if (!pfcp_message) {
        ogs_error("ogs_calloc() failed");
        return NULL;
    }
    req = &pfcp_message->pfcp_session_modification_request;

    req->tsc_management_information.presence = 1;
    req->tsc_management_information.user_plane_node_management_information_container.presence = 1;
    req->tsc_management_information.user_plane_node_management_information_container.data = sess->umic.request;
    req->tsc_management_information.user_plane_node_management_information_container.len = sess->umic.request_len;

    pfcp_message->h.type = type;
    pkbuf = ogs_pfcp_build_msg(pfcp_message);
    ogs_expect(pkbuf);
    ogs_free(pfcp_message);

    return pkbuf;
}

/*
 * The usage monitoring control instances of the PCF (TS 29.512 V19.7.0 clause 4.2.4.10) at the UP function: Create URR for an
 * instance it does not have, Update PDR for the PDRs that report to it, Update URR for new thresholds, and Query URR (one in a
 * message) when the PCF asks for the usage (TS 29.244 clause 7.5.4.4).
 */
ogs_pkbuf_t *smf_n4_build_usage_monitoring_request(
        uint8_t type, smf_sess_t *sess, ogs_pfcp_xact_t *xact)
{
    ogs_pfcp_message_t *pfcp_message = NULL;
    ogs_pfcp_session_modification_request_t *req = NULL;
    ogs_pkbuf_t *pkbuf = NULL;
    ogs_pfcp_pdr_t *pdr = NULL;
    int i, n_create = 0, n_update_urr = 0, n_update_pdr = 0;
    bool queried = false;

    ogs_assert(sess);
    ogs_assert(xact);

    pfcp_message = ogs_calloc(1, sizeof(*pfcp_message));
    if (!pfcp_message) {
        ogs_error("ogs_calloc() failed");
        return NULL;
    }
    req = &pfcp_message->pfcp_session_modification_request;

    for (i = 0; i < sess->policy.num_of_um; i++) {
        ogs_pfcp_urr_t *urr = sess->policy.um[i].urr;

        if (!urr) continue;

        if (!sess->policy.um[i].created) {
            if (n_create < OGS_ARRAY_SIZE(req->create_urr)) {
                ogs_pfcp_build_create_urr(&req->create_urr[n_create], n_create, urr);
                n_create++;
                sess->policy.um[i].created = true;
                sess->policy.um[i].update_pending = false;
                sess->policy.um[i].pdr_pending = true;
            }
        } else if (sess->policy.um[i].update_pending) {
            if (n_update_urr < OGS_ARRAY_SIZE(req->update_urr)) {
                ogs_pfcp_build_update_urr(&req->update_urr[n_update_urr], n_update_urr, urr,
                        OGS_PFCP_MODIFY_URR_REPORT_TRIGGER|OGS_PFCP_MODIFY_URR_VOLUME_THRESH|OGS_PFCP_MODIFY_URR_TIME_THRESH);
                n_update_urr++;
            }
            sess->policy.um[i].update_pending = false;
        }

        if (sess->policy.um[i].pdr_pending) {
            ogs_list_for_each(&sess->pfcp.pdr_list, pdr) {
                int k;

                for (k = 0; k < pdr->num_of_urr; k++) {
                    if (pdr->urr[k] == urr && n_update_pdr < OGS_ARRAY_SIZE(req->update_pdr)) {
                        ogs_pfcp_build_update_pdr(&req->update_pdr[n_update_pdr], n_update_pdr, pdr, OGS_PFCP_MODIFY_PDR_URR);
                        n_update_pdr++;
                        break;
                    }
                }
            }
            sess->policy.um[i].pdr_pending = false;
        }

        if (sess->policy.um[i].query_pending && !queried && sess->policy.um[i].created) {
            req->query_urr[0].presence = 1;
            req->query_urr[0].urr_id.presence = 1;
            req->query_urr[0].urr_id.u32 = urr->id;
            sess->policy.um[i].query_pending = false;
            sess->policy.um[i].query_inflight = true;
            queried = true;
        }
    }

    ogs_assert(n_create + n_update_urr + n_update_pdr + (queried ? 1 : 0));

    pfcp_message->h.type = type;
    pkbuf = ogs_pfcp_build_msg(pfcp_message);
    ogs_expect(pkbuf);
    ogs_free(pfcp_message);

    return pkbuf;
}

/*
 * The Session Reporting Rule of the QoS monitoring of one flow (xact->data is the id of the flow): Create SRR the first time, Update SRR
 * when the monitoring changes, Remove SRR when it ends (TS 29.244 V19.6.0 clause 5.39.2). The SRR ID is the QFI.
 */
ogs_pkbuf_t *smf_n4_build_qos_monitoring_request(
        uint8_t type, smf_sess_t *sess, ogs_pfcp_xact_t *xact)
{
    ogs_pfcp_message_t *pfcp_message = NULL;
    ogs_pfcp_session_modification_request_t *req = NULL;
    ogs_pkbuf_t *pkbuf = NULL;
    smf_bearer_t *qos_flow = NULL;
    ogs_pfcp_srr_t *srr = NULL;
    uint8_t control_buf[128];

    ogs_assert(sess);
    ogs_assert(xact);
    qos_flow = smf_qos_flow_find_by_id(OGS_POINTER_TO_UINT(xact->data));
    if (!qos_flow) {
        ogs_error("No QoS flow for the QoS monitoring");
        return NULL;
    }

    pfcp_message = ogs_calloc(1, sizeof(*pfcp_message));
    if (!pfcp_message) {
        ogs_error("ogs_calloc() failed");
        return NULL;
    }
    req = &pfcp_message->pfcp_session_modification_request;

    srr = ogs_pfcp_srr_find_or_add(&sess->pfcp, qos_flow->qfi);
    ogs_assert(srr);

    if (qos_flow->qos_mon.presence) {
        srr->qos_monitoring_presence = true;
        memcpy(&srr->qos_monitoring, &qos_flow->qos_mon.control, sizeof(srr->qos_monitoring));
        if (!qos_flow->qos_mon.created) {
            ogs_pfcp_build_create_srr(&req->create_srr, srr, control_buf, sizeof(control_buf));
            qos_flow->qos_mon.created = true;
        } else {
            ogs_pfcp_build_update_srr(&req->update_srr, srr, control_buf, sizeof(control_buf));
        }
    } else {
        ogs_pfcp_build_remove_srr(&req->remove_srr, srr);
        qos_flow->qos_mon.created = false;
    }
    qos_flow->qos_mon.to_send = false;

    pfcp_message->h.type = type;
    pkbuf = ogs_pfcp_build_msg(pfcp_message);
    ogs_expect(pkbuf);
    ogs_free(pfcp_message);

    if (!qos_flow->qos_mon.presence)
        ogs_pfcp_srr_remove(srr);

    return pkbuf;
}

/* Update QER with the ECN marking for L4S of the QoS flow alone (TS 29.244 V19.6.0 clause 5.38.1) */
ogs_pkbuf_t *smf_n4_build_l4s_request(
        uint8_t type, smf_sess_t *sess, ogs_pfcp_xact_t *xact)
{
    ogs_pfcp_message_t *pfcp_message = NULL;
    ogs_pfcp_session_modification_request_t *req = NULL;
    ogs_pkbuf_t *pkbuf = NULL;
    smf_bearer_t *qos_flow = NULL;

    ogs_assert(sess);
    ogs_assert(xact);
    qos_flow = smf_qos_flow_find_by_id(OGS_POINTER_TO_UINT(xact->data));
    if (!qos_flow || !qos_flow->qer) {
        ogs_error("No QoS flow for the ECN marking for L4S");
        return NULL;
    }

    pfcp_message = ogs_calloc(1, sizeof(*pfcp_message));
    if (!pfcp_message) {
        ogs_error("ogs_calloc() failed");
        return NULL;
    }
    req = &pfcp_message->pfcp_session_modification_request;
    ogs_pfcp_build_update_qer(&req->update_qer[0], 0, qos_flow->qer, OGS_PFCP_MODIFY_QOS_MODIFY);
    ogs_pfcp_pdrbuf_init();
    /* the Protocol Description of the traffic with the SDF filters of the DL PDR, which an Update PDR with a PDI replaces (TS 29.244 V19.6.0 clause 5.38.3) */
    if (qos_flow->dl_pdr && qos_flow->dl_pdr->protocol_description.presence)
        ogs_pfcp_build_update_pdr(&req->update_pdr[0], 0, qos_flow->dl_pdr, OGS_PFCP_MODIFY_TFT_REPLACE|OGS_PFCP_MODIFY_PDR_PROTO_DESC);

    pfcp_message->h.type = type;
    pkbuf = ogs_pfcp_build_msg(pfcp_message);
    ogs_expect(pkbuf);
    ogs_pfcp_pdrbuf_clear();
    ogs_free(pfcp_message);

    return pkbuf;
}

/*
 * The PDU session is associated with a multicast MBS session, or dissociated from it (5GC Individual MBS traffic delivery): the
 * MBS Session N4 Control Information and the DL PDRs for the data of the session; or the removal of these PDRs. The MBS session is the one
 * of the transaction's data, the operation its modify flag.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 5.34.3.2.
 */
ogs_pkbuf_t *smf_n4_build_mbs_association_request(
        uint8_t type, smf_sess_t *sess, ogs_pfcp_xact_t *xact)
{
    ogs_pfcp_message_t *pfcp_message = NULL;
    ogs_pfcp_session_modification_request_t *req = NULL;
    ogs_pkbuf_t *pkbuf = NULL;
    smf_mbs_sess_t *mbs_sess = NULL;
    ogs_pfcp_pdr_t *pdrs[OGS_MAX_NUM_OF_PDR];
    ogs_pfcp_urr_t *urr = NULL;
    ogs_pfcp_far_t *far = NULL;
    ogs_pfcp_mbs_session_n4_ctrl_t ctrl;
    bool associate, transport;
    int i, k, n;

    ogs_assert(sess);
    ogs_assert(xact);

    associate = (xact->modify_flags & OGS_PFCP_MODIFY_MBS_ASSOCIATE) != 0;
    transport = (xact->modify_flags & OGS_PFCP_MODIFY_MBS_TRANSPORT) != 0;
    mbs_sess = smf_mbs_sess_find_by_id(OGS_POINTER_TO_UINT(xact->data));
    if (!mbs_sess) {
        ogs_error("No MBS session for the PFCP request that associates the PDU session with it");
        return NULL;
    }

    pfcp_message = ogs_calloc(1, sizeof(*pfcp_message));
    if (!pfcp_message) {
        ogs_error("ogs_calloc() failed");
        return NULL;
    }
    req = &pfcp_message->pfcp_session_modification_request;

    if (transport) {
        /* The UPF is told to use the new Low Layer Source Specific Multicast address and C-TEID that the MB-UPF allocated: the DL PDRs are
         * there already, and only the control information goes. Basis: 3GPP TS 29.244 V19.6.0, clause 5.34.3.2. */
        n = smf_mbs_indiv_find_pdrs(sess, mbs_sess, pdrs, OGS_ARRAY_SIZE(pdrs));
        if (n <= 0) {
            ogs_error("The DL PDRs for the data of MBS session[%d] are not in the PFCP session", mbs_sess->index);
            ogs_free(pfcp_message);
            return NULL;
        }
        memset(&ctrl, 0, sizeof(ctrl));
        ctrl.id_len = pdrs[0]->mbs.id_len;
        memcpy(ctrl.id, pdrs[0]->mbs.id, ctrl.id_len);
        if (pdrs[0]->mbs.area_session_id_presence) {
            ctrl.area_session_id_presence = true;
            ctrl.area_session_id[0] = pdrs[0]->mbs.area_session_id >> 8;
            ctrl.area_session_id[1] = pdrs[0]->mbs.area_session_id & 0xff;
        }
        ctrl.multicast_transport_information_presence = true;
        smf_n4mb_fill_multicast_transport_information(mbs_sess, &ctrl.multicast_transport_information);
        ogs_pfcp_pdrbuf_init();
        ogs_pfcp_build_mbs_session_n4_control_information(&req->mbs_session_n4_control_information[0], &ctrl);
    } else if (associate) {
        n = smf_mbs_indiv_create_pdrs(sess, mbs_sess, pdrs,
                ogs_min(OGS_ARRAY_SIZE(pdrs), OGS_ARRAY_SIZE(req->create_pdr)));
        if (n <= 0) {
            ogs_error("The DL PDRs for the data of MBS session[%d] could not be created", mbs_sess->index);
            ogs_free(pfcp_message);
            return NULL;
        }

        memset(&ctrl, 0, sizeof(ctrl));
        ctrl.id_len = pdrs[0]->mbs.id_len;
        memcpy(ctrl.id, pdrs[0]->mbs.id, ctrl.id_len);
        if (pdrs[0]->mbs.area_session_id_presence) {
            ctrl.area_session_id_presence = true;
            ctrl.area_session_id[0] = pdrs[0]->mbs.area_session_id >> 8;
            ctrl.area_session_id[1] = pdrs[0]->mbs.area_session_id & 0xff;
        }
        /* The UPF is given the LL SSM and the C-TEID when the data comes by multicast transport */
        if (smf_mbs_indiv_multicast_transport(mbs_sess)) {
            ctrl.multicast_transport_information_presence = true;
            smf_n4mb_fill_multicast_transport_information(mbs_sess, &ctrl.multicast_transport_information);
        }

        ogs_pfcp_pdrbuf_init();
        for (i = 0; i < n; i++)
            ogs_pfcp_build_create_pdr(&req->create_pdr[i], i, pdrs[i]);
        /* The QER of each associated QoS flow, the one with its QFI that the DL PDR of the multicast QoS flow has.
         * Basis: 3GPP TS 29.244 V19.6.0, clause 5.34.3.2. */
        for (i = 0, k = 0; i < n; i++) {
            ogs_pfcp_qer_t *qer = smf_mbs_indiv_own_qer(sess, pdrs[i]);

            if (qer && k < OGS_ARRAY_SIZE(req->create_qer)) {
                ogs_pfcp_build_create_qer(&req->create_qer[k], k, qer);
                k++;
            }
        }
        ogs_pfcp_build_mbs_session_n4_control_information(&req->mbs_session_n4_control_information[0], &ctrl);

        /* The URR of the MBS charging, when the DL PDRs have one. Basis: 3GPP TS 29.244 V19.6.0, clause 5.34.3.4. */
        urr = smf_mbs_indiv_charging_urr(sess, mbs_sess);
        if (urr)
            ogs_pfcp_build_create_urr(&req->create_urr[0], 0, urr);
    } else {
        n = smf_mbs_indiv_find_pdrs(sess, mbs_sess, pdrs, ogs_min(OGS_ARRAY_SIZE(pdrs), OGS_ARRAY_SIZE(req->remove_pdr)));
        for (i = 0; i < n; i++) {
            req->remove_pdr[i].presence = 1;
            req->remove_pdr[i].pdr_id.presence = 1;
            req->remove_pdr[i].pdr_id.u16 = pdrs[i]->id;
        }

        /* The URR of the MBS charging goes with the PDRs, and the UPF reports the usage it has of it in the response.
         * Basis: 3GPP TS 29.244 V19.6.0, clause 5.2.2.3.1. */
        urr = smf_mbs_indiv_charging_urr(sess, mbs_sess);
        if (urr) {
            req->remove_urr[0].presence = 1;
            req->remove_urr[0].urr_id.presence = 1;
            req->remove_urr[0].urr_id.u32 = urr->id;
        }
        /* and the QER of each associated QoS flow */
        for (i = 0, k = 0; i < n; i++) {
            ogs_pfcp_qer_t *qer = smf_mbs_indiv_own_qer(sess, pdrs[i]);

            if (qer && k < OGS_ARRAY_SIZE(req->remove_qer)) {
                req->remove_qer[k].presence = 1;
                req->remove_qer[k].qer_id.presence = 1;
                req->remove_qer[k].qer_id.u32 = qer->id;
                k++;
            }
        }
        /* and the FAR that drops, when the DL PDRs were kept with it (smf_mbs_indiv_keep_wanted()) */
        far = smf_mbs_indiv_drop_far(sess, mbs_sess);
        if (far) {
            req->remove_far[0].presence = 1;
            req->remove_far[0].far_id.presence = 1;
            req->remove_far[0].far_id.u32 = far->id;
        }
        for (i = 0; i < n; i++)
            smf_mbs_indiv_pdr_remove(sess, pdrs[i]);
        if (urr)
            smf_mbs_indiv_charging_urr_drop(sess, mbs_sess);
        if (far)
            smf_mbs_indiv_drop_far_remove(sess, mbs_sess);
    }

    pfcp_message->h.type = type;
    pkbuf = ogs_pfcp_build_msg(pfcp_message);
    ogs_expect(pkbuf);
    if (associate || transport)
        ogs_pfcp_pdrbuf_clear();
    ogs_free(pfcp_message);

    return pkbuf;
}

/*
 * The DL PDRs of an MBS session's data are kept in the PFCP session of the PDU session while the MBS session is deactivated, so that the
 * UPF goes on receiving its data over N19mb: a new FAR with the Apply Action set to "Drop", and the PDRs associated with it (suspend);
 * and, when the MBS session is activated again, the PDRs associated with the FAR of the N3 DL F-TEID, and the FAR that drops removed
 * (resume). The SMF changes its own PDRs when the UPF has accepted the request (smf_mbs_indiv_handle_keep_response()).
 * Basis: 3GPP TS 29.244 V19.6.0, clause 5.34.3.2.
 */
ogs_pkbuf_t *smf_n4_build_mbs_suspension_request(
        uint8_t type, smf_sess_t *sess, ogs_pfcp_xact_t *xact)
{
    ogs_pfcp_message_t *pfcp_message = NULL;
    ogs_pfcp_session_modification_request_t *req = NULL;
    ogs_pkbuf_t *pkbuf = NULL;
    smf_mbs_sess_t *mbs_sess = NULL;
    smf_bearer_t *bearer = NULL;
    ogs_pfcp_pdr_t *pdrs[OGS_MAX_NUM_OF_PDR];
    ogs_pfcp_far_t *far = NULL, *drop = NULL;
    bool resume;
    int i, n;

    ogs_assert(sess);
    ogs_assert(xact);

    resume = (xact->modify_flags & OGS_PFCP_MODIFY_MBS_RESUME) != 0;
    mbs_sess = smf_mbs_sess_find_by_id(OGS_POINTER_TO_UINT(xact->data));
    bearer = smf_default_bearer_in_sess(sess);
    if (!mbs_sess || !bearer || !bearer->dl_far) {
        ogs_error("No MBS session or no N3 FAR for the PFCP request that keeps the DL PDRs of the MBS session's data");
        return NULL;
    }

    pfcp_message = ogs_calloc(1, sizeof(*pfcp_message));
    if (!pfcp_message) {
        ogs_error("ogs_calloc() failed");
        return NULL;
    }
    req = &pfcp_message->pfcp_session_modification_request;

    n = smf_mbs_indiv_find_pdrs(sess, mbs_sess, pdrs, ogs_min(OGS_ARRAY_SIZE(pdrs), OGS_ARRAY_SIZE(req->update_pdr)));
    drop = resume ? smf_mbs_indiv_drop_far(sess, mbs_sess) : NULL;
    if (n <= 0 || (resume && !drop)) {
        ogs_error("MBS session[%d]: no DL PDRs in the PFCP session to keep, or no FAR that drops to take away", mbs_sess->index);
        ogs_free(pfcp_message);
        return NULL;
    }

    if (resume) {
        far = bearer->dl_far;
        req->remove_far[0].presence = 1;
        req->remove_far[0].far_id.presence = 1;
        req->remove_far[0].far_id.u32 = drop->id;
    } else {
        far = smf_mbs_indiv_drop_far_create(sess, mbs_sess);
        if (!far) {
            ogs_free(pfcp_message);
            return NULL;
        }
        ogs_pfcp_build_create_far(&req->create_far[0], 0, far);
    }
    for (i = 0; i < n; i++) {
        req->update_pdr[i].presence = 1;
        req->update_pdr[i].pdr_id.presence = 1;
        req->update_pdr[i].pdr_id.u16 = pdrs[i]->id;
        req->update_pdr[i].far_id.presence = 1;
        req->update_pdr[i].far_id.u32 = far->id;
    }

    pfcp_message->h.type = type;
    pkbuf = ogs_pfcp_build_msg(pfcp_message);
    ogs_expect(pkbuf);
    ogs_free(pfcp_message);

    return pkbuf;
}

/*
 * The PDRs, FARs and the URR of the IPTV service that the UPF has are removed and the new ones are created, as the Multicast Access
 * Control rules of the PCF changed. The IDs of the new rules are not those of the old ones.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 5.25.
 */
ogs_pkbuf_t *smf_n4_build_iptv_request(
        uint8_t type, smf_sess_t *sess, ogs_pfcp_xact_t *xact)
{
    ogs_pfcp_message_t *pfcp_message = NULL;
    ogs_pfcp_session_modification_request_t *req = NULL;
    ogs_pkbuf_t *pkbuf = NULL;
    smf_iptv_sess_t *iptv = NULL;
    int i;

    ogs_assert(sess);
    ogs_assert(xact);
    iptv = &sess->iptv;

    pfcp_message = ogs_calloc(1, sizeof(*pfcp_message));
    if (!pfcp_message) {
        ogs_error("ogs_calloc() failed");
        return NULL;
    }
    req = &pfcp_message->pfcp_session_modification_request;

    ogs_pfcp_pdrbuf_init();

    for (i = 0; i < iptv->num_of_old_pdr; i++) {
        req->remove_pdr[i].presence = 1;
        req->remove_pdr[i].pdr_id.presence = 1;
        req->remove_pdr[i].pdr_id.u16 = iptv->old_pdr[i]->id;
    }
    for (i = 0; i < iptv->num_of_old_far; i++) {
        req->remove_far[i].presence = 1;
        req->remove_far[i].far_id.presence = 1;
        req->remove_far[i].far_id.u32 = iptv->old_far[i]->id;
    }
    if (iptv->old_urr) {
        req->remove_urr[0].presence = 1;
        req->remove_urr[0].urr_id.presence = 1;
        req->remove_urr[0].urr_id.u32 = iptv->old_urr->id;
    }

    for (i = 0; i < iptv->num_of_pdr; i++)
        ogs_pfcp_build_create_pdr(&req->create_pdr[i], i, iptv->pdr[i]);
    for (i = 0; i < iptv->num_of_far; i++)
        ogs_pfcp_build_create_far(&req->create_far[i], i, iptv->far[i]);
    if (iptv->urr)
        ogs_pfcp_build_create_urr(&req->create_urr[0], 0, iptv->urr);

    pfcp_message->h.type = type;
    pkbuf = ogs_pfcp_build_msg(pfcp_message);
    ogs_expect(pkbuf);
    ogs_pfcp_pdrbuf_clear();
    ogs_free(pfcp_message);

    return pkbuf;
}

ogs_pkbuf_t *smf_n4_build_session_deletion_request(
        uint8_t type, smf_sess_t *sess)
{
    ogs_pfcp_message_t *pfcp_message = NULL;
    ogs_pkbuf_t *pkbuf = NULL;

    ogs_debug("Session Deletion Request");
    ogs_assert(sess);

    pfcp_message = ogs_calloc(1, sizeof(*pfcp_message));
    if (!pfcp_message) {
        ogs_error("ogs_calloc() failed");
        return NULL;
    }

    pfcp_message->h.type = type;
    pkbuf = ogs_pfcp_build_msg(pfcp_message);
    ogs_expect(pkbuf);

    ogs_free(pfcp_message);

    return pkbuf;
}
