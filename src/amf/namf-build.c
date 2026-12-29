/*
 * Copyright (C) 2019-2025 by Sukchan Lee <acetcom@gmail.com>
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

#include "namf-build.h"

static char* ogs_guti_to_string(ogs_nas_5gs_guti_t *nas_guti)
{
    ogs_plmn_id_t plmn_id;
    char plmn_id_buff[OGS_PLMNIDSTRLEN];
    char *amf_id = NULL;
    char *tmsi = NULL;
    char *guti = NULL;

    ogs_assert(nas_guti);

    memset(&plmn_id, 0, sizeof(plmn_id));
    ogs_nas_to_plmn_id(&plmn_id, &nas_guti->nas_plmn_id);
    amf_id = ogs_amf_id_to_string(&nas_guti->amf_id);
    tmsi = ogs_uint32_to_0string(nas_guti->m_tmsi);

    guti = ogs_msprintf("5g-guti-%s%s%s",
            ogs_plmn_id_to_string(&plmn_id, plmn_id_buff),
            amf_id,
            tmsi);

    /* TS29.518 6.1.3.2.2 Guti pattern (27 or 28 characters):
    "5g-guti-[0-9]{5,6}[0-9a-fA-F]{14}" */
    ogs_assert(strlen(guti) == (OGS_MAX_5G_GUTI_LEN - 1) ||
            (strlen(guti)) == OGS_MAX_5G_GUTI_LEN);

    ogs_free(amf_id);
    ogs_free(tmsi);

    return guti;
}

static char* amf_ue_to_context_id(amf_ue_t *amf_ue)
{
    char *ue_context_id = NULL;

    if (amf_ue->supi) {
        ue_context_id = ogs_strdup(amf_ue->supi);
    } else {
        ue_context_id = ogs_guti_to_string(&amf_ue->old_guti);
    }

    return ue_context_id;
}

ogs_sbi_request_t *amf_namf_comm_build_ue_context_transfer(
        amf_ue_t *amf_ue, void *data)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;
    OpenAPI_ue_context_transfer_req_data_t UeContextTransferReqData;
    char *ue_context_id = NULL;

    ogs_assert(amf_ue);
    ogs_assert(amf_ue->nas.access_type);
    ogs_assert(amf_ue->nas.registration.value);

    ue_context_id = amf_ue_to_context_id(amf_ue);
    ogs_assert(ue_context_id);

    memset(&UeContextTransferReqData, 0, sizeof(UeContextTransferReqData));
    UeContextTransferReqData.access_type = amf_ue->nas.access_type;
    UeContextTransferReqData.reason = amf_ue->nas.registration.value;

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.service.name =
        OpenAPI_service_name_ToString(OpenAPI_service_name_namf_comm);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_UE_CONTEXTS;
    message.h.resource.component[1] = ue_context_id;
    message.h.resource.component[2] = (char *)OGS_SBI_RESOURCE_NAME_TRANSFER;
    message.UeContextTransferReqData = &UeContextTransferReqData;

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

    if (ue_context_id)
        ogs_free(ue_context_id);

    return request;
}

ogs_sbi_request_t *amf_namf_comm_build_registration_status_update(
        amf_ue_t *amf_ue, void *data)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;

    OpenAPI_ue_reg_status_update_req_data_t UeRegStatusUpdateReqData;
    char *ue_context_id = NULL;

    ogs_assert(amf_ue);
    ogs_assert(data);

    ue_context_id = ogs_guti_to_string(&amf_ue->old_guti);
    ogs_assert(ue_context_id);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.service.name =
        OpenAPI_service_name_ToString(OpenAPI_service_name_namf_comm);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] =
            (char *)OGS_SBI_RESOURCE_NAME_UE_CONTEXTS;
    message.h.resource.component[1] = ue_context_id;
    message.h.resource.component[2] =
            (char *)OGS_SBI_RESOURCE_NAME_TRANSFER_UPDATE;
    message.UeRegStatusUpdateReqData = &UeRegStatusUpdateReqData;

    memset(&UeRegStatusUpdateReqData, 0, sizeof(UeRegStatusUpdateReqData));

    UeRegStatusUpdateReqData.transfer_status = OGS_POINTER_TO_UINT(data);
    /*
     * TS 29.518
     * 5.2.2.2.2 Registration Status Update
     * If any network slice(s) become no longer available and there are PDU
     * Session(s) associated with them, the target AMF shall include these
     * PDU session(s) in the toReleaseSessionList attribute in the payload.
     */
    if (UeRegStatusUpdateReqData.transfer_status ==
                OpenAPI_ue_context_transfer_status_TRANSFERRED) {
        ogs_assert(amf_ue->to_release_session_list); /* For safety */
        if (amf_ue->to_release_session_list->count) {
            UeRegStatusUpdateReqData.to_release_session_list =
                    amf_ue->to_release_session_list;
        }
    }

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

    if (ue_context_id)
        ogs_free(ue_context_id);

    return request;
}

/* Namf_MBSBroadcast Service - shared helpers */

/*
 * The mbsSessionId of a response or notification of the broadcast context: the TMGI and, for an MBS session in an SNPN, the NID
 * of \p nid (NULL for none), as the request gave it.
 * Basis: 3GPP TS 29.571 V19.8.0, clause 5.9.4.1.
 */
OpenAPI_mbs_session_id_t *amf_namf_build_mbs_session_id(const ogs_tmgi_t *tmgi, const char *nid)
{
    char *mcc, *mnc;
    OpenAPI_plmn_id_t *plmn_id = NULL;
    OpenAPI_tmgi_t *Tmgi = NULL;

    ogs_assert(tmgi);
    ogs_assert(tmgi->mbs_service_id);

    mcc = ogs_plmn_id_mcc_string(&tmgi->plmn_id);
    mnc = ogs_plmn_id_mnc_string(&tmgi->plmn_id);
    plmn_id = OpenAPI_plmn_id_create(mcc, mnc);

    Tmgi = OpenAPI_tmgi_create(ogs_strdup(tmgi->mbs_service_id), plmn_id);

    return OpenAPI_mbs_session_id_create(Tmgi, NULL, nid ? ogs_strdup(nid) : NULL);
}

/*
 * Content-IDs of the binary parts that carry the transfer IEs of a message's n2MbsSmInfoList, one per entry (at most
 * OGS_SBI_MAX_NUM_OF_N2_MBS_SM_INFO, the cardinality of the list). The Content-ID is only a reference from
 * N2MbsSmInfo.ngapData.contentId to its part (TS 29.518 cl. 6.5.2.4).
 */
static const char *n2_mbs_sm_info_content_id[] = {
    OGS_SBI_CONTENT_NGAP_SM_ID "-0", OGS_SBI_CONTENT_NGAP_SM_ID "-1",
    OGS_SBI_CONTENT_NGAP_SM_ID "-2", OGS_SBI_CONTENT_NGAP_SM_ID "-3",
    OGS_SBI_CONTENT_NGAP_SM_ID "-4", OGS_SBI_CONTENT_NGAP_SM_ID "-5",
    OGS_SBI_CONTENT_NGAP_SM_ID "-6", OGS_SBI_CONTENT_NGAP_SM_ID "-7",
    OGS_SBI_CONTENT_NGAP_SM_ID "-8", OGS_SBI_CONTENT_NGAP_SM_ID "-9",
};
_Static_assert(OGS_ARRAY_SIZE(n2_mbs_sm_info_content_id) == OGS_SBI_MAX_NUM_OF_N2_MBS_SM_INFO,
        "one Content-ID for each entry of n2MbsSmInfoList");

/*
 * The gNB ID as TS 29.571 V18.12.0 clause 5.4.4.29 writes GNbId.gNBValue: "The padding 0 shall be added to make multiple
 * nibbles, the most significant character representing the padding 0 if required together with the 4 most significant
 * bits of the gNB ID shall appear first in the string, and the character representing the 4 least significant bit of the
 * gNB ID shall appear last in the string", e.g. "A 22 bit value "2A3F47" indicates a gNB ID with value 0x2A3F47".
 * \p gnb_id_buf holds the NGAP BIT STRING of the gNB ID, which starts at the first bit of the first byte and ends before
 * the unused bits of the last one, so the value is shifted right by them. \p out has room for 9 characters.
 */
static bool gnb_id_value_string(const uint8_t *gnb_id_buf, size_t gnb_id_buf_size, uint8_t gnb_id_bit_length, char *out)
{
    int size = (gnb_id_bit_length + 7) / 8;
    uint32_t value = 0;
    int i;

    if (size == 0 || size > (int)gnb_id_buf_size || size > 4)
        return false;

    for (i = 0; i < size; i++)
        value = (value << 8) | gnb_id_buf[i];
    value >>= (size * 8 - gnb_id_bit_length);
    snprintf(out, 9, "%0*X", (gnb_id_bit_length + 3) / 4, (unsigned)value);
    return true;
}

static OpenAPI_global_ran_node_id_t *build_global_ran_node_id(
        const ogs_plmn_id_t *plmn_id, const uint8_t *gnb_id_buf, size_t gnb_id_buf_size, uint8_t gnb_id_bit_length)
{
    OpenAPI_gnb_id_t *gnb_id = NULL;
    char value[9];

    /* TS 29.571 GNbId.gNBValue: the gNB ID in hexadecimal digits; bitLength: its length in bits */
    if (!gnb_id_value_string(gnb_id_buf, gnb_id_buf_size, gnb_id_bit_length, value))
        return NULL;

    gnb_id = OpenAPI_gnb_id_create(gnb_id_bit_length, ogs_strdup(value));
    ogs_assert(gnb_id);

    return OpenAPI_global_ran_node_id_create(
            ogs_sbi_build_plmn_id((ogs_plmn_id_t *)plmn_id), NULL, gnb_id, NULL, NULL, NULL, NULL, NULL);
}

static OpenAPI_global_ran_node_id_t *build_ran_id(amf_mbs_n2_info_t *n2_info)
{
    return build_global_ran_node_id(&n2_info->ran_plmn_id,
            n2_info->ran_gnb_id_buf, sizeof(n2_info->ran_gnb_id_buf), n2_info->ran_gnb_id_bit_length);
}

OpenAPI_global_ran_node_id_t *amf_namf_build_ran_node_id(
        const ogs_plmn_id_t *plmn_id, const uint8_t *gnb_id_buf, size_t gnb_id_buf_size, uint8_t gnb_id_bit_length)
{
    ogs_assert(plmn_id);
    ogs_assert(gnb_id_buf);

    /* TS 38.413 V19.4.0 clause 9.3.1.6, gNB ID: "BIT STRING (SIZE(22..32))" */
    if (gnb_id_bit_length < 22 || gnb_id_bit_length > 32)
        return NULL;
    return build_global_ran_node_id(plmn_id, gnb_id_buf, gnb_id_buf_size, gnb_id_bit_length);
}

OpenAPI_global_ran_node_id_t *amf_namf_build_gnb_ran_id(const amf_gnb_t *gnb)
{
    ogs_assert(gnb);

    return amf_namf_build_ran_node_id(&gnb->plmn_id, gnb->gnb_id_buf, sizeof(gnb->gnb_id_buf), gnb->gnb_id_bit_length);
}

bool amf_namf_ran_id_is_gnb(const amf_gnb_t *gnb, OpenAPI_global_ran_node_id_t *ran_id)
{
    char value[9];
    char *mcc = NULL, *mnc = NULL;
    bool same = false;

    ogs_assert(gnb);

    if (!ran_id || !ran_id->g_nb_id || !ran_id->g_nb_id->g_nb_value || !ran_id->plmn_id ||
            !ran_id->plmn_id->mcc || !ran_id->plmn_id->mnc)
        return false;
    if (!gnb_id_value_string(gnb->gnb_id_buf, sizeof(gnb->gnb_id_buf), gnb->gnb_id_bit_length, value))
        return false;

    /* The digits of the gNB ID are hexadecimal of either case (pattern '^[A-Fa-f0-9]{6,8}$'). */
    if (ran_id->g_nb_id->bit_length != gnb->gnb_id_bit_length ||
            strcasecmp(ran_id->g_nb_id->g_nb_value, value) != 0)
        return false;

    mcc = ogs_plmn_id_mcc_string(&gnb->plmn_id);
    mnc = ogs_plmn_id_mnc_string(&gnb->plmn_id);
    same = strcmp(ran_id->plmn_id->mcc, mcc) == 0 && strcmp(ran_id->plmn_id->mnc, mnc) == 0;
    ogs_free(mcc);
    ogs_free(mnc);
    return same;
}

bool amf_namf_ran_id_list_has_gnb(const OpenAPI_list_t *ran_id_list, const amf_gnb_t *gnb)
{
    OpenAPI_lnode_t *node = NULL;

    if (!ran_id_list)
        return false;

    OpenAPI_list_for_each(ran_id_list, node) {
        if (amf_namf_ran_id_is_gnb(gnb, node->data))
            return true;
    }

    return false;
}

/*
 * Builds the n2MbsSmInfoList of a ContextCreate or ContextUpdate response or of a ContextStatusNotify request from
 * \p n2_info_list (amf_mbs_n2_info_t items) and adds each transfer IE to \p message as a binary part. The list has
 * at most OGS_SBI_MAX_NUM_OF_N2_MBS_SM_INFO entries (TS 29.518 V18.14.0 Table 6.5.6.2.4-1, n2MbsSmInfoList,
 * cardinality "1..10"): the caller carries no more in one message (amf_mbs_n2_info_split()); items beyond that are
 * reported as an error and are not in the message. Returns NULL when there is none. The parts reference the pkbufs of
 * the items, so \p n2_info_list must outlive the message's use. Free the result with
 * amf_namf_free_n2_mbs_sm_info_list().
 */
OpenAPI_list_t *amf_namf_build_n2_mbs_sm_info_list(ogs_sbi_message_t *message, ogs_list_t *n2_info_list)
{
    OpenAPI_list_t *list = NULL;
    amf_mbs_n2_info_t *n2_info = NULL;
    int count = 0;

    ogs_assert(message);
    ogs_assert(n2_info_list);

    ogs_list_for_each(n2_info_list, n2_info) {
        OpenAPI_ref_to_binary_data_t *ngap_data = NULL;

        /* A receiver stores the JSON root part and the binary parts together in OGS_SBI_MAX_NUM_OF_PART */
        if (count >= OGS_SBI_MAX_NUM_OF_N2_MBS_SM_INFO || message->num_of_part >= OGS_SBI_MAX_NUM_OF_PART - 1) {
            ogs_error("n2MbsSmInfoList: more than %d containers (TS 29.518 cardinality 1..10), the rest are not sent",
                    OGS_SBI_MAX_NUM_OF_N2_MBS_SM_INFO);
            break;
        }

        if (!list)
            list = OpenAPI_list_create();
        ogs_assert(list);

        ngap_data = OpenAPI_ref_to_binary_data_create(ogs_strdup(n2_mbs_sm_info_content_id[count]));
        OpenAPI_list_add(list, OpenAPI_n2_mbs_sm_info_create(
                    n2_info->ngap_ie_type, ngap_data, build_ran_id(n2_info)));

        message->part[message->num_of_part].pkbuf = n2_info->pkbuf;
        message->part[message->num_of_part].content_id = (char *)n2_mbs_sm_info_content_id[count];
        message->part[message->num_of_part].content_type = (char *)OGS_SBI_CONTENT_NGAP_TYPE;
        message->num_of_part++;
        count++;
    }

    return list;
}

void amf_namf_free_n2_mbs_sm_info_list(OpenAPI_list_t *list)
{
    OpenAPI_lnode_t *node = NULL;

    if (!list)
        return;

    OpenAPI_list_for_each(list, node)
        OpenAPI_n2_mbs_sm_info_free(node->data);
    OpenAPI_list_free(list);
}

/*
 * 3GPP TS 29.518 - V18.14.0
 * Ch. 5.6.2.5 - Namf_MBSBroadcast Service API - ContextStatusNotify service operation
 *
 * Builds the POST request; the caller (amf_sbi_send_mbs_broadcast_context_status_notify(), sbi-path.c)
 * sends it to mbs_context->notify_client. \p n2_info_list holds the containers to carry (may be empty);
 * \p operation_status is OpenAPI_operation_status_NULL when the notification does not report the completion
 * or incompletion of an operation. \p released_ind true sets releasedInd (TS 29.518 V18.14.0 Table 6.5.6.2.4-1:
 * "This shall be present and set to "true" if all NG-RANs serving the Broadcast MBS session requested the AMF to
 * release the Broadcast MBS session and the Broadcast MBS session (context) has been released in the AMF.").
 * \p required_release_gnb, when not NULL, is reported as an operation event of type NG_RAN_EVENT with an
 * ngranFailureEvent NG_RAN_REQUIRED_RELEASE for that NG-RAN (TS 29.518 V18.14.0 cl. 5.6.2.5: "report the Broadcast MBS
 * Session release to the MB-SMF by including the operationEvent attribute in the MBS Context Status Notification
 * request with the opEventType set to "NG_RAN_EVENT" together with a list of "ngranFailureEvent" for each NG-RAN that
 * requested to release the Broadcast MBS Session").
 */
ogs_sbi_request_t *amf_namf_build_mbs_broadcast_context_status_notify(
        amf_mbs_context_t *mbs_context, ogs_list_t *n2_info_list, OpenAPI_operation_status_e operation_status,
        bool released_ind, const amf_gnb_t *required_release_gnb)
{
    return amf_namf_build_mbs_broadcast_context_status_notify_event(mbs_context, n2_info_list, operation_status,
            released_ind, required_release_gnb, OpenAPI_ngran_failure_indication_NG_RAN_REQUIRED_RELEASE);
}

/*
 * As amf_namf_build_mbs_broadcast_context_status_notify(), with the NG-RAN event \p ngran_gnb reported as \p indication
 * (the operation event is NG_RAN_EVENT with one ngranFailureEvent, TS 29.518 V18.14.0 Table 6.5.6.2.9-1: "ngranId ...
 * The IE shall contain the gNB ID." and "ngranFailureIndication ... information related to the NG-RAN failure").
 */
ogs_sbi_request_t *amf_namf_build_mbs_broadcast_context_status_notify_event(
        amf_mbs_context_t *mbs_context, ogs_list_t *n2_info_list, OpenAPI_operation_status_e operation_status,
        bool released_ind, const amf_gnb_t *required_release_gnb, OpenAPI_ngran_failure_indication_e indication)
{
    return amf_namf_build_mbs_broadcast_context_status_notify_amf_change(mbs_context, n2_info_list, operation_status,
            released_ind, required_release_gnb, indication, NULL);
}

/*
 * As amf_namf_build_mbs_broadcast_context_status_notify_event(), and when \p amf_id is not NULL the notification also
 * reports that this AMF has taken over the control of the Broadcast MBS session upon the failure of the AMF that held it: an
 * operation event of the type AMF_CHANGE with \p amf_id, the NF instance ID of the AMF that sends the notification, as amfId.
 * Basis: 3GPP TS 29.518 V19.8.0, clauses 5.6.2.5 and 6.5.6.2.8; 3GPP TS 23.527 V19.5.0, clause 8.3.2.4.
 * The notification is for the first Area Session ID of a context that has several (see
 * amf_namf_build_mbs_broadcast_context_status_notify_area()).
 */
ogs_sbi_request_t *amf_namf_build_mbs_broadcast_context_status_notify_amf_change(
        amf_mbs_context_t *mbs_context, ogs_list_t *n2_info_list, OpenAPI_operation_status_e operation_status,
        bool released_ind, const amf_gnb_t *required_release_gnb, OpenAPI_ngran_failure_indication_e indication,
        const char *amf_id)
{
    return amf_namf_build_mbs_broadcast_context_status_notify_area(mbs_context, n2_info_list, operation_status,
            released_ind, required_release_gnb, indication, amf_id, 0);
}

int amf_namf_mbs_notify_area_count(const amf_mbs_context_t *mbs_context)
{
    ogs_assert(mbs_context);

    /* a context of one Area Session ID, or of none, is notified once */
    return mbs_context->location_dependent && ogs_list_count(&mbs_context->area_items) > 1 ?
        (int)ogs_list_count(&mbs_context->area_items) : 1;
}

/*
 * As amf_namf_build_mbs_broadcast_context_status_notify_amf_change(), for the Area Session ID with the index \p area_index in
 * the Area Session IDs of the context (the notification of a context of one Area Session ID is the only one with index 0).
 * Basis: 3GPP TS 29.518 V19.8.0, clauses 5.6.2.2, 5.6.2.5 and 6.5.6.2.4.
 */
ogs_sbi_request_t *amf_namf_build_mbs_broadcast_context_status_notify_area(
        amf_mbs_context_t *mbs_context, ogs_list_t *n2_info_list, OpenAPI_operation_status_e operation_status,
        bool released_ind, const amf_gnb_t *required_release_gnb, OpenAPI_ngran_failure_indication_e indication,
        const char *amf_id, int area_index)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;

    OpenAPI_context_status_notification_t ContextStatusNotification;

    ogs_assert(mbs_context);
    ogs_assert(n2_info_list);

    if (!mbs_context->notify_uri) {
        ogs_error("MBS Broadcast ContextStatusNotify: no notifyUri");
        return NULL;
    }

    memset(&message, 0, sizeof(message));
    message.h.method = (char *) OGS_SBI_HTTP_METHOD_POST;
    message.h.uri = mbs_context->notify_uri;

    memset(&ContextStatusNotification, 0, sizeof(ContextStatusNotification));
    ContextStatusNotification.mbs_session_id = amf_namf_build_mbs_session_id(&mbs_context->tmgi, mbs_context->nid);

    /* a notification is for one Area Session ID: the attribute holds one (0..1), and it is the one of the context entry that
     * the notification is for
     * Basis: 3GPP TS 29.518 V19.8.0, clause 6.5.6.2.4. */
    if (mbs_context->location_dependent) {
        amf_mbs_area_item_t *item = NULL;
        int i = 0;

        ogs_list_for_each(&mbs_context->area_items, item) {
            if (i++ == area_index)
                break;
        }
        ContextStatusNotification.is_area_session_id = true;
        ContextStatusNotification.area_session_id = item ? item->area_session_id : mbs_context->area_session_id;
    }

    ContextStatusNotification.n2_mbs_sm_info_list =
        amf_namf_build_n2_mbs_sm_info_list(&message, n2_info_list);

    ContextStatusNotification.operation_status = operation_status;

    if (released_ind)
    {
        ContextStatusNotification.is_released_ind = true;
        ContextStatusNotification.released_ind = true;
    }

    if (required_release_gnb) {
        OpenAPI_global_ran_node_id_t *ran_id = build_global_ran_node_id(&required_release_gnb->plmn_id,
                required_release_gnb->gnb_id_buf, sizeof(required_release_gnb->gnb_id_buf),
                required_release_gnb->gnb_id_bit_length);

        // The gNB ID is mandatory in an ngranFailureEvent (Table 6.5.6.2.9-1): no event without it.
        if (ran_id) {
            OpenAPI_list_t *events = OpenAPI_list_create();
            OpenAPI_list_t *failure_events = OpenAPI_list_create();

            OpenAPI_list_add(failure_events, OpenAPI_ngran_failure_event_create(ran_id, indication));
            OpenAPI_list_add(events, OpenAPI_operation_event_create(
                        OpenAPI_op_event_type_NG_RAN_EVENT, NULL, failure_events));
            ContextStatusNotification.operation_events = events;
        } else
            ogs_warn("MBS Broadcast ContextStatusNotify: the gNB ID of the NG-RAN is not known, no operation event");
    }

    if (amf_id) {
        if (!ContextStatusNotification.operation_events)
            ContextStatusNotification.operation_events = OpenAPI_list_create();
        OpenAPI_list_add(ContextStatusNotification.operation_events,
                OpenAPI_operation_event_create(OpenAPI_op_event_type_AMF_CHANGE, ogs_strdup(amf_id), NULL));
    }

    message.ContextStatusNotification = &ContextStatusNotification;

    message.http.accept = (char *) (OGS_SBI_CONTENT_JSON_TYPE ","
        OGS_SBI_CONTENT_NGAP_TYPE "," OGS_SBI_CONTENT_PROBLEM_TYPE);

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

    if (ContextStatusNotification.mbs_session_id)
        OpenAPI_mbs_session_id_free(ContextStatusNotification.mbs_session_id);
    amf_namf_free_n2_mbs_sm_info_list(ContextStatusNotification.n2_mbs_sm_info_list);
    if (ContextStatusNotification.operation_events) {
        OpenAPI_lnode_t *node = NULL;

        OpenAPI_list_for_each(ContextStatusNotification.operation_events, node)
            OpenAPI_operation_event_free(node->data);
        OpenAPI_list_free(ContextStatusNotification.operation_events);
    }

    return request;
}

/*
 * Namf_MT UEReachabilityInfoNotify (TS 29.518 V18.14.0 cl.5.4.2.5.1). Builds the POST for one UE that
 * has just become reachable; the caller (amf_sbi_send_ue_reachability_info_notify(), sbi-path.c) sends
 * it to \p reachability->client.
 *
 * One UE per request, and per pending session, because the URI differs per session: the notification
 * body carries no MBS session identifier at all (table 6.3.6.2.10-1 has only the two UE lists), so the
 * consumer distinguishes sessions by the reachabilityNotifyUri it gave, and a request can therefore
 * only speak for the one session that URI belongs to.
 *
 * userLocation is not built. It is conditional in table 6.3.6.2.11-1, and this AMF has no
 * UserLocation to put there at this point: the association that makes the UE reachable carries the
 * NG-RAN side, not the encoded UserLocation structure the type wants.
 */
ogs_sbi_request_t *amf_namf_mt_build_ue_reachability_info_notify(
        amf_mbs_reachability_t *reachability, char *supi)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;

    OpenAPI_reachability_notification_data_t ReachabilityNotificationData;
    OpenAPI_reachable_ue_info_t *reachable_ue_info = NULL;
    OpenAPI_list_t *reachable_ue_list = NULL;
    OpenAPI_list_t *ue_list = NULL;

    ogs_assert(reachability);
    ogs_assert(supi);

    ue_list = OpenAPI_list_create();
    ogs_assert(ue_list);
    OpenAPI_list_add(ue_list, ogs_strdup(supi));

    reachable_ue_info = OpenAPI_reachable_ue_info_create(ue_list, NULL);
    ogs_assert(reachable_ue_info);

    reachable_ue_list = OpenAPI_list_create();
    ogs_assert(reachable_ue_list);
    OpenAPI_list_add(reachable_ue_list, reachable_ue_info);

    memset(&ReachabilityNotificationData, 0, sizeof(ReachabilityNotificationData));
    ReachabilityNotificationData.reachable_ue_list = reachable_ue_list;

    memset(&message, 0, sizeof(message));
    message.h.method = (char *) OGS_SBI_HTTP_METHOD_POST;
    message.h.uri = reachability->notify_uri;
    message.ReachabilityNotificationData = &ReachabilityNotificationData;

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

    /* One item, held in reachable_ue_info; freeing it also frees ue_list, which it owns. */
    OpenAPI_reachable_ue_info_free(reachable_ue_info);
    OpenAPI_list_free(reachable_ue_list);

    return request;
}

OpenAPI_ran_failure_t *amf_namf_build_ran_failure(const amf_gnb_t *gnb, const NGAP_Cause_t *cause)
{
    OpenAPI_global_ran_node_id_t *ran_id = NULL;
    int group, value;

    ogs_assert(gnb);
    ogs_assert(cause);

    /* The ranId is mandatory in a RanFailure: no failure without the gNB ID.
     * Basis: 3GPP TS 29.518 V19.8.0, clause 6.6.6.2.6. */
    ran_id = amf_namf_build_gnb_ran_id(gnb);
    if (!ran_id) {
        ogs_error("Namf_MBSCommunication: the gNB ID of the NG-RAN node is not known, no failure to report");
        return NULL;
    }

    /* The group is the NGAP cause group (0 radioNetwork, 1 transport, 2 nas, 3 protocol, 4 misc), the value its NGAP cause value.
     * Basis: 3GPP TS 29.571 V19.8.0, clause 5.4.4.12. */
    switch (cause->present) {
    case NGAP_Cause_PR_radioNetwork: group = 0; value = cause->choice.radioNetwork; break;
    case NGAP_Cause_PR_transport: group = 1; value = cause->choice.transport; break;
    case NGAP_Cause_PR_nas: group = 2; value = cause->choice.nas; break;
    case NGAP_Cause_PR_protocol: group = 3; value = cause->choice.protocol; break;
    case NGAP_Cause_PR_misc: group = 4; value = cause->choice.misc; break;
    default:
        ogs_error("Namf_MBSCommunication: the NGAP cause group [%d] is not one of the five", (int)cause->present);
        OpenAPI_global_ran_node_id_free(ran_id);
        return NULL;
    }

    return OpenAPI_ran_failure_create(ran_id, OpenAPI_ng_ap_cause_create(group, value), OpenAPI_ran_failure_indication_NULL);
}

ogs_sbi_request_t *amf_namf_build_mbs_comm_notify(
        const amf_mbs_comm_pending_t *pending, const amf_gnb_t *gnb, const NGAP_Cause_t *cause)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;
    OpenAPI_notification_t Notification;
    OpenAPI_ran_failure_t *ran_failure = NULL;
    OpenAPI_list_t *failure_list = NULL;

    ogs_assert(pending);
    ogs_assert(gnb);
    ogs_assert(cause);

    ran_failure = amf_namf_build_ran_failure(gnb, cause);
    if (!ran_failure) {
        ogs_error("Namf_MBSCommunication Notify: nothing to notify");
        return NULL;
    }

    memset(&message, 0, sizeof(message));
    message.h.method = (char *) OGS_SBI_HTTP_METHOD_POST;
    message.h.uri = pending->notify_uri;

    /* table 6.6.6.2.5-1: mbsSessionId (M); areaSessionId: "This IE shall be present, if present in the N2Message Transfer
     * request."; failureList (M, 1..N); notifyCorrelationId: "This IE shall be present if the same IE is present in the
     * N2Message Transfer request." Table 6.6.6.2.6-1, RanFailure: ranId (M), ranFailureCause (C): "When present, this IE
     * shall contain the NGAP failure cause received from the NG-RAN." */
    failure_list = OpenAPI_list_create();
    OpenAPI_list_add(failure_list, ran_failure);

    memset(&Notification, 0, sizeof(Notification));
    Notification.mbs_session_id = amf_namf_build_mbs_session_id(&pending->tmgi, pending->nid);
    Notification.is_area_session_id = pending->has_area_session_id;
    Notification.area_session_id = pending->area_session_id;
    Notification.failure_list = failure_list;
    Notification.notify_correlation_id = pending->notify_correlation_id;
    message.MbsCommNotification = &Notification;

    message.http.accept = (char *) (OGS_SBI_CONTENT_JSON_TYPE "," OGS_SBI_CONTENT_PROBLEM_TYPE);

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

    if (Notification.mbs_session_id)
        OpenAPI_mbs_session_id_free(Notification.mbs_session_id);
    {
        OpenAPI_lnode_t *node = NULL;

        OpenAPI_list_for_each(failure_list, node)
            OpenAPI_ran_failure_free(node->data);
        OpenAPI_list_free(failure_list);
    }

    return request;
}

ogs_sbi_request_t *amf_namf_build_mbs_comm_notify_failures(const ogs_tmgi_t *tmgi, const char *nid, bool has_area_session_id,
        uint16_t area_session_id, const char *notify_uri, const char *notify_correlation_id,
        OpenAPI_list_t *failure_list)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;
    OpenAPI_notification_t Notification;

    ogs_assert(tmgi);
    ogs_assert(notify_uri);
    ogs_assert(failure_list);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *) OGS_SBI_HTTP_METHOD_POST;
    message.h.uri = (char *)notify_uri;

    /* table 6.6.6.2.5-1: mbsSessionId (M), failureList (M, 1..N), notifyCorrelationId when the request had one; as for
     * the failures an NG-RAN node answers, with the RanFailure of the nodes the AMF could not reach */
    memset(&Notification, 0, sizeof(Notification));
    Notification.mbs_session_id = amf_namf_build_mbs_session_id(tmgi, nid);
    Notification.is_area_session_id = has_area_session_id;
    Notification.area_session_id = area_session_id;
    Notification.failure_list = failure_list;
    Notification.notify_correlation_id = (char *)notify_correlation_id;
    message.MbsCommNotification = &Notification;

    message.http.accept = (char *) (OGS_SBI_CONTENT_JSON_TYPE "," OGS_SBI_CONTENT_PROBLEM_TYPE);

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

    if (Notification.mbs_session_id)
        OpenAPI_mbs_session_id_free(Notification.mbs_session_id);

    return request;
}
