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

OpenAPI_mbs_session_id_t *amf_namf_build_mbs_session_id(const ogs_tmgi_t *tmgi)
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

    return OpenAPI_mbs_session_id_create(Tmgi, NULL, tmgi->nid[0] ? ogs_strdup(tmgi->nid) : NULL);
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
 * TS 29.518 V19.8.0 table 6.5.6.2.8-1: “This IE shall be present to contain the NF Instance ID of the AMF sending the Context Status Notify Request message if the operation event type indicates an AMF change event.”
 */
ogs_sbi_request_t *amf_namf_build_mbs_broadcast_amf_change_notify(amf_mbs_context_t *mbs_context)
{
    OpenAPI_context_status_notification_t ContextStatusNotification;
    OpenAPI_operation_event_t event;
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;

    ogs_assert(mbs_context);
    ogs_assert(mbs_context->notify_uri);
    ogs_assert(ogs_sbi_self()->nf_instance);

    memset(&event, 0, sizeof(event));
    event.op_event_type = OpenAPI_op_event_type_AMF_CHANGE;
    event.amf_id = ogs_sbi_self()->nf_instance->id;

    memset(&ContextStatusNotification, 0, sizeof(ContextStatusNotification));
    ContextStatusNotification.mbs_session_id = amf_namf_build_mbs_session_id(&mbs_context->tmgi);
    ContextStatusNotification.operation_events = OpenAPI_list_create();
    ogs_assert(ContextStatusNotification.operation_events);
    OpenAPI_list_add(ContextStatusNotification.operation_events, &event);
    /* one only, as in the other notifications */
    if (mbs_context->location_dependent && ogs_list_count(&mbs_context->area_items) <= 1) {
        ContextStatusNotification.is_area_session_id = true;
        ContextStatusNotification.area_session_id = mbs_context->area_session_id;
    }

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.uri = mbs_context->notify_uri;
    message.ContextStatusNotification = &ContextStatusNotification;
    message.http.accept = (char *)(OGS_SBI_CONTENT_JSON_TYPE "," OGS_SBI_CONTENT_PROBLEM_TYPE);
    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

    if (ContextStatusNotification.mbs_session_id)
        OpenAPI_mbs_session_id_free(ContextStatusNotification.mbs_session_id);
    OpenAPI_list_free(ContextStatusNotification.operation_events);
    return request;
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
    ContextStatusNotification.mbs_session_id = amf_namf_build_mbs_session_id(&mbs_context->tmgi);

    /* TS 29.518 Table 6.5.6.2.4-1, areaSessionId: "This IE shall be present if this is a Location dependent
     * broadcast MBS service." */
    // The attribute holds one Area Session ID (cardinality 0..1): it is set when the session has one. With several, the
    // notification cannot name one, and none is set (see the commit that introduced the list of Area Session IDs).
    if (mbs_context->location_dependent && ogs_list_count(&mbs_context->area_items) <= 1) {
        ContextStatusNotification.is_area_session_id = true;
        ContextStatusNotification.area_session_id = mbs_context->area_session_id;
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

/* TS 29.518 V19.8.0 clause 5.4.2.5.1: "The UEReachabilityInfoNotify service operation shall be invoked by the AMF to send a
 * notification towards the notification URI for the UE(s) which are reachable or do not respond to paging." The body names
 * no MBS session (table 6.3.6.2.10-1): the consumer knows it by the URI it gave. */
ogs_sbi_request_t *amf_namf_mt_build_ue_reachability_info_notify(
        char *notify_uri, amf_ue_t *reachable_ue, OpenAPI_list_t *unreachable_ue_list)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;
    OpenAPI_reachability_notification_data_t ReachabilityNotificationData;
    OpenAPI_reachable_ue_info_t *reachable_ue_info = NULL;
    OpenAPI_list_t *reachable_ue_list = NULL;

    ogs_assert(notify_uri);
    ogs_assert(reachable_ue || unreachable_ue_list);

    if (reachable_ue) {
        OpenAPI_list_t *ue_list = OpenAPI_list_create();
        OpenAPI_user_location_t *user_location = ogs_calloc(1, sizeof(*user_location));

        ogs_assert(ue_list);
        OpenAPI_list_add(ue_list, ogs_strdup(reachable_ue->supi));
        ogs_assert(user_location);
        user_location->nr_location = ogs_sbi_build_nr_location(&reachable_ue->nr_tai, &reachable_ue->nr_cgi);
        ogs_assert(user_location->nr_location);
        if (reachable_ue->ue_location_timestamp)
            user_location->nr_location->ue_location_timestamp = ogs_sbi_gmtime_string(reachable_ue->ue_location_timestamp);
        reachable_ue_info = OpenAPI_reachable_ue_info_create(ue_list, user_location);
        ogs_assert(reachable_ue_info);
        reachable_ue_list = OpenAPI_list_create();
        ogs_assert(reachable_ue_list);
        OpenAPI_list_add(reachable_ue_list, reachable_ue_info);
    }

    memset(&ReachabilityNotificationData, 0, sizeof(ReachabilityNotificationData));
    ReachabilityNotificationData.reachable_ue_list = reachable_ue_list;
    ReachabilityNotificationData.unreachable_ue_list = unreachable_ue_list;

    memset(&message, 0, sizeof(message));
    message.h.method = (char *) OGS_SBI_HTTP_METHOD_POST;
    message.h.uri = notify_uri;
    message.ReachabilityNotificationData = &ReachabilityNotificationData;

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

    if (reachable_ue) {
        OpenAPI_reachable_ue_info_free(reachable_ue_info);      /* with its ue_list and user_location */
        OpenAPI_list_free(reachable_ue_list);
    }

    return request;
}

OpenAPI_ran_failure_t *amf_namf_build_ran_failure(OpenAPI_global_ran_node_id_t *ran_id, const NGAP_Cause_t *cause,
        OpenAPI_ran_failure_indication_e indication)
{
    int group, value;

    if (!ran_id) {
        /* ranId is mandatory in a RanFailure (table 6.6.6.2.6-1): no failure without it */
        ogs_error("Namf_MBSCommunication: the gNB ID of the NG-RAN node is not known, its failure is not reported");
        return NULL;
    }
    if (!cause)
        return OpenAPI_ran_failure_create(ran_id, NULL, indication);

    /* TS 29.571 V18.12.0 table 5.4.4.12-1, NgApCause group: "The value of this IE shall equal to the ASN.1 value of the
     * specified NGAP cause group." with the values 0 radioNetwork, 1 transport, 2 nas, 3 protocol, 4 misc; value: "This IE
     * shall carry the NG AP cause value in specific cause group identified by the "group" attribute" */
    switch (cause->present) {
    case NGAP_Cause_PR_radioNetwork: group = 0; value = cause->choice.radioNetwork; break;
    case NGAP_Cause_PR_transport: group = 1; value = cause->choice.transport; break;
    case NGAP_Cause_PR_nas: group = 2; value = cause->choice.nas; break;
    case NGAP_Cause_PR_protocol: group = 3; value = cause->choice.protocol; break;
    case NGAP_Cause_PR_misc: group = 4; value = cause->choice.misc; break;
    default:
        ogs_error("Namf_MBSCommunication Notify: the NGAP cause group [%d] is not one of the five", (int)cause->present);
        OpenAPI_global_ran_node_id_free(ran_id);
        return NULL;
    }

    return OpenAPI_ran_failure_create(ran_id, OpenAPI_ng_ap_cause_create(group, value), OpenAPI_ran_failure_indication_NULL);
}

void amf_namf_ran_failure_list_free(OpenAPI_list_t *failure_list)
{
    OpenAPI_lnode_t *node = NULL;

    if (!failure_list)
        return;
    OpenAPI_list_for_each(failure_list, node)
        OpenAPI_ran_failure_free(node->data);
    OpenAPI_list_free(failure_list);
}

ogs_sbi_request_t *amf_namf_build_mbs_comm_notify(const ogs_tmgi_t *tmgi, bool has_area_session_id,
        uint16_t area_session_id, const char *notify_uri, const char *notify_correlation_id, OpenAPI_list_t *failure_list)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;
    OpenAPI_notification_t Notification;

    ogs_assert(tmgi);
    ogs_assert(notify_uri);
    ogs_assert(failure_list && failure_list->count);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *) OGS_SBI_HTTP_METHOD_POST;
    message.h.uri = (char *)notify_uri;

    /* table 6.6.6.2.5-1: mbsSessionId (M); areaSessionId: "This IE shall be present, if present in the N2Message Transfer
     * request."; failureList (M, 1..N); notifyCorrelationId: "This IE shall be present if the same IE is present in the
     * N2Message Transfer request." */
    memset(&Notification, 0, sizeof(Notification));
    Notification.mbs_session_id = amf_namf_build_mbs_session_id(tmgi);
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

ogs_sbi_response_t *amf_namf_build_mbs_n2_message_transfer_response(
        OpenAPI_n2_information_transfer_result_e result, uint64_t features, OpenAPI_list_t *failure_list)
{
    ogs_sbi_message_t message;
    ogs_sbi_response_t *response = NULL;
    OpenAPI_mbs_n2_message_transfer_rsp_data_t MbsN2MessageTransferRspData;

    memset(&message, 0, sizeof(message));
    memset(&MbsN2MessageTransferRspData, 0, sizeof(MbsN2MessageTransferRspData));

    /* TS 29.518 V19.8.0 clause 5.7.2.2: “On success, the AMF shall respond with a "200 OK" status code with
     * MbsN2MessageTransferRspData data structure.” and TS 29.500 V19.7.1 clause 6.6.2: "The server shall include the
     * attribute of the SupportedFeatures data type defined in TS 29.571 [13] indicating those features in the
     * successful response to the custom operation or notification." */
    MbsN2MessageTransferRspData.result = result;
    if (features)
        MbsN2MessageTransferRspData.supported_features = ogs_uint64_to_string(features);
    MbsN2MessageTransferRspData.failure_list = failure_list;
    message.MbsN2MessageTransferRspData = &MbsN2MessageTransferRspData;

    response = ogs_sbi_build_response(&message, OGS_SBI_HTTP_STATUS_OK);
    ogs_expect(response);

    if (MbsN2MessageTransferRspData.supported_features)
        ogs_free(MbsN2MessageTransferRspData.supported_features);
    return response;
}
