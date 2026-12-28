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

#include "namf-build.h"
#include "gsm-build.h"
#include "ngap-build.h"
#include "mbs-join.h"

ogs_sbi_request_t *smf_namf_comm_build_n1_n2_message_transfer(
        smf_sess_t *sess, smf_n1_n2_message_transfer_param_t *param)
{
    int i;
    smf_ue_t *smf_ue = NULL;

    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;

    ogs_sbi_server_t *server = NULL;
    ogs_sbi_header_t header;

    OpenAPI_n1_n2_message_transfer_req_data_t N1N2MessageTransferReqData;

    OpenAPI_n1_message_container_t n1MessageContainer;
    OpenAPI_ref_to_binary_data_t n1MessageContent;

    OpenAPI_n2_info_container_t n2InfoContainer;
    OpenAPI_n2_sm_information_t smInfo;
    OpenAPI_n2_info_content_t n2InfoContent;
    OpenAPI_ref_to_binary_data_t ngapData;

    ogs_assert(sess);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);
    ogs_assert(smf_ue->supi);

    ogs_assert(param);
    ogs_assert(param->state);
    ogs_assert(param->n1smbuf || param->n2smbuf);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.service.name =
        OpenAPI_service_name_ToString(OpenAPI_service_name_namf_comm);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_UE_CONTEXTS;
    message.h.resource.component[1] = smf_ue->supi;
    message.h.resource.component[2] =
        (char *)OGS_SBI_RESOURCE_NAME_N1_N2_MESSAGES;
    message.N1N2MessageTransferReqData = &N1N2MessageTransferReqData;

    memset(&N1N2MessageTransferReqData, 0, sizeof(N1N2MessageTransferReqData));
    N1N2MessageTransferReqData.is_pdu_session_id = true;
    N1N2MessageTransferReqData.pdu_session_id = sess->psi;

    if (param->n1smbuf) {
        N1N2MessageTransferReqData.n1_message_container = &n1MessageContainer;

        memset(&n1MessageContainer, 0, sizeof(n1MessageContainer));
        n1MessageContainer.n1_message_class = OpenAPI_n1_message_class_SM;
        n1MessageContainer.n1_message_content = &n1MessageContent;

        memset(&n1MessageContent, 0, sizeof(n1MessageContent));
        n1MessageContent.content_id = (char *)OGS_SBI_CONTENT_5GNAS_SM_ID;

        message.part[message.num_of_part].pkbuf = param->n1smbuf;
        message.part[message.num_of_part].content_id =
            (char *)OGS_SBI_CONTENT_5GNAS_SM_ID;
        message.part[message.num_of_part].content_type =
            (char *)OGS_SBI_CONTENT_5GNAS_TYPE;
        message.num_of_part++;
    }

    if (param->n2smbuf) {
        N1N2MessageTransferReqData.n2_info_container = &n2InfoContainer;

        memset(&n2InfoContainer, 0, sizeof(n2InfoContainer));
        n2InfoContainer.n2_information_class = OpenAPI_n2_information_class_SM;
        n2InfoContainer.sm_info = &smInfo;

        memset(&smInfo, 0, sizeof(smInfo));
        smInfo.pdu_session_id = sess->psi;
        smInfo.n2_info_content = &n2InfoContent;

        memset(&n2InfoContent, 0, sizeof(n2InfoContent));
        switch (param->state) {
        case SMF_UE_REQUESTED_PDU_SESSION_ESTABLISHMENT:
        case SMF_NETWORK_TRIGGERED_SERVICE_REQUEST:
            n2InfoContent.ngap_ie_type = OpenAPI_ngap_ie_type_PDU_RES_SETUP_REQ;
            break;
        case SMF_NETWORK_REQUESTED_PDU_SESSION_MODIFICATION:
        case SMF_NETWORK_REQUESTED_QOS_FLOW_MODIFICATION:
        /* TEST-ONLY, NON-STANDARD BRIDGE (src/smf/test-only-mbs-join.h): a PDU Session Resource Modify Request
         * Transfer, as a requested QoS flow modification */
        case SMF_TEST_ONLY_MBS_JOIN_TRIGGER:
            n2InfoContent.ngap_ie_type = OpenAPI_ngap_ie_type_PDU_RES_MOD_REQ;
            break;
        case SMF_UE_OR_NETWORK_REQUESTED_PDU_SESSION_RELEASE:
        case SMF_ERROR_INDICATON_RECEIVED_FROM_5G_AN:
            n2InfoContent.ngap_ie_type = OpenAPI_ngap_ie_type_PDU_RES_REL_CMD;
            break;
        default:
            ogs_fatal("Unexpected state [%d]", param->state);
            ogs_assert_if_reached();
        }
        n2InfoContent.ngap_data = &ngapData;

        memset(&ngapData, 0, sizeof(ngapData));
        ngapData.content_id = (char *)OGS_SBI_CONTENT_NGAP_SM_ID;

        message.part[message.num_of_part].pkbuf = param->n2smbuf;
        message.part[message.num_of_part].content_id =
            (char *)OGS_SBI_CONTENT_NGAP_SM_ID;
        message.part[message.num_of_part].content_type =
            (char *)OGS_SBI_CONTENT_NGAP_TYPE;
        message.num_of_part++;
    }

    if (param->n1n2_failure_txf_notif_uri == true) {
        server = ogs_sbi_server_first();
        ogs_assert(server);

        memset(&header, 0, sizeof(header));
        header.service.name = (char *)OGS_SBI_SERVICE_NAME_NSMF_CALLBACK;
        header.api.version = (char *)OGS_SBI_API_V1;
        header.resource.component[0] =
                (char *)OGS_SBI_RESOURCE_NAME_N1_N2_FAILURE_NOTIFY;
        N1N2MessageTransferReqData.n1n2_failure_txf_notif_uri =
            ogs_sbi_server_uri(server, &header);
        ogs_assert(N1N2MessageTransferReqData.n1n2_failure_txf_notif_uri);
    }

    if (param->skip_ind == true) {
        N1N2MessageTransferReqData.is_skip_ind = true;
        N1N2MessageTransferReqData.skip_ind = true;
    }

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

    for (i = 0; i < message.num_of_part; i++)
        if (message.part[i].pkbuf)
            ogs_pkbuf_free(message.part[i].pkbuf);

    if (N1N2MessageTransferReqData.n1n2_failure_txf_notif_uri)
        ogs_free(N1N2MessageTransferReqData.n1n2_failure_txf_notif_uri);

    return request;
}

ogs_sbi_request_t *smf_namf_callback_build_sm_context_status(
        smf_sess_t *sess, void *data)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;

    OpenAPI_sm_context_status_notification_t SmContextStatusNotification;
    OpenAPI_status_info_t StatusInfo;

    ogs_assert(sess);
    ogs_assert(sess->sm_context_status_uri);

    memset(&StatusInfo, 0, sizeof(StatusInfo));
    StatusInfo.resource_status = OpenAPI_resource_status_RELEASED;

    memset(&SmContextStatusNotification, 0,
            sizeof(SmContextStatusNotification));
    SmContextStatusNotification.status_info = &StatusInfo;

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.uri = sess->sm_context_status_uri;

    message.SmContextStatusNotification = &SmContextStatusNotification;

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

    return request;
}

/* The MBS service area of a broadcast context request: mbsServiceAreaInfoList, one entry carrying this session's
 * area_session_id and service area, when the session is location dependent, and mbsServiceArea otherwise. The two
 * are mutually exclusive (TS 29.518 V18.14.0 table 6.5.6.2.2-1 NOTE 1 and table 6.5.6.2.5-1 NOTE), and sending
 * mbsServiceArea unconditionally would claim location-independent delivery for every session whatever was
 * requested. See smf_nmbsmf_handle_mbs_session_create() (TS 29.532 cl.5.3.2.2.1). */
static void smf_namf_build_mbs_service_area(smf_mbs_sess_t *mbs_sess, const char *operation,
        OpenAPI_mbs_service_area_t **mbs_service_area, OpenAPI_list_t **mbs_service_area_info_list)
{
    OpenAPI_plmn_id_t *plmn_id_copy = NULL;
    OpenAPI_tai_t *tai_list_item = NULL;
    OpenAPI_list_t *tai_list = NULL;
    OpenAPI_list_t *ncgi_list = NULL;
    OpenAPI_list_t *intended_list = NULL;

    // Forward the TAI list and NCGI-TAI list this session's own MBS Session Create request actually
    // carried (mbs_sess->mbs_service_area->tai_list/ncgi_tai_list, populated by
    // smf_nmbsmf_handle_mbs_session_create() from the request's own tai_list/ncgi_list) instead of a
    // synthetic single-entry list: a fabricated area does not reflect what was requested and would
    // send the broadcast to the wrong TAIs/cells.
    if (mbs_sess->mbs_service_area && mbs_sess->mbs_service_area->tai_list) {
        ogs_tai_t *tai = NULL;

        tai_list = OpenAPI_list_create();
        ogs_list_for_each(mbs_sess->mbs_service_area->tai_list, tai) {
            plmn_id_copy = OpenAPI_plmn_id_create(
                    ogs_plmn_id_mcc_string(&tai->plmn_id),
                    ogs_plmn_id_mnc_string(&tai->plmn_id));
            tai_list_item = OpenAPI_tai_create(plmn_id_copy,
                    tai->tac ? ogs_strdup(tai->tac) : NULL,
                    tai->nid ? ogs_strdup(tai->nid) : NULL);
            OpenAPI_list_add(tai_list, tai_list_item);
        }
    }

    if (mbs_sess->mbs_service_area && mbs_sess->mbs_service_area->ncgi_tai_list) {
        ogs_ncgi_tai_t *ncgi_tai = NULL;
        ncgi_list = OpenAPI_list_create();
        ogs_list_for_each(mbs_sess->mbs_service_area->ncgi_tai_list, ncgi_tai) {
            OpenAPI_tai_t *api_tai = OpenAPI_tai_create(
                    OpenAPI_plmn_id_create(
                            ogs_plmn_id_mcc_string(&ncgi_tai->tai.plmn_id),
                            ogs_plmn_id_mnc_string(&ncgi_tai->tai.plmn_id)),
                    ncgi_tai->tai.tac ? ogs_strdup(ncgi_tai->tai.tac) : NULL,
                    ncgi_tai->tai.nid ? ogs_strdup(ncgi_tai->tai.nid) : NULL);
            OpenAPI_list_t *cell_list = OpenAPI_list_create();
            ogs_ncgi_t *ncgi = NULL;
            ogs_list_for_each(&ncgi_tai->cell_list, ncgi) {
                OpenAPI_list_add(cell_list, OpenAPI_ncgi_create(
                        OpenAPI_plmn_id_create(
                                ogs_plmn_id_mcc_string(&ncgi->plmn_id),
                                ogs_plmn_id_mnc_string(&ncgi->plmn_id)),
                        ncgi->nr_cell_id ? ogs_strdup(ncgi->nr_cell_id) : NULL,
                        ncgi->nid ? ogs_strdup(ncgi->nid) : NULL));
            }
            OpenAPI_list_add(ncgi_list, OpenAPI_ncgi_tai_create(api_tai, cell_list));
        }
    }

    if (!tai_list && !ncgi_list)
        ogs_error("MBS Broadcast %s: no TAI or NCGI in this session's own MBS Service Area", operation);

    /* The NR NTN Intended Service Areas are transferred as they came (TS 29.571 V19.8.0 clause 5.9.4.4, NOTE 2). A
     * location dependent MBS service over NR NTN is not supported (TS 23.247 V19.3.0 clause 6.21, NOTE 3), so the
     * areas of a location dependent session are not forwarded. */
    if (mbs_sess->mbs_service_area && mbs_sess->mbs_service_area->intended_area_list) {
        if (mbs_sess->location_dependent) {
            ogs_warn("MBS Broadcast %s: the NR NTN Intended Service Area of a location dependent MBS session is not "
                    "forwarded", operation);
        } else {
            ogs_intended_service_area_t *isa = NULL;

            intended_list = OpenAPI_list_create();
            ogs_list_for_each(mbs_sess->mbs_service_area->intended_area_list, isa)
                OpenAPI_list_add(intended_list, ogs_strdup(isa->bytes));
        }
    }

    if (mbs_sess->location_dependent) {
        *mbs_service_area_info_list = OpenAPI_list_create();
        OpenAPI_list_add(*mbs_service_area_info_list,
                OpenAPI_mbs_service_area_info_create(mbs_sess->area_session_id,
                        OpenAPI_mbs_service_area_create(ncgi_list, tai_list, NULL)));
    } else {
        *mbs_service_area = OpenAPI_mbs_service_area_create(ncgi_list, tai_list, intended_list);
    }

}

/* The notification URI of the broadcast MBS session context at \p amf, if any: its id is the last segment of the URI (the
 * URI is the provider's own, TS 29.518 V19.8.0 table 6.5.6.2.2-1: “the notification URI where to be notified about the
 * status change”), so that the notification tells which AMF it comes from. To be freed. */
static char *mbs_context_notify_uri(const smf_mbs_amf_t *amf)
{
    char *notify_uri = NULL, *amf_id_string = NULL;
    ogs_sbi_server_t *server = ogs_sbi_server_first();
    ogs_sbi_header_t header;

    ogs_assert(server);

    memset(&header, 0, sizeof(header));
    header.service.name = (char *) OGS_SBI_SERVICE_NAME_NAMF_MBS_BC;
    header.api.version = (char *) OGS_SBI_API_V1;
    header.resource.component[0] =
            (char *) OGS_SBI_RESOURCE_NAME_MBS_CONTEXT_STATUS_NOTIFY;
    if (amf) {
        amf_id_string = ogs_msprintf("%u", amf->id);
        header.resource.component[1] = amf_id_string;
    }
    notify_uri = ogs_sbi_server_uri(server, &header);
    ogs_assert(notify_uri);
    if (amf_id_string)
        ogs_free(amf_id_string);

    return notify_uri;
}

/* Namf_MBSBroadcast Service API */

ogs_sbi_request_t *smf_namf_build_mbs_broadcast_context_create_request(
        smf_mbs_sess_t *mbs_sess, void *data)
{
    ogs_debug("Building MBS Broadcast ContextCreate request");

    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;

    OpenAPI_context_create_req_data_t *ContextCreateReqData = NULL;

    char *mcc, *mnc;
    OpenAPI_plmn_id_t *plmn_id = NULL;
    OpenAPI_tmgi_t *tmgi = NULL;
    OpenAPI_mbs_session_id_t *mbs_session_id = NULL;

    // mbsServiceArea / mbsServiceAreaInfoList
    OpenAPI_mbs_service_area_t *mbs_service_area = NULL;
    OpenAPI_list_t *mbs_service_area_info_list = NULL;

    OpenAPI_n2_mbs_sm_info_t *n2_mbs_sm_info = NULL;
    OpenAPI_ref_to_binary_data_t *ngap_data = NULL;

    char *notify_uri = NULL;

    ogs_sbi_nf_instance_t *nf_instance = NULL;
    const ogs_s_nssai_t *self_s_nssai = NULL;
    OpenAPI_snssai_t *snssai = NULL;

    ogs_assert(mbs_sess);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *) OGS_SBI_HTTP_METHOD_POST;
    message.h.service.name = (char *) OGS_SBI_SERVICE_NAME_NAMF_MBS_BC;
    message.h.api.version = (char *) OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *) OGS_SBI_RESOURCE_NAME_MBS_CONTEXTS;

    memset(&ContextCreateReqData, 0, sizeof(ContextCreateReqData));

    // mbsSessionId
    mcc = ogs_plmn_id_mcc_string(&mbs_sess->tmgi->plmn_id);
    mnc = ogs_plmn_id_mnc_string(&mbs_sess->tmgi->plmn_id);
    plmn_id = OpenAPI_plmn_id_create(mcc, mnc);

    tmgi = OpenAPI_tmgi_create(ogs_strdup(mbs_sess->tmgi->mbs_service_id), plmn_id);

    // TS 29.518 V18.14.0 table 6.5.6.2.2-1 (mbsSessionId): the TMGI together with the NID of an SNPN
    mbs_session_id = OpenAPI_mbs_session_id_create(tmgi, NULL,
            mbs_sess->mbs_session_id.nid ? ogs_strdup(mbs_sess->mbs_session_id.nid) : NULL);

    // mbsServiceArea / mbsServiceAreaInfoList (mutually exclusive, TS29518_Namf_MBSBroadcast.yaml's own
    // ContextCreateReqData schema)
    smf_namf_build_mbs_service_area(mbs_sess, "ContextCreate", &mbs_service_area, &mbs_service_area_info_list);

    // n2MbsSmInfo. ranId (added to OpenAPI_n2_mbs_sm_info_t by the schema-collision fix this session --
    // see namf-build.c's own account in src/amf/) is NULL here deliberately, not a stopgap: TS 29.518
    // cl.5.6.2.5 only requires it to identify "the NG-RAN node that generated" a container, which only
    // applies to a container carried on a *response* coming from a gNB -- this is the SMF's own outgoing
    // ContextCreate *request*, which has no responding gNB to identify yet.
    ngap_data = OpenAPI_ref_to_binary_data_create(ogs_strdup((char *) OGS_SBI_CONTENT_NGAP_SM_ID));
    n2_mbs_sm_info = OpenAPI_n2_mbs_sm_info_create(OpenAPI_ngap_ie_type_MBS_SES_REQ, ngap_data, NULL);

    // notifyUri
    notify_uri = mbs_context_notify_uri(data);

    // snssai: TS 29.518 V18.14.0 table 6.5.6.2.2-1, row snssai: "This IE shall be included to indicate the
    // S-NSSAI of the MBS session." and NOTE 2: "If an MB-SMF does not receive the S-NSSAI from the NEF/MBSF,
    // the MB-SMF shall include a pre-configured default SNSSAI." The S-NSSAI of the Create request is used;
    // without one, the default one of this SMF, checked to exist by the Create handler.
    if (mbs_sess->has_s_nssai) {
        snssai = smf_mbs_sess_build_snssai(mbs_sess);
    } else {
        self_s_nssai = smf_mbs_default_s_nssai();
        snssai = OpenAPI_snssai_create(self_s_nssai->sst,
                self_s_nssai->sd.v != OGS_S_NSSAI_NO_SD_VALUE ?
                    ogs_s_nssai_sd_to_string(self_s_nssai->sd) : NULL);
    }

    /* TS 29.518 V18.14.0 cl. 5.6.2.2: "The NF Service Consumer may also include the maxResponseTime IE" and "The
     * NF Service Consumer may also include the MB-SMF instance ID and MB-SMF service instance ID to enable the AMF
     * subscribing to the MB-SMF status notifications." The time is the operator's setting (smf.maxResponseTime);
     * the instance ID is this SMF's, the service instance ID that of its Nmbsmf_MBSSession service. */
    {
        int max_response_time = 0;
        bool has_max_response_time = smf_mbs_max_response_time(&max_response_time);
        ogs_sbi_nf_service_t *mbs_session_service = NULL;

        nf_instance = ogs_sbi_self()->nf_instance;
        ogs_assert(nf_instance);
        mbs_session_service = ogs_sbi_nf_service_find_by_name(nf_instance, OpenAPI_service_name_nmbsmf_mbssession);

        ContextCreateReqData = OpenAPI_context_create_req_data_create(mbs_session_id, mbs_service_area_info_list,
            false, mbs_service_area, n2_mbs_sm_info, notify_uri, has_max_response_time, max_response_time, snssai,
            nf_instance->id ? ogs_strdup(nf_instance->id) : NULL,
            (mbs_session_service && mbs_session_service->id) ? ogs_strdup(mbs_session_service->id) : NULL,
            mbs_sess->associated_session_id ? OpenAPI_associated_session_id_copy(NULL, mbs_sess->associated_session_id) : NULL);
    }

    message.ContextCreateReqData = ContextCreateReqData;

    message.part[message.num_of_part].pkbuf = ngap_build_mbs_session_setup_or_modification_request_transfer(
            mbs_sess, data ? ((const smf_mbs_amf_t *)data)->nf_instance_id : NULL);
    if (message.part[message.num_of_part].pkbuf) {
        message.part[message.num_of_part].content_id = (char *) OGS_SBI_CONTENT_NGAP_SM_ID;
        message.part[message.num_of_part].content_type = (char *) OGS_SBI_CONTENT_NGAP_TYPE;
        message.num_of_part++;
    }

    message.http.accept = (char *) (OGS_SBI_CONTENT_JSON_TYPE ","
        OGS_SBI_CONTENT_NGAP_TYPE "," OGS_SBI_CONTENT_PROBLEM_TYPE);

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

cleanup:
    if (ContextCreateReqData)
        OpenAPI_context_create_req_data_free(ContextCreateReqData);

    return request;
}

/* TS 29.518 V17.11.0 clause 5.6.2.3, Namf_MBSBroadcast ContextRelease */
ogs_sbi_request_t *smf_namf_build_mbs_broadcast_context_delete_request(
        smf_mbs_sess_t *mbs_sess, void *data)
{
    ogs_debug("Building MBS Broadcast ContextDelete request");

    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;

    smf_mbs_amf_t *amf = data;

    ogs_assert(mbs_sess);
    ogs_assert(amf);
    ogs_assert(amf->mbs_context_ref);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *) OGS_SBI_HTTP_METHOD_DELETE;
    message.h.service.name = (char *) OGS_SBI_SERVICE_NAME_NAMF_MBS_BC;
    message.h.api.version = (char *) OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *) OGS_SBI_RESOURCE_NAME_MBS_CONTEXTS;
    message.h.resource.component[1] = amf->mbs_context_ref;

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

    return request;
}

/*
 * 3GPP TS 29.518 V18.14.0 cl. 5.6.2.3 - Namf_MBSBroadcast Service API - ContextUpdate service operation
 *
 * "The NF Service Consumer shall send a POST request targeting the individual Broadcast MBS session context
 * resource to be updated in the AMF. The content of the POST request may contain the following information:
 * N2 MBS Session Management container (see MBS Session Setup or Modification Request Transfer IE in TS 38.413);
 * Notification URI ...; updated MBS service area, for a Local broadcast MBS session; updated list of Area
 * Session ID and related MBS service area, for a Location dependent broadcast MBS session; the
 * n2MbsInfoChangeInd IE set to "true" or "false" to indicate to the AMF whether the information within the N2 MBS
 * Session Management container has changed or not for the MBS session". "The NF Service Consumer may also include
 * the maxResponseTime IE in the request". The resource is {apiRoot}/namf-mbs-bc/<apiVersion>/mbscontexts/
 * {mbsContextRef}/update (table 6.5.3.2.4.1-1, custom operation "update", POST).
 */
ogs_sbi_request_t *smf_namf_build_mbs_broadcast_context_update_request(
        smf_mbs_sess_t *mbs_sess, void *data)
{
    smf_namf_context_update_param_t *param = data;
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;
    OpenAPI_context_update_req_data_t *ContextUpdateReqData = NULL;
    OpenAPI_mbs_service_area_t *mbs_service_area = NULL;
    OpenAPI_list_t *mbs_service_area_info_list = NULL;
    OpenAPI_n2_mbs_sm_info_t *n2_mbs_sm_info = NULL;
    ogs_pkbuf_t *n2_pkbuf = NULL;
    OpenAPI_list_t *ran_id_list = NULL;
    char *notify_uri = NULL;
    int max_response_time = 0;
    bool has_max_response_time;
    int i;

    ogs_debug("Building MBS Broadcast ContextUpdate request");

    ogs_assert(mbs_sess);
    ogs_assert(param);
    ogs_assert(param->amf);
    ogs_assert(param->amf->mbs_context_ref);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *) OGS_SBI_HTTP_METHOD_POST;
    message.h.service.name = (char *) OGS_SBI_SERVICE_NAME_NAMF_MBS_BC;
    message.h.api.version = (char *) OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *) OGS_SBI_RESOURCE_NAME_MBS_CONTEXTS;
    message.h.resource.component[1] = param->amf->mbs_context_ref;
    message.h.resource.component[2] = (char *) OGS_SBI_RESOURCE_NAME_UPDATE;

    if (param->service_area)
        smf_namf_build_mbs_service_area(mbs_sess, "ContextUpdate", &mbs_service_area, &mbs_service_area_info_list);

    /* the N2 container: the information the NG-RANs are to use now */
    n2_pkbuf = ngap_build_mbs_session_modification_request_transfer(mbs_sess, param->amf->nf_instance_id,
            param->n3mb_path_failure);
    if (n2_pkbuf) {
        n2_mbs_sm_info = OpenAPI_n2_mbs_sm_info_create(OpenAPI_ngap_ie_type_MBS_SES_REQ,
                OpenAPI_ref_to_binary_data_create(ogs_strdup((char *) OGS_SBI_CONTENT_NGAP_SM_ID)), NULL);
        message.part[message.num_of_part].pkbuf = n2_pkbuf;
        message.part[message.num_of_part].content_id = (char *) OGS_SBI_CONTENT_NGAP_SM_ID;
        message.part[message.num_of_part].content_type = (char *) OGS_SBI_CONTENT_NGAP_TYPE;
        message.num_of_part++;
    }

    /* ranIdList (table 6.5.6.2.5-1): "This IE may be included when the MBS session update is to be performed only in
     * a list of specific NG-RAN(s) as specified in clause 8.3.2.3 of TS 23.527." */
    for (i = 0; i < param->num_ran_ids; i++) {
        cJSON *json = cJSON_Parse(param->ran_ids[i]);
        OpenAPI_global_ran_node_id_t *ran = json ? OpenAPI_global_ran_node_id_parseFromJSON(json) : NULL;

        if (json)
            cJSON_Delete(json);
        if (!ran) {
            ogs_error("MBS Broadcast ContextUpdate: NG-RAN ID [%s] cannot be read", param->ran_ids[i]);
            continue;
        }
        if (!ran_id_list)
            ran_id_list = OpenAPI_list_create();
        OpenAPI_list_add(ran_id_list, ran);
    }

    has_max_response_time = smf_mbs_max_response_time(&max_response_time);

    /* The alternative AMF has not received the ContextCreate, which gave the URI to the AMF that failed.
     * TS 29.518 V19.8.0 table 6.5.6.2.5-1: “When present, this IE shall contain the notification URI where to be notified
     * about the status change of the broadcast MBS session context.” */
    if (param->no_ngap_signalling)
        notify_uri = mbs_context_notify_uri(param->amf);

    /* noNgapSignallingInd (table 6.5.6.2.5-1): "This IE may be present during the restoration procedure to select an
     * alternative AMF for a Broadcast MBS Session at AMF failure as specified in clause 8.3.2.4 of TS 23.527" */
    ContextUpdateReqData = OpenAPI_context_update_req_data_create(false, mbs_service_area, mbs_service_area_info_list,
            n2_mbs_sm_info, ran_id_list,
            param->no_ngap_signalling, param->no_ngap_signalling, notify_uri,
            has_max_response_time, max_response_time, !param->no_n2_info_change_ind, param->n2_info_changed);
    message.ContextUpdateReqData = ContextUpdateReqData;

    message.http.accept = (char *) (OGS_SBI_CONTENT_JSON_TYPE ","
        OGS_SBI_CONTENT_NGAP_TYPE "," OGS_SBI_CONTENT_PROBLEM_TYPE);

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

    if (ContextUpdateReqData)
        OpenAPI_context_update_req_data_free(ContextUpdateReqData);
    /* the request holds a copy of the part */
    if (n2_pkbuf)
        ogs_pkbuf_free(n2_pkbuf);

    return request;
}

/* The QoS flow with the most demanding ARP: the lowest priority level (TS 23.501 clause 5.7.2.2)
 * [Implementation-defined] Jaime (UPV): the most demanding 5QI is the one of that flow; no clause orders the 5QIs for paging. */
static smf_mbs_qos_flow_t *most_demanding_flow(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_qos_flow_t *flow = NULL, *most_demanding = NULL;

    ogs_list_for_each(&mbs_sess->mbs_qos_flow_list, flow)
        if (!most_demanding || (flow->arp_present &&
                    (!most_demanding->arp_present || flow->arp_priority_level < most_demanding->arp_priority_level)))
            most_demanding = flow;
    return most_demanding;
}

static bool has_mbs_service_area(smf_mbs_sess_t *mbs_sess)
{
    return mbs_sess->mbs_service_area && (mbs_sess->mbs_service_area->tai_list || mbs_sess->mbs_service_area->ncgi_tai_list);
}

/* Where the AMF pages:
 *
 * TS 23.247 V19.3.0 clause 7.2.4.2.4: “The SMF invokes Namf_MT_EnableGroupReachability service operation to AMF, which includes the whole MBS service area associated with the MBS session, i.e. the sum of all MBS service area associated with the MBS Session ID regardless of the Area Session ID.” */
static void build_whole_mbs_service_area(smf_mbs_sess_t *mbs_sess,
        OpenAPI_mbs_service_area_t **mbs_service_area, OpenAPI_list_t **mbs_service_area_info_list)
{
    smf_mbs_sess_t *part = NULL;

    if (!mbs_sess->location_dependent) {
        if (has_mbs_service_area(mbs_sess))
            smf_namf_build_mbs_service_area(mbs_sess, "EnableGroupReachability", mbs_service_area, mbs_service_area_info_list);
        return;
    }
    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, part) {
        OpenAPI_list_t *info_list = NULL;
        OpenAPI_lnode_t *node = NULL;

        if (!part->location_dependent || !part->tmgi || !has_mbs_service_area(part) ||
                strcmp(part->tmgi->mbs_service_id, mbs_sess->tmgi->mbs_service_id) ||
                memcmp(&part->tmgi->plmn_id, &mbs_sess->tmgi->plmn_id, sizeof(part->tmgi->plmn_id)))
            continue;
        smf_namf_build_mbs_service_area(part, "EnableGroupReachability", mbs_service_area, &info_list);
        if (!*mbs_service_area_info_list)
            *mbs_service_area_info_list = OpenAPI_list_create();
        OpenAPI_list_for_each(info_list, node)
            OpenAPI_list_add(*mbs_service_area_info_list, node->data);
        OpenAPI_list_free(info_list);
    }
}

/* TS 23.247 V18.8.0 clause 7.2.5.2 step 3: "The SMF invokes Namf_MT_EnableGroupReachability Request
 * (List of UEs, [PDU Session ID of the associated PDU Sessions], TMGI, [UE reachability Notification
 * Address], [most demanding ARP, 5QI of all MBS QoS Flow within MBS session], [MBS service area]) to
 * AMF(s)."
 *
 * The ARP goes when the AF gave one.
 *
 * The notification URI's second path component is this MBS session's own id, because
 * ReachabilityNotificationData carries no session identifier of its own (TS 29.518 table 6.3.6.2.10-1
 * has only the two UE lists), so without it the receiver could not tell which session a notification
 * concerns.
 *
 * One UeInfo per joined PDU session rather than one carrying every SUPI: UeInfo pairs a ueList with a
 * single pduSessionId, and the clause asks for the PDU Session ID of each UE's associated PDU
 * session, which differs per UE.
 */
bool smf_namf_mt_same_amf(const char *a, const char *b)
{
    return a == b || (a && b && strcmp(a, b) == 0);
}

ogs_sbi_request_t *smf_namf_mt_build_enable_group_reachability_request(
        smf_mbs_sess_t *mbs_sess, void *data)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;

    OpenAPI_enable_group_reachability_req_data_t *EnableGroupReachabilityReqData = NULL;
    OpenAPI_list_t *ue_info_list = NULL;
    OpenAPI_tmgi_t *tmgi = NULL;
    OpenAPI_plmn_id_t *plmn_id = NULL;
    char *mcc = NULL, *mnc = NULL;

    ogs_sbi_server_t *server = NULL;
    ogs_sbi_header_t header;
    char *notify_uri = NULL;
    /* ogs_pool_id_t is an int: 11 digits, a sign, and the terminator. */
    char mbs_sess_id_str[13];

    smf_mbs_join_t *join = NULL;
    smf_mbs_qos_flow_t *flow = NULL;
    OpenAPI_arp_t *arp = NULL;
    OpenAPI_mbs_service_area_t *mbs_service_area = NULL;
    OpenAPI_list_t *mbs_service_area_info_list = NULL;

    ogs_assert(mbs_sess);

    /* A Multicast session identified by an SSM alone carries no TMGI, and tmgi is required here, so
     * there is no request to build. */
    if (!mbs_sess->tmgi) {
        ogs_error("EnableGroupReachability: MBS session has no TMGI");
        return NULL;
    }

    ue_info_list = OpenAPI_list_create();
    ogs_assert(ue_info_list);

    ogs_list_for_each(&mbs_sess->joined_sess_list, join) {
        smf_sess_t *sess = NULL;
        smf_ue_t *smf_ue = NULL;
        OpenAPI_list_t *ue_list = NULL;
        OpenAPI_ue_info_t *ue_info = NULL;

        /* Resolved by id, so an entry whose PDU session has already gone simply drops out here
         * rather than being reported to the AMF as reachable. See mbs-join.h on why the list holds
         * ids and not pointers. */
        sess = smf_sess_find_by_id(join->sess_id);
        if (!sess) continue;
        /* a user plane already active goes to step 8b without step 3 (TS 23.247 V19.3.0 clause 7.2.5.2 step 2) */
        if (sess->up_cnx_state != OpenAPI_up_cnx_state_DEACTIVATED) continue;
        /* the UEs of the AMF \p data (an AMF NF instance ID, NULL for those of no known AMF) */
        if (!smf_namf_mt_same_amf(sess->amf_nf_id, data)) continue;

        smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
        if (!smf_ue || !smf_ue->supi) continue;

        ue_list = OpenAPI_list_create();
        ogs_assert(ue_list);
        OpenAPI_list_add(ue_list, ogs_strdup(smf_ue->supi));

        ue_info = OpenAPI_ue_info_create(ue_list, true, sess->psi);
        ogs_assert(ue_info);
        OpenAPI_list_add(ue_info_list, ue_info);
    }

    if (!ue_info_list->count) {
        ogs_debug("EnableGroupReachability: no joined UE on this MBS session, not sending");
        OpenAPI_list_free(ue_info_list);
        return NULL;
    }

    mcc = ogs_plmn_id_mcc_string(&mbs_sess->tmgi->plmn_id);
    mnc = ogs_plmn_id_mnc_string(&mbs_sess->tmgi->plmn_id);
    plmn_id = OpenAPI_plmn_id_create(mcc, mnc);
    ogs_assert(plmn_id);
    tmgi = OpenAPI_tmgi_create(ogs_strdup(mbs_sess->tmgi->mbs_service_id), plmn_id);
    ogs_assert(tmgi);

    server = ogs_sbi_server_first();
    ogs_assert(server);

    ogs_snprintf(mbs_sess_id_str, sizeof(mbs_sess_id_str), "%d",
            (int)mbs_sess->id);

    memset(&header, 0, sizeof(header));
    header.service.name = (char *) OpenAPI_service_name_ToString(OpenAPI_service_name_namf_mt);
    header.api.version = (char *) OGS_SBI_API_V1;
    header.resource.component[0] =
        (char *) OGS_SBI_RESOURCE_NAME_UE_REACHABILITY_INFO_NOTIFY;
    header.resource.component[1] = mbs_sess_id_str;
    notify_uri = ogs_sbi_server_uri(server, &header);
    ogs_assert(notify_uri);

    build_whole_mbs_service_area(mbs_sess, &mbs_service_area, &mbs_service_area_info_list);
    flow = most_demanding_flow(mbs_sess);
    if (flow && flow->arp_present)
        arp = OpenAPI_arp_create(flow->arp_priority_level,
                flow->arp_may_preempt ? OpenAPI_preemption_capability_MAY_PREEMPT : OpenAPI_preemption_capability_NOT_PREEMPT,
                flow->arp_preemptable ? OpenAPI_preemption_vulnerability_PREEMPTABLE :
                    OpenAPI_preemption_vulnerability_NOT_PREEMPTABLE);

    EnableGroupReachabilityReqData = OpenAPI_enable_group_reachability_req_data_create(
            ue_info_list, tmgi, notify_uri /* reachability_notify_uri */,
            false /* is_mbs_service_area_null */, mbs_service_area, mbs_service_area_info_list,
            arp, flow && flow->five_qi, flow ? flow->five_qi : 0, NULL /* supported_features */);
    ogs_assert(EnableGroupReachabilityReqData);

    ogs_debug("Building EnableGroupReachability request [%d UE(s)]",
            (int)ue_info_list->count);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *) OGS_SBI_HTTP_METHOD_POST;
    message.h.service.name = (char *) OpenAPI_service_name_ToString(OpenAPI_service_name_namf_mt);
    message.h.api.version = (char *) OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *) OGS_SBI_RESOURCE_NAME_UE_CONTEXTS;
    message.h.resource.component[1] =
        (char *) OGS_SBI_RESOURCE_NAME_ENABLE_GROUP_REACHABILITY;
    message.EnableGroupReachabilityReqData = EnableGroupReachabilityReqData;

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

    OpenAPI_enable_group_reachability_req_data_free(EnableGroupReachabilityReqData);

    return request;
}

/*
 * TS 23.247 V19.3.0 clause 7.2.5.2 step 11: "The MB-SMF invokes Namf_MBSCommunication_N2MessageTransfer Request (TMGI, N2 SM
 * Information (Activation, TMGI)) to the AMF" and clause 7.2.5.3 step 5: "the MB-SMF sends Namf_MBSCommunication_N2MessageTransfer
 * Request (TMGI, N2 SM information (Deactivation, TMGI)) to the AMFs." TS 29.518 V19.8.0 table 6.6.6.2.2-1: mbsSessionId (M), areaSessionId
 * ("This IE may be present, if this is a Location dependent multicast MBS session."), n2MbsSmInfo (M) with ngapIeType
 * MBS_SES_ACT_REQ or MBS_SES_DEACT_REQ and the NGAP IE as the binary part (clause 6.6.6.4.2.2, table 6.6.6.4.2.2-1).
 */
ogs_sbi_request_t *smf_namf_mbs_comm_build_n2_message_transfer(smf_mbs_sess_t *mbs_sess, void *data)
{
    smf_namf_n2_transfer_param_t *param = data;
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;
    OpenAPI_mbs_n2_message_transfer_req_data_t *ReqData = NULL;
    OpenAPI_mbs_session_id_t *mbs_session_id = NULL;
    OpenAPI_mbs_comm_n2_mbs_sm_info_t *n2_mbs_sm_info = NULL;
    OpenAPI_list_t *ran_node_id_list = NULL;
    char *notify_uri = NULL, *supported_features = NULL;
    ogs_pkbuf_t *n2_pkbuf = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(param);
    ogs_assert(param->amf_instance_id);

    if (!mbs_sess->tmgi) {
        ogs_error("N2MessageTransfer: MBS session has no TMGI");
        return NULL;
    }

    switch (param->ngap_ie_type) {
    case OpenAPI_mbs_ngap_ie_type_MBS_SES_ACT_REQ:
        n2_pkbuf = ngap_build_multicast_session_activation_request_transfer(mbs_sess->tmgi, mbs_sess->mbs_session_id.nid);
        break;
    case OpenAPI_mbs_ngap_ie_type_MBS_SES_DEACT_REQ:
        n2_pkbuf = ngap_build_multicast_session_deactivation_request_transfer(mbs_sess->tmgi, mbs_sess->mbs_session_id.nid);
        break;
    case OpenAPI_mbs_ngap_ie_type_MBS_SES_UPD_REQ:
        n2_pkbuf = ngap_build_multicast_session_update_request_transfer(mbs_sess, param->amf_instance_id, param->area,
                param->flows, param->tunnel, param->n3mb_path_failure);
        break;
    default:
        ogs_error("N2MessageTransfer: ngapIeType [%d] is not built", (int)param->ngap_ie_type);
        return NULL;
    }
    if (!n2_pkbuf) {
        ogs_error("N2MessageTransfer: the N2 MBS Session Management information cannot be encoded");
        return NULL;
    }

    memset(&message, 0, sizeof(message));
    message.h.method = (char *) OGS_SBI_HTTP_METHOD_POST;
    message.h.service.name = (char *) OGS_SBI_SERVICE_NAME_NAMF_MBS_COMM;
    message.h.api.version = (char *) OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *) OGS_SBI_RESOURCE_NAME_N2_MESSAGES;
    message.h.resource.component[1] = (char *) OGS_SBI_RESOURCE_NAME_TRANSFER;

    mbs_session_id = OpenAPI_mbs_session_id_create(ogs_sbi_build_tmgi(mbs_sess->tmgi), NULL,
            mbs_sess->mbs_session_id.nid ? ogs_strdup(mbs_sess->mbs_session_id.nid) : NULL);
    ogs_assert(mbs_session_id);
    n2_mbs_sm_info = OpenAPI_mbs_comm_n2_mbs_sm_info_create(param->ngap_ie_type,
            OpenAPI_ref_to_binary_data_create(ogs_strdup((char *) OGS_SBI_CONTENT_NGAP_SM_ID)));
    ogs_assert(n2_mbs_sm_info);

    message.part[message.num_of_part].pkbuf = n2_pkbuf;
    message.part[message.num_of_part].content_id = (char *) OGS_SBI_CONTENT_NGAP_SM_ID;
    message.part[message.num_of_part].content_type = (char *) OGS_SBI_CONTENT_NGAP_TYPE;
    message.num_of_part++;

    /* TS 23.527 V18.6.0 clause 8.4.1.2 step 3: "but with the request further including the list of NG RAN Node IDs known by the
     * MB-SMF to have established shared delivery through the respective AMF." and: "the MB-SMF shall include a notification URI
     * in every Namf_MBSCommunication_N2MessageTransfer Request it sends". TS 29.518 V19.8.0 table 6.6.6.2.2-1: ranNodeIdList and
     * notifyUri apply to the feature RAN-ID-LIST, which the request indicates in supportedFeatures (TS 29.500 V19.7.1 clause
     * 6.6.2: "The client invoking that custom operation or notification shall indicate its supported features for that API
     * within the corresponding HTTP request."). */
    smf_mbs_shared_node_t *node = NULL;

    ogs_list_for_each(&mbs_sess->shared_node_list, node) {
        cJSON *json = NULL;
        OpenAPI_global_ran_node_id_t *ran = NULL;

        if (strcmp(node->amf_instance_id, param->amf_instance_id) != 0 ||
                (param->ran_id && strcmp(node->ran_id, param->ran_id) != 0))
            continue;
        json = cJSON_Parse(node->ran_id);
        ran = json ? OpenAPI_global_ran_node_id_parseFromJSON(json) : NULL;
        if (json)
            cJSON_Delete(json);
        if (!ran) {
            ogs_error("N2MessageTransfer: NG-RAN ID [%s] cannot be read", node->ran_id);
            continue;
        }
        if (!ran_node_id_list)
            ran_node_id_list = OpenAPI_list_create();
        OpenAPI_list_add(ran_node_id_list, ran);
    }

    {
        ogs_sbi_server_t *server = ogs_sbi_server_first();
        ogs_sbi_header_t header;
        uint64_t features = 0;

        ogs_assert(server);
        memset(&header, 0, sizeof(header));
        header.service.name = (char *) OGS_SBI_SERVICE_NAME_NAMF_MBS_COMM;
        header.api.version = (char *) OGS_SBI_API_V1;
        header.resource.component[0] = (char *) OGS_SBI_RESOURCE_NAME_MBS_COMM_NOTIFY;
        notify_uri = ogs_sbi_server_uri(server, &header);
        ogs_assert(notify_uri);

        OGS_SBI_FEATURES_SET(features, SMF_NAMF_MBS_COMM_FEATURE_RAN_ID_LIST);
        supported_features = ogs_uint64_to_string(features);
    }

    ReqData = OpenAPI_mbs_n2_message_transfer_req_data_create(mbs_session_id,
            mbs_sess->location_dependent, mbs_sess->area_session_id, n2_mbs_sm_info,
            supported_features, ran_node_id_list, notify_uri, NULL /* notify_correlation_id */);
    ogs_assert(ReqData);
    message.MbsN2MessageTransferReqData = ReqData;

    message.http.accept = (char *) (OGS_SBI_CONTENT_JSON_TYPE "," OGS_SBI_CONTENT_PROBLEM_TYPE);

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

    OpenAPI_mbs_n2_message_transfer_req_data_free(ReqData);
    /* the request holds a copy of the part */
    ogs_pkbuf_free(n2_pkbuf);

    return request;
}
