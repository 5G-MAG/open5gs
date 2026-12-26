/*
 * Copyright (C) 2019,2020 by Sukchan Lee <acetcom@gmail.com>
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

#ifndef AMF_NGAP_BUILD_H
#define AMF_NGAP_BUILD_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

ogs_pkbuf_t *ngap_build_ng_setup_response(void);
ogs_pkbuf_t *ngap_build_ng_setup_failure(
    NGAP_Cause_PR group, long cause, long time_to_wait);

ogs_pkbuf_t *ngap_build_amf_configuration_update(void);

ogs_pkbuf_t *ngap_build_ran_configuration_update_ack(void);
ogs_pkbuf_t *ngap_build_ran_configuration_update_failure(
        NGAP_Cause_PR group, long cause, long time_to_wait);

ogs_pkbuf_t *ngap_build_downlink_nas_transport(
    ran_ue_t *ran_ue, amf_ue_t *amf_ue,
    ogs_pkbuf_t *gmmbuf, bool ue_ambr, bool allowed_nssai, bool mobile_iab_authorized);

ogs_pkbuf_t *ngap_ue_build_initial_context_setup_request(
    amf_ue_t *amf_ue, ogs_pkbuf_t *gmmbuf);
ogs_pkbuf_t *ngap_build_ue_context_modification_request(amf_ue_t *amf_ue);
ogs_pkbuf_t *ngap_build_ue_context_modification_request_cn_assist(
        amf_ue_t *amf_ue);
/* With the authorization of an MBSR */
ogs_pkbuf_t *ngap_build_ue_context_modification_request_mobile_iab(amf_ue_t *amf_ue);
/* A UE CONTEXT MODIFICATION REQUEST with only the QMC IEs: the QMC Configuration Information of the job of the UE if
 * \p configure, and the QMC Deactivation of \p old_reference (six octets) if it is not NULL. NULL, nothing to send, if
 * neither can be built. */
ogs_pkbuf_t *ngap_build_ue_context_modification_request_qmc(
        amf_ue_t *amf_ue, bool configure, const uint8_t *old_reference);
ogs_pkbuf_t *ngap_sess_build_initial_context_setup_request(
    ran_ue_t *ran_ue, amf_sess_t *sess,
    ogs_pkbuf_t *gmmbuf, ogs_pkbuf_t *n2smbuf);
ogs_pkbuf_t *ngap_build_ue_context_release_command(
    ran_ue_t *ran_ue, NGAP_Cause_PR group, long cause);

ogs_pkbuf_t *ngap_ue_build_pdu_session_resource_setup_request(
    amf_ue_t *amf_ue, ogs_pkbuf_t *gmmbuf);
ogs_pkbuf_t *ngap_sess_build_pdu_session_resource_setup_request(
    ran_ue_t *ran_ue, amf_sess_t *sess,
    ogs_pkbuf_t *gmmbuf, ogs_pkbuf_t *n2smbuf);
ogs_pkbuf_t *ngap_build_pdu_session_resource_modify_request(
    amf_sess_t *sess, ogs_pkbuf_t *gmmbuf, ogs_pkbuf_t *n2smbuf);
ogs_pkbuf_t *ngap_build_pdu_session_resource_release_command(
    amf_sess_t *sess, ogs_pkbuf_t *gmmbuf, ogs_pkbuf_t *n2smbuf);

/* A PAGING of the UE in up to 16 TAIs; \p priority is that of the Paging Priority IE, 1 to 8, or 0 without it */
ogs_pkbuf_t *ngap_build_paging(amf_ue_t *amf_ue, const ogs_5gs_tai_t *tai, int num_of_tai, int priority);

ogs_pkbuf_t *ngap_build_downlink_ran_configuration_transfer(
    NGAP_SONConfigurationTransfer_t *transfer);

ogs_pkbuf_t *ngap_build_path_switch_ack(amf_ue_t *amf_ue);

/* \p dummy_transfer is NULL, or that of an MBSR without PDU sessions */
ogs_pkbuf_t *ngap_build_handover_request(ran_ue_t *target_ue, const OCTET_STRING_t *dummy_transfer);
ogs_pkbuf_t *ngap_build_handover_preparation_failure(
    ran_ue_t *source_ue, NGAP_Cause_t *cause);

ogs_pkbuf_t *ngap_build_handover_command(ran_ue_t *source_ue);
ogs_pkbuf_t *ngap_build_handover_cancel_ack(ran_ue_t *source_ue);

ogs_pkbuf_t *ngap_build_downlink_ran_status_transfer(
    ran_ue_t *target_ue,
    NGAP_RANStatusTransfer_TransparentContainer_t *transfer);

ogs_pkbuf_t *ngap_build_broadcast_session_setup_request(
    amf_mbs_context_t *mbs_context, ogs_pkbuf_t *pkbuf);
ogs_pkbuf_t *ngap_build_broadcast_session_release_request(
    amf_mbs_context_t *mbs_context);
/* As ngap_build_broadcast_session_modification_request(), with the MBS service area made of the areas of \p items */
ogs_pkbuf_t *ngap_build_broadcast_session_areas_modification_request(
        ogs_tmgi_t *tmgi, const ogs_list_t *items, ogs_pkbuf_t *pkbuf);
ogs_pkbuf_t *ngap_build_broadcast_session_modification_request(
    amf_mbs_context_t *mbs_context, bool has_service_area, ogs_pkbuf_t *pkbuf);

/* The Broadcast Transport Failure Transfer (TS 38.413 clause 9.3.5.17) the AMF builds itself when it is the one that
 * cannot set up the shared NG-U transport, and the messages of the Broadcast Session Transport procedure (clause
 * 8.17.5) that answer a BROADCAST SESSION TRANSPORT REQUEST: the transfers are the MB-SMF's, relayed unchanged. */
ogs_pkbuf_t *ngap_build_broadcast_transport_failure_transfer(
    const ogs_tmgi_t *tmgi, NGAP_Cause_PR group, long cause);
ogs_pkbuf_t *ngap_build_broadcast_session_transport_response(
    const ogs_tmgi_t *tmgi, const uint8_t *transfer, size_t transfer_len);
ogs_pkbuf_t *ngap_build_broadcast_session_transport_failure(
    const ogs_tmgi_t *tmgi, const uint8_t *transfer, size_t transfer_len, NGAP_Cause_PR group, long cause);

/*
 * Namf_MBSCommunication_N2MessageTransfer relays (TS 29.518 cl.5.7.2.2): the caller (MB-SMF) has already
 * ASN.1-encoded the transfer IE's own content into \p pkbuf; these functions only wrap it into a complete
 * top-level NGAP PDU with the MBS Session ID (built from \p tmgi), mirroring
 * ngap_build_broadcast_session_modification_request()'s own OCTET-STRING-embedding pattern exactly.
 */
ogs_pkbuf_t *ngap_build_multicast_session_activation_request(
    ogs_tmgi_t *tmgi, ogs_pkbuf_t *pkbuf);
ogs_pkbuf_t *ngap_build_multicast_session_deactivation_request(
    ogs_tmgi_t *tmgi, ogs_pkbuf_t *pkbuf);
/* has_area_session_id/area_session_id: TS 38.413's own MulticastSessionUpdateRequestIEs marks
 * MBS-AreaSessionID Optional -- location-dependent multicast sessions carry it, non-location-dependent
 * ones omit it. */
ogs_pkbuf_t *ngap_build_multicast_session_update_request(
    ogs_tmgi_t *tmgi, bool has_area_session_id, uint16_t area_session_id, ogs_pkbuf_t *pkbuf);

/*
 * DISTRIBUTION SETUP FAILURE (TS 38.413 V19.4.0 clause 8.18.1.3), for a setup that this AMF cannot take or that the
 * MB-SMF did not accept.
 */
ogs_pkbuf_t *ngap_build_distribution_setup_failure(
    ogs_tmgi_t *tmgi, bool has_area_session_id, uint16_t area_session_id,
    const amf_mbs_distribution_failure_t *failure);

/*
 * DISTRIBUTION SETUP RESPONSE (TS 38.413 V19.4.0 table 9.2.17.2), with the MBS Distribution Setup Response Transfer IE,
 * which is mandatory. The MB-SMF encodes it: the AMF passes on the octets of \p transfer_pkbuf, taken from the
 * ContextUpdate response, as they are.
 */
ogs_pkbuf_t *ngap_build_distribution_setup_response(
    ogs_tmgi_t *tmgi, bool has_area_session_id, uint16_t area_session_id,
    ogs_pkbuf_t *transfer_pkbuf);

/*
 * DISTRIBUTION RELEASE RESPONSE. The procedure has no failure message (TS 38.413 V19.4.0 clause 8.18.2.3): the AMF
 * answers with this one, also when it holds nothing of the node.
 */
ogs_pkbuf_t *ngap_build_distribution_release_response(
        ogs_tmgi_t *tmgi, bool has_area_session_id, uint16_t area_session_id);

/* A paging area of a MULTICAST GROUP PAGING: up to 16 TAIs, and the UEs to page in them */
typedef struct ngap_group_paging_area_s {
    const ogs_5gs_tai_t *tai;
    int                 num_of_tai;
    amf_ue_t            **ue;
    int                 num_of_ue;
} ngap_group_paging_area_t;

/* MULTICAST GROUP PAGING (TS 38.413 V19.4.0 clause 9.2.4.2) with up to 64 paging areas */
ogs_pkbuf_t *ngap_build_multicast_group_paging(
        const amf_mbs_group_paging_t *paging, const ngap_group_paging_area_t *area, int num_of_area);

#ifdef __cplusplus
}
#endif

#endif /* AMF_NGAP_BUILD_H */
