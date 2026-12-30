/*
 * The target AMF of an N2 based handover with AMF relocation: Namf_Communication_CreateUEContext (TS 29.518 clause
 * 5.2.2.2.3) for the UE context of an MBSR that operates without PDU sessions (TS 23.501 clause 5.35A.3.4).
 *
 * The target AMF supports the UE context of such an MBSR only: a context with PDU sessions needs the SMFs of the
 * handover (TS 23.502 clause 4.9.1.3.2), which this AMF does not involve in a handover with AMF relocation. Such a request
 * is refused with the application error HANDOVER_FAILURE.
 */

#include "namf-reloc.h"
#include "namf-handler.h"
#include "ngap-path.h"

#define CAUSE_HANDOVER_FAILURE "HANDOVER_FAILURE"

/* the content ids of the binary parts of the answer */
#define CONTENT_ID_TARGET_TO_SOURCE "n2TargetToSource"

/* 403 Forbidden with a UeContextCreateError that carries the application error HANDOVER_FAILURE, TS 29.518 clause
 * 6.1.3.2.3.1 table 6.1.3.2.3.1-3 */
static void send_create_error(ogs_sbi_stream_t *stream, const char *detail)
{
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;
    OpenAPI_ue_context_create_error_t error;
    OpenAPI_problem_details_t problem;

    memset(&problem, 0, sizeof(problem));
    problem.title = (char *)"Handover failure";
    problem.is_status = true;
    problem.status = OGS_SBI_HTTP_STATUS_FORBIDDEN;
    problem.detail = (char *)detail;
    problem.cause = (char *)CAUSE_HANDOVER_FAILURE;

    memset(&error, 0, sizeof(error));
    error.error = &problem;

    memset(&sendmsg, 0, sizeof(sendmsg));
    sendmsg.UeContextCreateError = &error;

    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_FORBIDDEN);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));
}

/* The PLMN identity and the TAC of the TAI of the target NG-RAN node */
static bool tai_from_target_id(OpenAPI_ng_ran_target_id_t *target_id, ogs_5gs_tai_t *tai)
{
    OpenAPI_tai_t *Tai = target_id->tai;

    if (!Tai || !Tai->plmn_id || !Tai->plmn_id->mcc || !Tai->plmn_id->mnc || !Tai->tac)
        return false;

    memset(tai, 0, sizeof(*tai));
    ogs_plmn_id_build(&tai->plmn_id, atoi(Tai->plmn_id->mcc), atoi(Tai->plmn_id->mnc), strlen(Tai->plmn_id->mnc));
    tai->tac = ogs_uint24_from_string_hexadecimal(Tai->tac);
    return true;
}

int amf_namf_comm_handle_create_ue_context(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    OpenAPI_ue_context_create_data_t *CreateData = NULL;
    OpenAPI_ue_context_t *UeContext = NULL;
    OpenAPI_n2_sm_information_t *Item = NULL;
    OpenAPI_gnb_id_t *GnbId = NULL;
    ogs_pkbuf_t *source_to_target = NULL, *item_transfer = NULL;
    ogs_5gs_tai_t target_tai;
    amf_gnb_t *target_gnb = NULL;
    ran_ue_t *target_ue = NULL;
    amf_ue_t *amf_ue = NULL;
    uint32_t target_gnb_id;
    int r;

    ogs_assert(stream);
    ogs_assert(recvmsg);

    CreateData = recvmsg->UeContextCreateData;
    if (!CreateData || !CreateData->ue_context || !CreateData->target_id || !CreateData->source_to_target_data ||
            !CreateData->pdu_session_list || !CreateData->n2_notify_uri) {
        ogs_error("No UeContextCreateData, or it lacks a mandatory attribute");
        ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                    "No UeContextCreateData", NULL, NULL));
        return OGS_ERROR;
    }
    UeContext = CreateData->ue_context;

    if (!UeContext->supi) {
        ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                    "No SUPI in the UE context", NULL, NULL));
        return OGS_ERROR;
    }

    if (!CreateData->source_to_target_data->ngap_data || !CreateData->source_to_target_data->ngap_data->content_id ||
            !(source_to_target = ogs_sbi_find_part_by_content_id(recvmsg,
                    CreateData->source_to_target_data->ngap_data->content_id))) {
        ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                    "No Source to Target Transparent Container", NULL, NULL));
        return OGS_ERROR;
    }

    /* the target NG-RAN node: a gNB that is connected to this AMF */
    GnbId = CreateData->target_id->ran_node_id ? CreateData->target_id->ran_node_id->g_nb_id : NULL;
    if (!GnbId || !GnbId->g_nb_value || !tai_from_target_id(CreateData->target_id, &target_tai)) {
        ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                    "No gNB as the target of the handover", NULL, NULL));
        return OGS_ERROR;
    }
    target_gnb_id = (uint32_t)strtoul(GnbId->g_nb_value, NULL, 16);
    target_gnb = amf_gnb_find_by_gnb_id(target_gnb_id);
    if (!target_gnb) {
        ogs_error("CreateUEContext : cannot find the target gNB-id[0x%x]", target_gnb_id);
        send_create_error(stream, "The target NG-RAN node is not connected to this AMF");
        return OGS_ERROR;
    }

    /* The UE context of an MBSR that operates without PDU sessions: the context has no PDU session and the only item of
     * the PDU session list is the dummy PDU session (the PDU session identity that no PDU session has).
     * Basis: 3GPP TS 23.501 V19.9.0, clause 5.35A.3.4. */
    Item = CreateData->pdu_session_list->count == 1 ?
        (OpenAPI_n2_sm_information_t *)CreateData->pdu_session_list->first->data : NULL;
    if (!Item || Item->pdu_session_id != OGS_NAS_PDU_SESSION_IDENTITY_UNASSIGNED ||
            (UeContext->session_context_list && UeContext->session_context_list->count)) {
        send_create_error(stream, "Only the UE context of an MBSR without PDU sessions is supported");
        return OGS_ERROR;
    }

    if (!Item->n2_info_content || !Item->n2_info_content->ngap_data || !Item->n2_info_content->ngap_data->content_id ||
            !(item_transfer = ogs_sbi_find_part_by_content_id(recvmsg, Item->n2_info_content->ngap_data->content_id))) {
        ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                    "No Handover Required Transfer of the dummy PDU session", NULL, NULL));
        return OGS_ERROR;
    }

    /* The security data of the UE: the AMF key and the next hop, with which the target NG-RAN node is given its key.
     * Without them there is no key to give. */
    if (!UeContext->seaf_data || !UeContext->seaf_data->key_amf || !UeContext->seaf_data->key_amf->key_val ||
            !UeContext->seaf_data->nh) {
        send_create_error(stream, "No security data of the UE in the UE context");
        return OGS_ERROR;
    }

    if (amf_ue_find_by_supi(UeContext->supi)) {
        send_create_error(stream, "A UE context of this UE exists");
        return OGS_ERROR;
    }

    /* The UE context of the target AMF and the NG connection to the target NG-RAN node */
    target_ue = ran_ue_add(target_gnb, INVALID_UE_NGAP_ID);
    if (!target_ue) {
        send_create_error(stream, "No NG connection to the target NG-RAN node");
        return OGS_ERROR;
    }
    amf_ue = amf_ue_add(target_ue);
    ogs_assert(amf_ue);
    amf_ue_associate_ran_ue(amf_ue, target_ue);

    if (amf_namf_comm_decode_ue_context(amf_ue, UeContext) != OGS_OK) {
        ran_ue_remove(target_ue);
        amf_ue_remove(amf_ue);
        send_create_error(stream, "The UE context cannot be read");
        return OGS_ERROR;
    }

    /* The slice of the dummy PDU session is the one of the UE when the context gives none */
    if (!amf_ue->allowed_nssai.num_of_s_nssai && Item->s_nssai) {
        amf_ue->allowed_nssai.s_nssai[0].sst = (uint8_t)Item->s_nssai->sst;
        amf_ue->allowed_nssai.s_nssai[0].sd = ogs_s_nssai_sd_from_string(Item->s_nssai->sd);
        amf_ue->allowed_nssai.num_of_s_nssai = 1;
    }
    if (!amf_ue->allowed_nssai.num_of_s_nssai) {
        ran_ue_remove(target_ue);
        amf_ue_remove(amf_ue);
        send_create_error(stream, "No slice of the UE");
        return OGS_ERROR;
    }

    /* The dummy PDU session means a mobile IAB node, and the target NG-RAN node is the cell where it operates now */
    amf_ue->mbsr.node = true;
    amf_ue->nr_tai = target_tai;

    amf_ue->handover.type = NGAP_HandoverType_intra5gs;
    if (CreateData->ngap_cause) {
        amf_ue->handover.group = CreateData->ngap_cause->group;
        amf_ue->handover.cause = CreateData->ngap_cause->value;
    } else {
        amf_ue->handover.group = NGAP_Cause_PR_radioNetwork;
        amf_ue->handover.cause = NGAP_CauseRadioNetwork_handover_desirable_for_radio_reason;
    }
    OGS_ASN_CLEAR_DATA(&amf_ue->handover.container);
    ogs_asn_buffer_to_OCTET_STRING(source_to_target->data, source_to_target->len, &amf_ue->handover.container);

    /* No SMF is involved: the PDU session information goes to the target NG-RAN node, which is told to ignore it */
    amf_ue->handover.dummy_pdu_session = true;
    amf_ue->handover.dummy_psi = OGS_NAS_PDU_SESSION_IDENTITY_UNASSIGNED;
    OGS_ASN_CLEAR_DATA(&amf_ue->handover.dummy_transfer);
    ogs_asn_buffer_to_OCTET_STRING(item_transfer->data, item_transfer->len, &amf_ue->handover.dummy_transfer);

    amf_ue->nhcc++;
    ogs_kdf_nh_gnb(amf_ue->kamf, amf_ue->nh, amf_ue->nh);

    /* the source AMF is answered when the target NG-RAN node has answered */
    amf_ue->handover.relocation.target_amf = true;
    amf_ue->handover.relocation.stream_id = ogs_sbi_id_from_stream(stream);
    amf_ue->handover.relocation.n2_notify_uri = ogs_strdup(CreateData->n2_notify_uri);
    ogs_assert(amf_ue->handover.relocation.n2_notify_uri);

    r = ngap_send_handover_request_to_target(target_ue);
    ogs_expect(r == OGS_OK);
    if (r != OGS_OK) {
        amf_ue->handover.relocation.stream_id = 0;
        send_create_error(stream, "The HANDOVER REQUEST cannot be sent");
        return OGS_ERROR;
    }

    return OGS_OK;
}

int amf_namf_comm_send_ue_context_created(
        amf_ue_t *amf_ue, const OCTET_STRING_t *target_to_source)
{
    ogs_sbi_stream_t *stream = NULL;
    ogs_sbi_server_t *server = NULL;
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;
    ogs_sbi_header_t header;
    OpenAPI_ue_context_created_data_t CreatedData;
    OpenAPI_ue_context_t UeContext;
    OpenAPI_n2_info_content_t TargetToSource;
    OpenAPI_ref_to_binary_data_t NgapData;
    OpenAPI_n2_sm_information_t Item;
    OpenAPI_list_t *PduSessionList = NULL;
    ogs_pkbuf_t *pkbuf = NULL;

    ogs_assert(amf_ue);
    ogs_assert(target_to_source);

    stream = ogs_sbi_stream_find_by_id(amf_ue->handover.relocation.stream_id);
    amf_ue->handover.relocation.stream_id = 0;
    if (!stream) {
        ogs_error("[%s] The request of the source AMF is not pending any more", amf_ue->supi);
        return OGS_NOTFOUND;
    }

    memset(&UeContext, 0, sizeof(UeContext));
    UeContext.supi = amf_ue->supi;
    UeContext.pei = amf_ue->pei;

    memset(&NgapData, 0, sizeof(NgapData));
    NgapData.content_id = (char *)CONTENT_ID_TARGET_TO_SOURCE;
    memset(&TargetToSource, 0, sizeof(TargetToSource));
    TargetToSource.ngap_ie_type = OpenAPI_ngap_ie_type_TAR_TO_SRC_CONTAINER;
    TargetToSource.ngap_data = &NgapData;

    /* The dummy PDU session is answered with its identity: no SMF has anything to add to it */
    memset(&Item, 0, sizeof(Item));
    Item.pdu_session_id = amf_ue->handover.dummy_psi;
    PduSessionList = OpenAPI_list_create();
    ogs_assert(PduSessionList);
    OpenAPI_list_add(PduSessionList, &Item);

    memset(&CreatedData, 0, sizeof(CreatedData));
    CreatedData.ue_context = &UeContext;
    CreatedData.target_to_source_data = &TargetToSource;
    CreatedData.pdu_session_list = PduSessionList;

    memset(&sendmsg, 0, sizeof(sendmsg));
    sendmsg.UeContextCreatedData = &CreatedData;

    pkbuf = ogs_pkbuf_alloc(NULL, target_to_source->size);
    ogs_assert(pkbuf);
    ogs_pkbuf_put_data(pkbuf, target_to_source->buf, target_to_source->size);
    sendmsg.part[sendmsg.num_of_part].pkbuf = pkbuf;
    sendmsg.part[sendmsg.num_of_part].content_id = (char *)CONTENT_ID_TARGET_TO_SOURCE;
    sendmsg.part[sendmsg.num_of_part].content_type = (char *)OGS_SBI_CONTENT_NGAP_TYPE;
    sendmsg.num_of_part++;

    /* the location of the new UE context: {apiRoot}/namf-comm/<apiVersion>/ue-contexts/{ueContextId} */
    server = ogs_sbi_server_from_stream(stream);
    ogs_assert(server);
    memset(&header, 0, sizeof(header));
    header.service.name = OpenAPI_service_name_ToString(OpenAPI_service_name_namf_comm);
    header.api.version = (char *)OGS_SBI_API_V1;
    header.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_UE_CONTEXTS;
    header.resource.component[1] = amf_ue->supi;
    sendmsg.http.location = ogs_sbi_server_uri(server, &header);

    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_CREATED);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

    ogs_free(sendmsg.http.location);
    ogs_pkbuf_free(pkbuf);
    OpenAPI_list_free(PduSessionList);

    return OGS_OK;
}

int amf_namf_comm_send_ue_context_create_error(amf_ue_t *amf_ue)
{
    ogs_sbi_stream_t *stream = NULL;

    ogs_assert(amf_ue);

    stream = ogs_sbi_stream_find_by_id(amf_ue->handover.relocation.stream_id);
    amf_ue->handover.relocation.stream_id = 0;
    if (!stream) {
        ogs_error("[%s] The request of the source AMF is not pending any more", amf_ue->supi);
        return OGS_NOTFOUND;
    }

    send_create_error(stream, "The target NG-RAN node did not accept the handover");
    return OGS_OK;
}

/* what the source AMF answers to the notification is not read */
static int handover_completed_cb(int status, ogs_sbi_response_t *response, void *data)
{
    (void)data;
    if (status != OGS_OK) {
        if (status != OGS_DONE)
            ogs_warn("Namf_Communication N2InfoNotify: the source AMF could not be reached [%d]", status);
        return OGS_ERROR;
    }
    ogs_assert(response);
    ogs_sbi_response_free(response);
    return OGS_OK;
}

int amf_namf_comm_send_handover_completed(amf_ue_t *amf_ue)
{
    OpenAPI_uri_scheme_e scheme = OpenAPI_uri_scheme_NULL;
    char *fqdn = NULL;
    uint16_t fqdn_port = 0;
    ogs_sockaddr_t *addr = NULL, *addr6 = NULL;
    ogs_sbi_client_t *client = NULL;
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;
    OpenAPI_n2_information_notification_t notification;

    ogs_assert(amf_ue);

    if (!amf_ue->handover.relocation.n2_notify_uri)
        return OGS_NOTFOUND;

    if (ogs_sbi_getaddr_from_uri(&scheme, &fqdn, &fqdn_port, &addr, &addr6,
                amf_ue->handover.relocation.n2_notify_uri) == true &&
            scheme != OpenAPI_uri_scheme_NULL && (addr || addr6 || fqdn)) {
        client = ogs_sbi_client_find(scheme, fqdn, fqdn_port, addr, addr6);
        if (!client)
            client = ogs_sbi_client_add(scheme, fqdn, fqdn_port, addr, addr6);
    }
    ogs_free(fqdn);
    ogs_freeaddrinfo(addr);
    ogs_freeaddrinfo(addr6);
    if (!client) {
        ogs_error("[%s] Invalid N2 notification URI [%s]", amf_ue->supi, amf_ue->handover.relocation.n2_notify_uri);
        return OGS_ERROR;
    }

    /* The notification subscription Id is the UE context Id, with which the source AMF finds its UE context. */
    memset(&notification, 0, sizeof(notification));
    notification.n2_notify_subscription_id = amf_ue->supi;
    notification.notify_reason = OpenAPI_n2_info_notify_reason_HANDOVER_COMPLETED;

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.uri = amf_ue->handover.relocation.n2_notify_uri;
    message.N2InformationNotification = &notification;
    message.http.accept = (char *)(OGS_SBI_CONTENT_JSON_TYPE "," OGS_SBI_CONTENT_PROBLEM_TYPE);

    request = ogs_sbi_build_request(&message);
    if (!request) {
        ogs_error("Namf_Communication N2InfoNotify: ogs_sbi_build_request() failed");
        return OGS_ERROR;
    }
    if (ogs_sbi_send_request_to_client(client, handover_completed_cb, request, NULL) != true) {
        ogs_sbi_request_free(request);
        return OGS_ERROR;
    }
    ogs_sbi_request_free(request);

    return OGS_OK;
}
