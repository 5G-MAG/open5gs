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
    ogs_pkbuf_t *gmmbuf, bool ue_ambr, bool allowed_nssai);

ogs_pkbuf_t *ngap_ue_build_initial_context_setup_request(
    amf_ue_t *amf_ue, ogs_pkbuf_t *gmmbuf);
ogs_pkbuf_t *ngap_build_ue_context_modification_request(amf_ue_t *amf_ue);
ogs_pkbuf_t *ngap_build_ue_context_modification_request_cn_assist(
        amf_ue_t *amf_ue);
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

ogs_pkbuf_t *ngap_build_paging(amf_ue_t *amf_ue);
/* A Paging of \p amf_ue with the TAIs \p tais (at most 16) as the TAI List for Paging instead of the TAI it was last seen in, and
 * the Paging Priority \p paging_priority (1 to 8) when it is not 0 */
ogs_pkbuf_t *ngap_build_paging_to_tais(amf_ue_t *amf_ue, ogs_5gs_tai_t *tais, int num_of_tai, int paging_priority);

ogs_pkbuf_t *ngap_build_downlink_ran_configuration_transfer(
    NGAP_SONConfigurationTransfer_t *transfer);

ogs_pkbuf_t *ngap_build_path_switch_ack(amf_ue_t *amf_ue);

ogs_pkbuf_t *ngap_build_handover_request(ran_ue_t *target_ue);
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
ogs_pkbuf_t *ngap_build_broadcast_session_modification_request(
    amf_mbs_context_t *mbs_context, bool has_service_area, ogs_pkbuf_t *pkbuf);
ogs_pkbuf_t *ngap_build_broadcast_session_areas_modification_request(
        ogs_tmgi_t *tmgi, const char *nid, const ogs_list_t *items, ogs_pkbuf_t *pkbuf);

/* The Broadcast Transport Failure Transfer (TS 38.413 clause 9.3.5.17) the AMF builds itself when it is the one that
 * cannot set up the shared NG-U transport, and the messages of the Broadcast Session Transport procedure (clause
 * 8.17.5) that answer a BROADCAST SESSION TRANSPORT REQUEST: the transfers are the MB-SMF's, relayed unchanged. */
ogs_pkbuf_t *ngap_build_broadcast_transport_failure_transfer(
    const ogs_tmgi_t *tmgi, const char *nid, NGAP_Cause_PR group, long cause);
ogs_pkbuf_t *ngap_build_broadcast_session_transport_response(
    const ogs_tmgi_t *tmgi, const char *nid, const uint8_t *transfer, size_t transfer_len);
ogs_pkbuf_t *ngap_build_broadcast_session_transport_failure(
    const ogs_tmgi_t *tmgi, const char *nid, const uint8_t *transfer, size_t transfer_len, NGAP_Cause_PR group, long cause);

/*
 * Namf_MBSCommunication_N2MessageTransfer relays (TS 29.518 cl.5.7.2.2): the caller (MB-SMF) has already
 * ASN.1-encoded the transfer IE's own content into \p pkbuf; these functions only wrap it into a complete
 * top-level NGAP PDU with the MBS Session ID (built from \p tmgi), mirroring
 * ngap_build_broadcast_session_modification_request()'s own OCTET-STRING-embedding pattern exactly.
 */
ogs_pkbuf_t *ngap_build_multicast_session_activation_request(
    ogs_tmgi_t *tmgi, const char *nid, ogs_pkbuf_t *pkbuf);
ogs_pkbuf_t *ngap_build_multicast_session_deactivation_request(
    ogs_tmgi_t *tmgi, const char *nid, ogs_pkbuf_t *pkbuf);
/* has_area_session_id/area_session_id: TS 38.413's own MulticastSessionUpdateRequestIEs marks
 * MBS-AreaSessionID Optional -- location-dependent multicast sessions carry it, non-location-dependent
 * ones omit it. */
ogs_pkbuf_t *ngap_build_multicast_session_update_request(
    ogs_tmgi_t *tmgi, const char *nid, bool has_area_session_id, uint16_t area_session_id, ogs_pkbuf_t *pkbuf);

/*
 * TS 38.413 V18.10.0 cl.8.18.1 (Distribution Setup): NG-RAN-initiated. This AMF has no
 * Nmbsmf_MBSSession_ContextUpdate client yet (TS 23.247 cl.7.2.1.4 step 3), so it cannot yet complete
 * the procedure -- an honest failure, not a fabricated success, per RULES.md S11.
 */
ogs_pkbuf_t *ngap_build_distribution_setup_failure(
    ogs_tmgi_t *tmgi, const char *nid, NGAP_Cause_PR group, long cause);

/*
 * BUG FIX: an earlier version of this comment read the MBS Distribution Setup Response Transfer IE as
 * optional and left it unbuilt. TS 38.413 V18.10.0 table 9.2.17.2 (DISTRIBUTION SETUP RESPONSE) lists it
 * "M" ("MBS Distribution Setup Response Transfer | M | | OCTET STRING | Containing the MBS Distribution
 * Setup Response Transfer IE specified in subclause 9.3.5.8"), so a response built without it was never
 * conformant; that clause's own table 9.3.5.8 separately marks this whole IE "transparent to the AMF" --
 * MB-SMF builds and ASN.1-encodes it (smf's own ngap_build_distribution_setup_response_transfer()), this
 * AMF only relays transfer_pkbuf's bytes verbatim into the OCTET STRING, per amf_nmbsmf_mbs_session_
 * handle_context_update()'s own extraction from the received multipart body.
 */
ogs_pkbuf_t *ngap_build_distribution_setup_response(
    ogs_tmgi_t *tmgi, const char *nid, bool has_area_session_id, uint16_t area_session_id,
    ogs_pkbuf_t *transfer_pkbuf);

/*
 * TS 38.413 V18.10.0 cl.8.18.2.3, the Distribution Release procedure's Unsuccessful Operation, reads in
 * full "Not applicable." -- no Failure message exists for this procedure at all, so this AMF always
 * answers with a Response, whether or not it held any state to release (this AMF's shared-delivery registry, TS 23.247 cl.7.2.1.4, is not
 * built yet -- releasing nothing it never tracked is not a fabrication, it is vacuously correct).
 */
ogs_pkbuf_t *ngap_build_distribution_release_response(
        ogs_tmgi_t *tmgi, const char *nid, bool has_area_session_id, uint16_t area_session_id);

/* One UE of the paging area of a MULTICAST GROUP PAGING: its UE Identity Index Value and the TAIs of the paging area that its
 * registration area contributes, as indexes into the TAI list of the message */
typedef struct ngap_group_paging_ue_s {
    uint16_t ue_id;             /* 5G-S-TMSI mod 1024 */
    const uint16_t *tai_index;
    int num_of_tai_index;
} ngap_group_paging_ue_t;

/* What the MULTICAST GROUP PAGING gives besides the TMGI and the TAIs: the UEs (UE Paging List of the area items they are in) and the
 * MBS service area of the session (MBS Service Area IE: the one area of mbsServiceArea, or the Area Session ID of each area of
 * mbsServiceAreaInfoList when \p location_dependent). None of them: NULL, or zero UEs and no area items. */
typedef struct ngap_group_paging_info_s {
    const ngap_group_paging_ue_t *ues;
    int num_of_ue;
    bool location_dependent;
    ogs_list_t *area_items;     /* of amf_mbs_area_item_t */
} ngap_group_paging_info_t;

/* MULTICAST GROUP PAGING (TS 38.413 cl.8.5.2); see the definition for what is and is not built. \p info may be NULL. */
ogs_pkbuf_t *ngap_build_multicast_group_paging(
    ogs_tmgi_t *tmgi, ogs_5gs_tai_t *tai_list, int num_of_tai, const ngap_group_paging_info_t *info);

#ifdef __cplusplus
}
#endif

#endif /* AMF_NGAP_BUILD_H */
