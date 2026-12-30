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

#include "sbi-path.h"
#include "nudr-handler.h"
#include "mbs-session-policy.h"
#include "iptv-config.h"
#include "app-subs.h"

static bool nudr_validate_imsi_supi(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, char *supi)
{
    char *type = NULL;
    char *value = NULL;

    ogs_assert(stream);
    ogs_assert(recvmsg);

    if (!supi) {
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "No SUPI", NULL, NULL));
        return false;
    }

    if (ogs_id_get_type_value(supi, &type, &value) == false) {
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "Invalid SUPI", supi, NULL));
        return false;
    }

    if (strcmp(type, OGS_ID_SUPI_TYPE_IMSI) != 0) {
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_FORBIDDEN,
                recvmsg, "Unknwon SUPI Type", supi, NULL));
        goto invalid;
    }

    if (ogs_imsi_bcd_is_valid(value) == false) {
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "Invalid SUPI", supi, NULL));
        goto invalid;
    }

    ogs_free(type);
    ogs_free(value);

    return true;

invalid:
    if (type)
        ogs_free(type);
    if (value)
        ogs_free(value);

    return false;
}

bool udr_nudr_dr_handle_subscription_authentication(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    int rv;

    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;
    ogs_dbi_auth_info_t auth_info;

    char k_string[OGS_KEYSTRLEN(OGS_KEY_LEN)];
    char opc_string[OGS_KEYSTRLEN(OGS_KEY_LEN)];
    char amf_string[OGS_KEYSTRLEN(OGS_AMF_LEN)];
    char sqn_string[OGS_KEYSTRLEN(OGS_SQN_LEN)];

    char sqn[OGS_SQN_LEN];
    char *supi = NULL;

    OpenAPI_authentication_subscription_t AuthenticationSubscription;
    OpenAPI_sequence_number_t SequenceNumber;
    OpenAPI_list_t *PatchItemList = NULL;
    OpenAPI_lnode_t *node = NULL;

    ogs_assert(stream);
    ogs_assert(recvmsg);

    supi = recvmsg->h.resource.component[1];
    if (nudr_validate_imsi_supi(stream, recvmsg, supi) == false) {
        ogs_error("Invalid SUPI [%s]", supi ? supi : "NULL");
        return false;
    }

    rv = ogs_dbi_auth_info(supi, &auth_info);
    if (rv != OGS_OK) {
        ogs_warn("[%s] Cannot find SUPI in DB", supi);
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND,
                recvmsg, "Cannot find SUPI Type", supi, NULL));
        return false;
    }

    SWITCH(recvmsg->h.resource.component[3])
    CASE(OGS_SBI_RESOURCE_NAME_AUTHENTICATION_SUBSCRIPTION)
        SWITCH(recvmsg->h.method)
        CASE(OGS_SBI_HTTP_METHOD_GET)
            memset(&AuthenticationSubscription, 0,
                    sizeof(AuthenticationSubscription));

            AuthenticationSubscription.authentication_method =
                OpenAPI_auth_method_5G_AKA;

            ogs_hex_to_ascii(auth_info.k, sizeof(auth_info.k),
                    k_string, sizeof(k_string));
            AuthenticationSubscription.enc_permanent_key = k_string;

            ogs_hex_to_ascii(auth_info.amf, sizeof(auth_info.amf),
                    amf_string, sizeof(amf_string));
            AuthenticationSubscription.authentication_management_field =
                    amf_string;

            if (!auth_info.use_opc)
                milenage_opc(auth_info.k, auth_info.op, auth_info.opc);

            ogs_hex_to_ascii(auth_info.opc, sizeof(auth_info.opc),
                    opc_string, sizeof(opc_string));
            AuthenticationSubscription.enc_opc_key = opc_string;

            ogs_uint64_to_buffer(auth_info.sqn, OGS_SQN_LEN, sqn);
            ogs_hex_to_ascii(sqn, sizeof(sqn), sqn_string, sizeof(sqn_string));

            memset(&SequenceNumber, 0, sizeof(SequenceNumber));
            SequenceNumber.sqn = sqn_string;
            AuthenticationSubscription.sequence_number = &SequenceNumber;

            memset(&sendmsg, 0, sizeof(sendmsg));

            ogs_assert(AuthenticationSubscription.authentication_method);
            sendmsg.AuthenticationSubscription =
                &AuthenticationSubscription;

            response = ogs_sbi_build_response(
                    &sendmsg, OGS_SBI_HTTP_STATUS_OK);
            ogs_assert(response);
            ogs_assert(true == ogs_sbi_server_send_response(stream, response));

            return true;

        CASE(OGS_SBI_HTTP_METHOD_PATCH)
            char *sqn_string = NULL;
            uint8_t sqn_ms[OGS_SQN_LEN];
            uint64_t sqn = 0;

            PatchItemList = recvmsg->PatchItemList;
            if (!PatchItemList) {
                ogs_assert(true ==
                    ogs_sbi_server_send_error(stream,
                        OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                        recvmsg, "No PatchItemList Array", NULL, NULL));
                return false;
            }

            OpenAPI_list_for_each(PatchItemList, node) {
                if (node->data) {
                    OpenAPI_patch_item_t *patch_item = node->data;
                    if (OpenAPI_IsString(patch_item->value))
                        sqn_string = cJSON_GetStringValue(patch_item->value->json);
                    else
                        ogs_error("Non-string value in patch not implemented");
                }
            }

            if (!sqn_string) {
                ogs_assert(true ==
                    ogs_sbi_server_send_error(stream,
                        OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                        recvmsg, "No PatchItemList", NULL, NULL));
                return false;
            }

            ogs_ascii_to_hex(sqn_string, strlen(sqn_string),
                    sqn_ms, sizeof(sqn_ms));
            sqn = ogs_buffer_to_uint64(sqn_ms, OGS_SQN_LEN);

            rv = ogs_dbi_update_sqn(supi, sqn);
            if (rv != OGS_OK) {
                ogs_fatal("[%s] Cannot update SQN", supi);
                ogs_assert(true ==
                    ogs_sbi_server_send_error(stream,
                        OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR,
                        recvmsg, "Cannot update SQN", supi, NULL));
                return false;
            }

            rv = ogs_dbi_increment_sqn(supi);
            if (rv != OGS_OK) {
                ogs_fatal("[%s] Cannot increment SQN", supi);
                ogs_assert(true ==
                    ogs_sbi_server_send_error(stream,
                        OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR,
                        recvmsg, "Cannot increment SQN", supi, NULL));
                return false;
            }

            memset(&sendmsg, 0, sizeof(sendmsg));

            response = ogs_sbi_build_response(
                    &sendmsg, OGS_SBI_HTTP_STATUS_NO_CONTENT);
            ogs_assert(response);
            ogs_assert(true == ogs_sbi_server_send_response(stream, response));

            return true;

        DEFAULT
            ogs_error("Invalid HTTP method [%s]", recvmsg->h.method);
            ogs_assert(true ==
                ogs_sbi_server_send_error(stream,
                    OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED,
                    recvmsg, "Invalid HTTP method", recvmsg->h.method,
                    NULL));
        END
        break;

    CASE(OGS_SBI_RESOURCE_NAME_AUTHENTICATION_STATUS)
        SWITCH(recvmsg->h.method)
        CASE(OGS_SBI_HTTP_METHOD_PUT)
        CASE(OGS_SBI_HTTP_METHOD_DELETE)
            OpenAPI_auth_event_t *AuthEvent = NULL;

            AuthEvent = recvmsg->AuthEvent;
            if (!AuthEvent &&
                !strcmp(recvmsg->h.method, OGS_SBI_HTTP_METHOD_PUT)) {
                ogs_error("[%s] No AuthEvent", supi);
                ogs_assert(true ==
                    ogs_sbi_server_send_error(
                        stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                        recvmsg, "No AuthEvent", supi, NULL));
                return false;
            }

            memset(&sendmsg, 0, sizeof(sendmsg));
            rv = ogs_dbi_increment_sqn(supi);
            if (rv != OGS_OK) {
                ogs_fatal("[%s] Cannot increment SQN", supi);
                ogs_assert(true ==
                    ogs_sbi_server_send_error(stream,
                        OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR,
                        recvmsg, "Cannot increment SQN", supi, NULL));
                return false;
            }

            response = ogs_sbi_build_response(
                    &sendmsg, OGS_SBI_HTTP_STATUS_NO_CONTENT);
            ogs_assert(response);
            ogs_assert(true == ogs_sbi_server_send_response(stream, response));

            return true;

        DEFAULT
            ogs_error("Invalid HTTP method [%s]", recvmsg->h.method);
            ogs_assert(true ==
                ogs_sbi_server_send_error(stream,
                    OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED,
                    recvmsg, "Invalid HTTP method", recvmsg->h.method,
                    NULL));
        END
        break;

    DEFAULT
        ogs_error("Invalid resource name [%s]",
                recvmsg->h.resource.component[3]);
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream,
                OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED,
                recvmsg, "Unknown resource name",
                recvmsg->h.resource.component[3], NULL));
    END

    return false;
}

bool udr_nudr_dr_handle_subscription_context(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    int rv;

    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;

    char *supi = NULL;

    ogs_assert(stream);
    ogs_assert(recvmsg);

    supi = recvmsg->h.resource.component[1];
    if (nudr_validate_imsi_supi(stream, recvmsg, supi) == false) {
        ogs_error("Invalid SUPI [%s]", supi ? supi : "NULL");
        return false;
    }

    SWITCH(recvmsg->h.resource.component[3])
    CASE(OGS_SBI_RESOURCE_NAME_AMF_3GPP_ACCESS)
        SWITCH(recvmsg->h.method)
        CASE(OGS_SBI_HTTP_METHOD_PUT)
            OpenAPI_amf3_gpp_access_registration_t *Amf3GppAccessRegistration;

            Amf3GppAccessRegistration = recvmsg->Amf3GppAccessRegistration;
            if (!Amf3GppAccessRegistration) {
                ogs_error("[%s] No Amf3GppAccessRegistration", supi);
                ogs_assert(true ==
                    ogs_sbi_server_send_error(
                        stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                        recvmsg, "No Amf3GppAccessRegistration", supi, NULL));
                return false;
            }

            if (Amf3GppAccessRegistration->pei) {
                char *type = NULL, *value = NULL;
                char *pei = Amf3GppAccessRegistration->pei;

                if (ogs_id_get_type_value(pei, &type, &value) == false) {
                    ogs_error("Invalid PEI [%s]", pei);
                    ogs_assert(true ==
                        ogs_sbi_server_send_error(stream,
                            OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                            recvmsg, "Invalid PEI", pei, NULL));
                    return false;
                }

                if (strcmp(type, OGS_ID_SUPI_TYPE_IMEISV) == 0) {
                    if (ogs_imeisv_bcd_is_valid(value) == false) {
                        ogs_error("Invalid IMEISV [%s]", pei);
                        ogs_assert(true ==
                            ogs_sbi_server_send_error(stream,
                                OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                                recvmsg, "Invalid PEI", pei, NULL));
                        ogs_free(type);
                        ogs_free(value);
                        return false;
                    }

                    rv = ogs_dbi_update_imeisv(supi, value);
                    if (rv != OGS_OK) {
                        ogs_error("Cannot update IMEISV for SUPI [%s]", supi);
                        ogs_assert(true ==
                            ogs_sbi_server_send_error(stream,
                                OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR,
                                recvmsg, "Cannot update IMEISV",
                                supi, NULL));
                        ogs_free(type);
                        ogs_free(value);
                        return false;
                    }
                } else {
                    ogs_error("Unsupported PEI Type [%s]", type);
                    ogs_assert(true ==
                        ogs_sbi_server_send_error(stream,
                            OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                            recvmsg, "Unsupported PEI Type", type, NULL));
                    ogs_free(type);
                    ogs_free(value);
                    return false;
                }

                ogs_free(type);
                ogs_free(value);
            }

            memset(&sendmsg, 0, sizeof(sendmsg));

            response = ogs_sbi_build_response(
                    &sendmsg, OGS_SBI_HTTP_STATUS_NO_CONTENT);
            ogs_assert(response);
            ogs_assert(true == ogs_sbi_server_send_response(stream, response));

            return true;

        CASE(OGS_SBI_HTTP_METHOD_PATCH)
            OpenAPI_list_t *PatchItemList;

            PatchItemList = recvmsg->PatchItemList;
            if (!PatchItemList) {
                ogs_error("[%s] No PatchItemList", supi);
                ogs_assert(true ==
                    ogs_sbi_server_send_error(
                        stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                        recvmsg, "No PatchItemList", supi, NULL));
                return false;
            }

            /* TODO: parse PatchItemList */

            memset(&sendmsg, 0, sizeof(sendmsg));

            response = ogs_sbi_build_response(
                    &sendmsg, OGS_SBI_HTTP_STATUS_NO_CONTENT);
            ogs_assert(response);
            ogs_assert(true == ogs_sbi_server_send_response(stream, response));

            return true;

        DEFAULT
            ogs_error("Invalid HTTP method [%s]", recvmsg->h.method);
            ogs_assert(true ==
                ogs_sbi_server_send_error(stream,
                    OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED,
                    recvmsg, "Invalid HTTP method", recvmsg->h.method,
                    NULL));
        END
        break;
    CASE(OGS_SBI_RESOURCE_NAME_SMF_REGISTRATIONS)
        SWITCH(recvmsg->h.method)
        CASE(OGS_SBI_HTTP_METHOD_PUT)
            OpenAPI_smf_registration_t *SmfRegistration;

            SmfRegistration = recvmsg->SmfRegistration;
            if (!SmfRegistration) {
                ogs_error("[%s] No SmfRegistration", supi);
                ogs_assert(true ==
                    ogs_sbi_server_send_error(
                        stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                        recvmsg, "No SmfRegistration", supi, NULL));
                return false;
            }

            memset(&sendmsg, 0, sizeof(sendmsg));

            response = ogs_sbi_build_response(
                    &sendmsg, OGS_SBI_HTTP_STATUS_NO_CONTENT);
            ogs_assert(response);
            ogs_assert(true == ogs_sbi_server_send_response(stream, response));

            return true;

        CASE(OGS_SBI_HTTP_METHOD_DELETE)
            memset(&sendmsg, 0, sizeof(sendmsg));

            response = ogs_sbi_build_response(
                    &sendmsg, OGS_SBI_HTTP_STATUS_NO_CONTENT);
            ogs_assert(response);
            ogs_assert(true == ogs_sbi_server_send_response(stream, response));

            return true;

        DEFAULT
            ogs_error("Invalid HTTP method [%s]", recvmsg->h.method);
            ogs_assert(true ==
                ogs_sbi_server_send_error(stream,
                    OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED,
                    recvmsg, "Invalid HTTP method", recvmsg->h.method,
                    NULL));
        END
        break;

    DEFAULT
        ogs_error("Invalid resource name [%s]",
                recvmsg->h.resource.component[3]);
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream,
                OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED,
                recvmsg, "Unknown resource name",
                recvmsg->h.resource.component[3], NULL));
    END

    return false;
}

/*
 * The MBSR operation allowed information of the UE goes to the Access and Mobility Subscription data as it is provisioned.
 * Basis: 3GPP TS 29.503 V19.7.0, clause 6.1.6.2.4.
 */
OpenAPI_mbsr_operation_allowed_t *udr_mbsr_operation_allowed(const char *supi, const char *json)
{
    cJSON *document = NULL;
    OpenAPI_mbsr_operation_allowed_t *allowed = NULL;

    if (!json)
        return NULL;

    document = cJSON_Parse(json);
    if (document && cJSON_IsObject(document))
        allowed = OpenAPI_mbsr_operation_allowed_parseFromJSON(document);
    if (document)
        cJSON_Delete(document);

    if (!allowed)
        ogs_error("[%s] %s is not an MbsrOperationAllowed "
                "(TS 29.503 table 6.1.6.2.103-1): no MBSR operation "
                "allowed information is given",
                supi ? supi : "", OGS_MBSR_OPERATION_ALLOWED_STRING);

    return allowed;
}

/*
 * The CAG information of the UE goes to the Access and Mobility Subscription data as it is provisioned: it is the cagData that
 * the UDM gives to the AMF.
 * Basis: 3GPP TS 29.503 V19.7.0, clause 6.1.6.2.4.
 */
OpenAPI_cag_data_t *udr_cag_data(const char *supi, const char *json)
{
    cJSON *document = NULL;
    OpenAPI_cag_data_t *cag_data = NULL;

    if (!json)
        return NULL;

    document = cJSON_Parse(json);
    if (document && cJSON_IsObject(document))
        cag_data = OpenAPI_cag_data_parseFromJSON(document);
    if (document)
        cJSON_Delete(document);

    if (!cag_data)
        ogs_error("[%s] %s is not a CagData "
                "(TS 29.503 table 6.1.6.2.36-1): no CAG information "
                "is given",
                supi ? supi : "", OGS_CAG_DATA_STRING);

    return cag_data;
}

bool udr_nudr_dr_handle_subscription_provisioned(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    int rv, status = 0;
    char *strerror = NULL;

    bool processAmData = false;
    bool processSmfSel = false;
    bool processSmData = false;
    bool returnProvisionedData = false;

    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;
    ogs_subscription_data_t subscription_data;
    ogs_slice_data_t *slice_data = NULL;

    OpenAPI_access_and_mobility_subscription_data_t
        AccessAndMobilitySubscriptionData;
    OpenAPI_qmc_config_info_t *QmcConfigInfo = NULL;
    OpenAPI_mbsr_operation_allowed_t *MbsrOperationAllowed = NULL;
    OpenAPI_cag_data_t *CagData = NULL;
    OpenAPI_list_t *SessionManagementSubscriptionDataList = NULL;
    OpenAPI_session_management_subscription_data_t
        *SessionManagementSubscriptionData = NULL;
    OpenAPI_smf_selection_subscription_data_t SmfSelectionSubscriptionData;

    OpenAPI_list_t *GpsiList = NULL;
    OpenAPI_ambr_rm_t SubscribedUeAmbr;
    OpenAPI_list_t *DefaultSingleNssaiList = NULL;
    OpenAPI_list_t *SingleNssaiList = NULL;
    OpenAPI_nssai_t NSSAI;
    OpenAPI_snssai_t *Snssai = NULL;

    OpenAPI_list_t *SubscribedSnssaiInfoList = NULL;
    OpenAPI_map_t *SubscribedSnssaiInfoMap = NULL;
    OpenAPI_snssai_info_t *SubscribedSnssaiInfo = NULL;
    OpenAPI_list_t *DnnInfoList = NULL;
    OpenAPI_dnn_info_t *DnnInfo = NULL;

    OpenAPI_snssai_t *singleNSSAI = NULL;
    OpenAPI_list_t *dnnConfigurationList = NULL;
    OpenAPI_map_t *dnnConfigurationMap = NULL;
    OpenAPI_dnn_configuration_t *dnnConfiguration = NULL;
    OpenAPI_pdu_session_types_t *pduSessionTypeList = NULL;
    OpenAPI_ssc_modes_t *sscModeList = NULL;
    OpenAPI_subscribed_default_qos_t *_5gQoSProfile = NULL;
    OpenAPI_ambr_t *sessionAmbr = NULL;
    OpenAPI_list_t *staticIpAddress = NULL;
    OpenAPI_ip_address_t *ipAddress = NULL;
    OpenAPI_list_t *FrameRouteList = NULL;
    OpenAPI_sm_subs_data_t smSubsData;

    char *supi = NULL;

    ogs_assert(stream);
    ogs_assert(recvmsg);

    memset(&AccessAndMobilitySubscriptionData, 0,
            sizeof(AccessAndMobilitySubscriptionData));
    memset(&SubscribedUeAmbr, 0, sizeof(SubscribedUeAmbr));
    memset(&NSSAI, 0, sizeof(NSSAI));
    memset(&subscription_data, 0, sizeof(ogs_subscription_data_t));
    memset(&SmfSelectionSubscriptionData, 0,
            sizeof(SmfSelectionSubscriptionData));

    supi = recvmsg->h.resource.component[1];
    if (!supi) {
        ogs_error("No SUPI");
        strerror = ogs_msprintf("No SUPI");
        status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
        goto cleanup;
    }

    {
        char *type = NULL, *value = NULL;
        if (ogs_id_get_type_value(supi, &type, &value) == false) {
            ogs_error("Invalid SUPI [%s]", supi);
            strerror = ogs_msprintf("[%s] Invalid SUPI", supi);
            status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
            goto cleanup;
        }

        if (strcmp(type, OGS_ID_SUPI_TYPE_IMSI) != 0) {
            ogs_error("Unknown SUPI Type [%s]", supi);
            ogs_free(type);
            ogs_free(value);
            strerror = ogs_msprintf("[%s] Unknown SUPI Type", supi);
            status = OGS_SBI_HTTP_STATUS_FORBIDDEN;
            goto cleanup;
        }

        if (ogs_imsi_bcd_is_valid(value) == false) {
            ogs_error("Invalid IMSI SUPI [%s]", supi);
            ogs_free(type);
            ogs_free(value);
            strerror = ogs_msprintf("[%s] Invalid SUPI", supi);
            status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
            goto cleanup;
        }

        ogs_free(type);
        ogs_free(value);
    }

    rv = ogs_dbi_subscription_data(supi, &subscription_data);
    if (rv != OGS_OK) {
        strerror = ogs_msprintf("[%s] Cannot find SUPI in DB", supi);
        status = OGS_SBI_HTTP_STATUS_NOT_FOUND;
        goto cleanup;
    }

    if (!subscription_data.ambr.uplink && !subscription_data.ambr.downlink) {
        strerror = ogs_msprintf("[%s] No UE-AMBR", supi);
        status = OGS_SBI_HTTP_STATUS_NOT_FOUND;
        goto cleanup;
    }

    if (recvmsg->h.resource.component[4]) {
        SWITCH(recvmsg->h.resource.component[4])
        CASE(OGS_SBI_RESOURCE_NAME_AM_DATA)
            processAmData = true;
            break;
        CASE(OGS_SBI_RESOURCE_NAME_5MBS_DATA)
        int i;

        OpenAPI_mbs_subscription_data_t MbsSubscriptionData;
        OpenAPI_list_t *MbsSessionIdList = NULL;
        OpenAPI_lnode_t *node = NULL;

        MbsSessionIdList = OpenAPI_list_create();
        ogs_assert(MbsSessionIdList);

        for (i = 0; i < subscription_data.num_of_mbs_allowed_session_id;
                i++) {
            ogs_mbs_allowed_session_id_t *allowed =
                &subscription_data.mbs_allowed_session_id[i];
            OpenAPI_plmn_id_t *PlmnId = NULL;
            OpenAPI_tmgi_t *Tmgi = NULL;
            OpenAPI_mbs_session_id_t *MbsSessionId = NULL;

            PlmnId = ogs_calloc(1, sizeof(*PlmnId));
            ogs_assert(PlmnId);
            PlmnId->mcc = ogs_strdup(allowed->mcc);
            ogs_assert(PlmnId->mcc);
            PlmnId->mnc = ogs_strdup(allowed->mnc);
            ogs_assert(PlmnId->mnc);

            Tmgi = ogs_calloc(1, sizeof(*Tmgi));
            ogs_assert(Tmgi);
            Tmgi->mbs_service_id = ogs_strdup(allowed->mbs_service_id);
            ogs_assert(Tmgi->mbs_service_id);
            Tmgi->plmn_id = PlmnId;

            MbsSessionId = ogs_calloc(1, sizeof(*MbsSessionId));
            ogs_assert(MbsSessionId);
            MbsSessionId->tmgi = Tmgi;

            OpenAPI_list_add(MbsSessionIdList, MbsSessionId);
        }

        memset(&MbsSubscriptionData, 0, sizeof(MbsSubscriptionData));
        MbsSubscriptionData.is_mbs_allowed = true;
        MbsSubscriptionData.mbs_allowed = subscription_data.mbs_allowed;
        if (MbsSessionIdList->count)
            MbsSubscriptionData.mbs_session_id_list = MbsSessionIdList;

        memset(&sendmsg, 0, sizeof(sendmsg));
        sendmsg.MbsSubscriptionData = &MbsSubscriptionData;

        response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_OK);
        ogs_assert(response);
        ogs_assert(true == ogs_sbi_server_send_response(stream, response));

        OpenAPI_list_for_each(MbsSessionIdList, node) {
            OpenAPI_mbs_session_id_t *item = node->data;
            if (item) {
                if (item->tmgi) {
                    if (item->tmgi->mbs_service_id)
                        ogs_free(item->tmgi->mbs_service_id);
                    if (item->tmgi->plmn_id) {
                        if (item->tmgi->plmn_id->mcc)
                            ogs_free(item->tmgi->plmn_id->mcc);
                        if (item->tmgi->plmn_id->mnc)
                            ogs_free(item->tmgi->plmn_id->mnc);
                        ogs_free(item->tmgi->plmn_id);
                    }
                    ogs_free(item->tmgi);
                }
                ogs_free(item);
            }
        }
        OpenAPI_list_free(MbsSessionIdList);
        break;

    CASE(OGS_SBI_RESOURCE_NAME_SMF_SELECTION_SUBSCRIPTION_DATA)
            processSmfSel = true;
            break;
        CASE(OGS_SBI_RESOURCE_NAME_SM_DATA)
            processSmData = true;
            break;
        DEFAULT
            strerror = ogs_msprintf("Invalid resource name [%s]",
                    recvmsg->h.resource.component[4]);
            status = OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED;
            goto cleanup;
        END
    } else {
        returnProvisionedData = true;
        if (recvmsg->param.num_of_dataset_names) {
            int i, validParams = false;
            for (i = 0; i < recvmsg->param.num_of_dataset_names; i++) {
                SWITCH(recvmsg->param.dataset_names[i])
                CASE(OGS_SBI_PARAM_DATASET_NAME_AM)
                    processAmData = true;
                    validParams = true;
                    break;
                CASE(OGS_SBI_PARAM_DATASET_NAME_SMF_SEL)
                    processSmfSel = true;
                    validParams = true;
                    break;
                CASE(OGS_SBI_PARAM_DATASET_NAME_SM)
                    processSmData = true;
                    validParams = true;
                    break;
                DEFAULT
                    ogs_error("Unexpected dataset-name! [%s]",
                            recvmsg->param.dataset_names[i]);
                END
            }
            if (!validParams) {
                strerror = ogs_msprintf("No valid dataset-names");
                status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
                goto cleanup;
            }
        } else {
            processAmData = true;
            processSmfSel = true;
            processSmData = true;
        }
    }

    if (processAmData) {
        int i;
        bool processGpsi = false;
        bool processUeAmbr = false;
        bool processNssai = false;
        bool processQmcConfigInfo = false;
        bool processMbsrOperationAllowed = false;
        bool processCagData = false;

        /* Apply filtering based on fields query parameter */
        if (recvmsg->param.num_of_fields) {
            for (i = 0; i < recvmsg->param.num_of_fields; i++) {
                SWITCH(recvmsg->param.fields[i])
                CASE(OGS_SBI_PARAM_FIELDS_GPSIS)
                    processGpsi = true;
                    break;
                CASE(OGS_SBI_PARAM_FIELDS_SUBSCRIBED_UE_AMBR)
                    processUeAmbr = true;
                    break;
                CASE(OGS_SBI_PARAM_FIELDS_NSSAI)
                    processNssai = true;
                    break;
                CASE(OGS_SBI_PARAM_FIELDS_QMC_CONFIG_INFO)
                    processQmcConfigInfo = true;
                    break;
                CASE(OGS_SBI_PARAM_FIELDS_MBSR_OPERATION_ALLOWED)
                    processMbsrOperationAllowed = true;
                    break;
                CASE(OGS_SBI_PARAM_FIELDS_CAG_DATA)
                    processCagData = true;
                    break;
                DEFAULT
                    ogs_error("Unexpected field! [%s]",
                            recvmsg->param.fields[i]);
                END
            }
        } else {
            processGpsi = true;
            processUeAmbr = true;
            processNssai = true;
            processQmcConfigInfo = true;
            processMbsrOperationAllowed = true;
            processCagData = true;
        }

        /*
         * The CAG information of the subscriber, which the UDM gives to the AMF in the Access and Mobility Subscription data. A
         * subscriber that has none is given no cagData.
         * Basis: 3GPP TS 29.503 V19.7.0, clause 6.1.6.2.4.
         */
        if (processCagData && subscription_data.cag_data) {
            CagData = udr_cag_data(supi, subscription_data.cag_data);
            if (CagData)
                AccessAndMobilitySubscriptionData.cag_data = CagData;
        }

        /*
         * The MBSR Operation allowed indication of the subscriber, which the UDM gives to the AMF in the Access and Mobility
         * Subscription data. A subscriber that has none is not allowed for MBSR operation.
         * Basis: 3GPP TS 23.502 V19.10.0, clause 4.2.2.2.2.
         */
        if (processMbsrOperationAllowed && subscription_data.mbsr_operation_allowed) {
            MbsrOperationAllowed = udr_mbsr_operation_allowed(
                    supi, subscription_data.mbsr_operation_allowed);
            if (MbsrOperationAllowed)
                AccessAndMobilitySubscriptionData.mbsr_operation_allowed =
                    MbsrOperationAllowed;
        }

        /*
         * TS 29.503 V19.7.0 table 6.1.6.2.4-1: "qmcConfigInfo |
         * QmcConfigInfo | O | 0..1": the QMC job of the subscriber.
         * A document that is not a QmcConfigInfo gives no job and does not
         * fail the rest of the data: the UE registers without the job.
         */
        if (processQmcConfigInfo && subscription_data.qmc_config_info) {
            cJSON *json = cJSON_Parse(subscription_data.qmc_config_info);

            if (json) {
                QmcConfigInfo = OpenAPI_qmc_config_info_parseFromJSON(json);
                cJSON_Delete(json);
            }
            if (QmcConfigInfo) {
                AccessAndMobilitySubscriptionData.qmc_config_info =
                    QmcConfigInfo;
            } else {
                ogs_error("[%s] %s is not a QmcConfigInfo "
                        "(TS 29.571 table 5.6.4.7-1): no QMC job is given",
                        supi, OGS_QMC_CONFIG_INFO_STRING);
            }
        }

        if (processGpsi) {
            GpsiList = OpenAPI_list_create();
            for (i = 0; i < subscription_data.num_of_msisdn; i++) {
                char *gpsi = ogs_msprintf("%s-%s",
                        OGS_ID_GPSI_TYPE_MSISDN,
                        subscription_data.msisdn[i].bcd);
                ogs_assert(gpsi);
                OpenAPI_list_add(GpsiList, gpsi);
            }

            if (GpsiList->count)
                AccessAndMobilitySubscriptionData.gpsis = GpsiList;
        }

        if (processUeAmbr) {
            SubscribedUeAmbr.uplink = ogs_sbi_bitrate_to_string(
                    subscription_data.ambr.uplink, OGS_SBI_BITRATE_KBPS);
            SubscribedUeAmbr.downlink = ogs_sbi_bitrate_to_string(
                    subscription_data.ambr.downlink, OGS_SBI_BITRATE_KBPS);

            AccessAndMobilitySubscriptionData.subscribed_ue_ambr =
                &SubscribedUeAmbr;
        }

        if (processNssai) {
            DefaultSingleNssaiList = OpenAPI_list_create();
            for (i = 0; i < subscription_data.num_of_slice; i++) {
                slice_data = &subscription_data.slice[i];

                if (slice_data->default_indicator == false)
                    continue;

                Snssai = ogs_calloc(1, sizeof(*Snssai));
                ogs_assert(Snssai);

                Snssai->sst = slice_data->s_nssai.sst;
                Snssai->sd = ogs_s_nssai_sd_to_string(slice_data->s_nssai.sd);

                OpenAPI_list_add(DefaultSingleNssaiList, Snssai);
            }
            if (DefaultSingleNssaiList->count) {
                NSSAI.default_single_nssais = DefaultSingleNssaiList;
            }

            SingleNssaiList = OpenAPI_list_create();
            for (i = 0; i < subscription_data.num_of_slice; i++) {
                slice_data = &subscription_data.slice[i];

                if (slice_data->default_indicator == true)
                    continue;

                Snssai = ogs_calloc(1, sizeof(*Snssai));
                ogs_assert(Snssai);

                Snssai->sst = slice_data->s_nssai.sst;
                Snssai->sd = ogs_s_nssai_sd_to_string(slice_data->s_nssai.sd);

                OpenAPI_list_add(SingleNssaiList, Snssai);
            }

            if (DefaultSingleNssaiList->count) {
                if (SingleNssaiList->count) {
                    NSSAI.single_nssais = SingleNssaiList;
                }
            } else {
                if (SingleNssaiList->count) {
                    ogs_fatal("No Default S-NSSAI");
                    ogs_assert_if_reached();
                }
            }

            if (DefaultSingleNssaiList->count)
                AccessAndMobilitySubscriptionData.nssai = &NSSAI;
        }

        if (!returnProvisionedData) {
            memset(&sendmsg, 0, sizeof(sendmsg));
            sendmsg.AccessAndMobilitySubscriptionData =
                &AccessAndMobilitySubscriptionData;

            response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_OK);
            ogs_assert(response);
            ogs_assert(true == ogs_sbi_server_send_response(stream, response));
        }
    }
    if (processSmfSel) {
        int i, j;

        SubscribedSnssaiInfoList = OpenAPI_list_create();
        ogs_assert(SubscribedSnssaiInfoList);

        for (i = 0; i < subscription_data.num_of_slice; i++) {
            if (i >= OGS_MAX_NUM_OF_SLICE) {
                ogs_warn("Ignore max slice count overflow [%d>=%d]",
                    subscription_data.num_of_slice, OGS_MAX_NUM_OF_SLICE);
                break;
            }
            slice_data = &subscription_data.slice[i];

            DnnInfoList = OpenAPI_list_create();
            ogs_assert(DnnInfoList);

            for (j = 0; j < slice_data->num_of_session; j++) {
                ogs_session_t *session = NULL;

                if (j >= OGS_MAX_NUM_OF_SESS) {
                    ogs_warn("Ignore max session count overflow [%d>=%d]",
                        slice_data->num_of_session, OGS_MAX_NUM_OF_SESS);
                    break;
                }

                session = &slice_data->session[j];
                ogs_assert(session);
                ogs_assert(session->name);

                DnnInfo = ogs_calloc(1, sizeof(*DnnInfo));
                ogs_assert(DnnInfo);

                DnnInfo->dnn = session->name;

                /* 0-index DNN becomes the default DNN */
                if (j == 0) {
                    DnnInfo->is_default_dnn_indicator = true;
                    DnnInfo->default_dnn_indicator = true;
                }

                if (session->lbo_roaming_allowed == true) {
                    DnnInfo->is_lbo_roaming_allowed = true;
                    DnnInfo->lbo_roaming_allowed = true;
                }

                OpenAPI_list_add(DnnInfoList, DnnInfo);
            }

            SubscribedSnssaiInfo = ogs_calloc(1, sizeof(*SubscribedSnssaiInfo));
            ogs_assert(SubscribedSnssaiInfo);

            if (DnnInfoList->count)
                SubscribedSnssaiInfo->dnn_infos = DnnInfoList;
            else
                OpenAPI_list_free(DnnInfoList);

            SubscribedSnssaiInfoMap = OpenAPI_map_create(
                    ogs_sbi_s_nssai_to_string(&slice_data->s_nssai),
                    SubscribedSnssaiInfo);
            ogs_assert(SubscribedSnssaiInfoMap);
            ogs_assert(SubscribedSnssaiInfoMap->key);

            OpenAPI_list_add(SubscribedSnssaiInfoList, SubscribedSnssaiInfoMap);
        }

        if (SubscribedSnssaiInfoList->count)
            SmfSelectionSubscriptionData.subscribed_snssai_infos =
                SubscribedSnssaiInfoList;
        else
            OpenAPI_list_free(SubscribedSnssaiInfoList);

        if (!returnProvisionedData) {
            memset(&sendmsg, 0, sizeof(sendmsg));
            sendmsg.SmfSelectionSubscriptionData =
                    &SmfSelectionSubscriptionData;

            response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_OK);
            ogs_assert(response);
            ogs_assert(true == ogs_sbi_server_send_response(stream, response));
        }
    }
    if (processSmData) {
        int i, j;

        if (recvmsg->param.single_nssai_presence && !returnProvisionedData) {
            slice_data = ogs_slice_find_by_s_nssai(
                    subscription_data.slice, subscription_data.num_of_slice,
                    &recvmsg->param.s_nssai);

            if (!slice_data) {
                strerror = ogs_msprintf("[%s] Cannot find S_NSSAI"
                        "[SST:%d SD:0x%x]",
                        supi,
                        recvmsg->param.s_nssai.sst,
                        recvmsg->param.s_nssai.sd.v);
                status = OGS_SBI_HTTP_STATUS_NOT_FOUND;
                goto cleanup;
            }
        }

        /* According to 29.503 6.1.3.8.3.1
        * sm-data can be filtered by singleNssai or dnn query params.
        * If there is no filtering, then all NSSAIs and all DNNs are returned.
        */

        SessionManagementSubscriptionDataList = OpenAPI_list_create();
        ogs_assert(SessionManagementSubscriptionDataList);

        ogs_assert(subscription_data.num_of_slice);

        for (j = 0; j < subscription_data.num_of_slice; j++) {
            slice_data = &subscription_data.slice[j];

            if (!slice_data) {
                continue;
            }

            if (recvmsg->param.single_nssai_presence
                    && !returnProvisionedData) {
                if (slice_data->s_nssai.sst != recvmsg->param.s_nssai.sst ||
                        slice_data->s_nssai.sd.v !=
                        recvmsg->param.s_nssai.sd.v) {
                    continue;
                }
            }

            singleNSSAI = ogs_calloc(1, sizeof(*singleNSSAI));
            ogs_assert(singleNSSAI);

            dnnConfigurationList = ogs_calloc(1, sizeof(*dnnConfigurationList));
            ogs_assert(dnnConfigurationList);

            singleNSSAI->sst = slice_data->s_nssai.sst;
            singleNSSAI->sd = ogs_s_nssai_sd_to_string(slice_data->s_nssai.sd);

            for (i = 0; i < slice_data->num_of_session; i++) {
                ogs_session_t *session = NULL;

                if (i >= OGS_MAX_NUM_OF_SESS) {
                    ogs_warn("Ignore max session count overflow [%d>=%d]",
                        slice_data->num_of_session, OGS_MAX_NUM_OF_SESS);
                    break;
                }

                session = &slice_data->session[i];
                ogs_assert(session);
                ogs_assert(session->name);

                if (recvmsg->param.dnn &&
                    ogs_strcasecmp(recvmsg->param.dnn, session->name) != 0 &&
                    !returnProvisionedData)
                    continue;

                if (!session->qos.index) {
                    ogs_error("No 5QI");
                    continue;
                }
                if (!session->qos.arp.priority_level) {
                    ogs_error("No Priority Level");
                    continue;
                }

                if (!session->ambr.uplink && !session->ambr.downlink) {
                    ogs_error("No Session-AMBR");
                    continue;
                }

                dnnConfiguration = ogs_calloc(1, sizeof(*dnnConfiguration));
                ogs_assert(dnnConfiguration);

                pduSessionTypeList = ogs_calloc(1, sizeof(*pduSessionTypeList));
                ogs_assert(pduSessionTypeList);
                pduSessionTypeList->default_session_type =
                        session->session_type;

                pduSessionTypeList->allowed_session_types =
                        OpenAPI_list_create();
                ogs_assert(pduSessionTypeList->allowed_session_types);
                switch (pduSessionTypeList->default_session_type) {
                case OpenAPI_pdu_session_type_IPV4:
                    OpenAPI_list_add(pduSessionTypeList->allowed_session_types,
                            (void *)OpenAPI_pdu_session_type_IPV4);
                    break;
                case OpenAPI_pdu_session_type_IPV6:
                    OpenAPI_list_add(pduSessionTypeList->allowed_session_types,
                            (void *)OpenAPI_pdu_session_type_IPV6);
                    break;
                case OpenAPI_pdu_session_type_IPV4V6:
                    OpenAPI_list_add(pduSessionTypeList->allowed_session_types,
                            (void *)OpenAPI_pdu_session_type_IPV4);
                    OpenAPI_list_add(pduSessionTypeList->allowed_session_types,
                            (void *)OpenAPI_pdu_session_type_IPV6);
                    OpenAPI_list_add(pduSessionTypeList->allowed_session_types,
                            (void *)OpenAPI_pdu_session_type_IPV4V6);
                    break;
                default:
                    ogs_fatal("Unsupported PDN_TYPE[%d]",
                            pduSessionTypeList->default_session_type);
                    ogs_assert_if_reached();
                }

                dnnConfiguration->pdu_session_types = pduSessionTypeList;

                sscModeList = ogs_calloc(1, sizeof(*sscModeList));
                ogs_assert(sscModeList);
                sscModeList->default_ssc_mode = OpenAPI_ssc_mode_SSC_MODE_1;

                sscModeList->allowed_ssc_modes = OpenAPI_list_create();
                ogs_assert(sscModeList->allowed_ssc_modes);
                OpenAPI_list_add(sscModeList->allowed_ssc_modes,
                        (void *)OpenAPI_ssc_mode_SSC_MODE_1);
                OpenAPI_list_add(sscModeList->allowed_ssc_modes,
                        (void *)OpenAPI_ssc_mode_SSC_MODE_2);
                OpenAPI_list_add(sscModeList->allowed_ssc_modes,
                        (void *)OpenAPI_ssc_mode_SSC_MODE_3);

                dnnConfiguration->ssc_modes = sscModeList;

                _5gQoSProfile = ogs_calloc(1, sizeof(*_5gQoSProfile));
                ogs_assert(_5gQoSProfile);
                _5gQoSProfile->_5qi = session->qos.index;
                _5gQoSProfile->is_priority_level = true;
                _5gQoSProfile->priority_level = session->qos.arp.priority_level;
                _5gQoSProfile->arp = ogs_calloc(1, sizeof(OpenAPI_arp_t));
                ogs_assert(_5gQoSProfile->arp);
                _5gQoSProfile->arp->priority_level =
                    session->qos.arp.priority_level;
                if (session->qos.arp.pre_emption_capability ==
                        OGS_5GC_PRE_EMPTION_ENABLED)
                    _5gQoSProfile->arp->preempt_cap =
                            OpenAPI_preemption_capability_MAY_PREEMPT;
                else if (session->qos.arp.pre_emption_capability ==
                        OGS_5GC_PRE_EMPTION_DISABLED)
                    _5gQoSProfile->arp->preempt_cap =
                            OpenAPI_preemption_capability_NOT_PREEMPT;
                ogs_assert(_5gQoSProfile->arp->preempt_cap);

                if (session->qos.arp.pre_emption_vulnerability ==
                    OGS_5GC_PRE_EMPTION_ENABLED)
                    _5gQoSProfile->arp->preempt_vuln =
                        OpenAPI_preemption_vulnerability_PREEMPTABLE;
                else if (session->qos.arp.pre_emption_vulnerability ==
                    OGS_5GC_PRE_EMPTION_DISABLED)
                    _5gQoSProfile->arp->preempt_vuln =
                        OpenAPI_preemption_vulnerability_NOT_PREEMPTABLE;
                ogs_assert(_5gQoSProfile->arp->preempt_vuln);

                dnnConfiguration->_5g_qos_profile = _5gQoSProfile;

                ogs_assert(session->ambr.uplink || session->ambr.downlink);
                sessionAmbr = ogs_calloc(1, sizeof(*sessionAmbr));
                ogs_assert(sessionAmbr);
                sessionAmbr->uplink = ogs_sbi_bitrate_to_string(
                        session->ambr.uplink, OGS_SBI_BITRATE_KBPS);
                sessionAmbr->downlink = ogs_sbi_bitrate_to_string(
                        session->ambr.downlink, OGS_SBI_BITRATE_KBPS);

                dnnConfiguration->session_ambr = sessionAmbr;

                staticIpAddress = OpenAPI_list_create();
                ogs_assert(staticIpAddress);

                if (session->ue_ip.ipv4 || session->ue_ip.ipv6) {
                    ipAddress = ogs_calloc(1, sizeof(*ipAddress));
                    ogs_assert(ipAddress);

                    if (session->ue_ip.ipv4) {
                        ipAddress->ipv4_addr =
                            ogs_ipv4_to_string(session->ue_ip.addr);
                        ogs_assert(ipAddress->ipv4_addr);
                    }
                    if (session->ue_ip.ipv6) {
                        ipAddress->ipv6_addr =
                            ogs_ipv6addr_to_string(session->ue_ip.addr6);
                        ogs_assert(ipAddress->ipv6_addr);
                    }

                    if (ipAddress->ipv4_addr || ipAddress->ipv6_addr)
                        OpenAPI_list_add(staticIpAddress, ipAddress);
                    else
                        ogs_free(ipAddress);
                }

                if (staticIpAddress->count)
                    dnnConfiguration->static_ip_address = staticIpAddress;
                else
                    OpenAPI_list_free(staticIpAddress);

                dnnConfigurationMap = OpenAPI_map_create(
                        session->name, dnnConfiguration);
                ogs_assert(dnnConfigurationMap);
                OpenAPI_list_add(dnnConfigurationList, dnnConfigurationMap);

                if (session->ipv4_framed_routes) {
                    int i;
                    FrameRouteList = OpenAPI_list_create();

                    for (i = 0; i < OGS_MAX_NUM_OF_FRAMED_ROUTES_IN_PDI; i++) {
                        const char *route = session->ipv4_framed_routes[i];
                        if (!route) break;
                        OpenAPI_list_add(FrameRouteList,
                                        OpenAPI_frame_route_info_create(
                                                ogs_strdup(route), NULL));
                    }
                    dnnConfiguration->ipv4_frame_route_list = FrameRouteList;
                }

                if (session->ipv6_framed_routes) {
                    int i;
                    FrameRouteList = OpenAPI_list_create();

                    for (i = 0; i < OGS_MAX_NUM_OF_FRAMED_ROUTES_IN_PDI; i++) {
                        const char *route = session->ipv6_framed_routes[i];
                        if (!route) break;
                        OpenAPI_list_add(FrameRouteList,
                                        OpenAPI_frame_route_info_create(
                                                NULL, ogs_strdup(route)));
                    }
                    dnnConfiguration->ipv6_frame_route_list = FrameRouteList;
                }
            }

            if (dnnConfigurationList->count) {
                SessionManagementSubscriptionData = ogs_calloc(1,
                        sizeof(*SessionManagementSubscriptionData));
                ogs_assert(SessionManagementSubscriptionData);
                SessionManagementSubscriptionData->single_nssai = singleNSSAI;
                SessionManagementSubscriptionData->dnn_configurations =
                    dnnConfigurationList;
                OpenAPI_list_add(SessionManagementSubscriptionDataList,
                    SessionManagementSubscriptionData);
            } else {
                if (singleNSSAI->sd)
                    ogs_free(singleNSSAI->sd);
                ogs_free(singleNSSAI);
                OpenAPI_list_free(dnnConfigurationList);
            }
        }

        memset(&smSubsData, 0, sizeof(smSubsData));
        smSubsData.session_management_subscription_data_list =
            SessionManagementSubscriptionDataList;

        if (!returnProvisionedData) {
            if (!SessionManagementSubscriptionDataList->count) {
                OpenAPI_list_free(SessionManagementSubscriptionDataList);

                strerror = ogs_msprintf("[%s] Cannot find S_NSSAI with DNN"
                        "[SST:%d SD:0x%x, DNN:%s]",
                        supi,
                        recvmsg->param.s_nssai.sst,
                        recvmsg->param.s_nssai.sd.v,
                        recvmsg->param.dnn);
                status = OGS_SBI_HTTP_STATUS_NOT_FOUND;
                goto cleanup;
            }
            memset(&sendmsg, 0, sizeof(sendmsg));

            sendmsg.SessionManagementSubscriptionDataList =
                    SessionManagementSubscriptionDataList;
            ogs_assert(sendmsg.SessionManagementSubscriptionDataList);

            response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_OK);
            ogs_assert(response);
            ogs_assert(true == ogs_sbi_server_send_response(stream, response));
        }
    }

    /* Build Provisioned Data Sets */
    if (returnProvisionedData) {
        OpenAPI_provisioned_data_sets_t ProvisionedDataSets;

        memset(&ProvisionedDataSets, 0,
                sizeof(ProvisionedDataSets));

        if (processAmData) {
            ProvisionedDataSets.am_data = &AccessAndMobilitySubscriptionData;
        }
        if (processSmfSel) {
            ProvisionedDataSets.smf_sel_data = &SmfSelectionSubscriptionData;
        }
        if (processSmData) {
            ProvisionedDataSets.sm_data = &smSubsData;
        }
        memset(&sendmsg, 0, sizeof(sendmsg));
        sendmsg.ProvisionedDataSets = &ProvisionedDataSets;

        response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_OK);
        ogs_assert(response);
        ogs_assert(true == ogs_sbi_server_send_response(stream, response));
    }

    /* Free resources used above */
    if (processAmData) {
        OpenAPI_lnode_t *node = NULL;

        OpenAPI_list_for_each(GpsiList, node) {
            if (node->data) ogs_free(node->data);
        }
        OpenAPI_list_free(GpsiList);

        if (SubscribedUeAmbr.uplink)
            ogs_free(SubscribedUeAmbr.uplink);
        if (SubscribedUeAmbr.downlink)
            ogs_free(SubscribedUeAmbr.downlink);

        OpenAPI_list_for_each(DefaultSingleNssaiList, node) {
            OpenAPI_snssai_t *Snssai = node->data;
            if (Snssai) {
                if (Snssai->sd)
                    ogs_free(Snssai->sd);
                ogs_free(Snssai);
            }
        }
        OpenAPI_list_free(DefaultSingleNssaiList);
        OpenAPI_list_for_each(SingleNssaiList, node) {
            OpenAPI_snssai_t *Snssai = node->data;
            if (Snssai) {
                if (Snssai->sd)
                    ogs_free(Snssai->sd);
                ogs_free(Snssai);
            }
        }
        OpenAPI_list_free(SingleNssaiList);

        if (QmcConfigInfo)
            OpenAPI_qmc_config_info_free(QmcConfigInfo);
        if (MbsrOperationAllowed)
            OpenAPI_mbsr_operation_allowed_free(MbsrOperationAllowed);
        if (CagData)
            OpenAPI_cag_data_free(CagData);
    }
    if (processSmfSel) {
        OpenAPI_lnode_t *node = NULL, *node2 = NULL;

        SubscribedSnssaiInfoList =
            SmfSelectionSubscriptionData.subscribed_snssai_infos;
        OpenAPI_list_for_each(SubscribedSnssaiInfoList, node) {
            SubscribedSnssaiInfoMap = node->data;
            if (SubscribedSnssaiInfoMap) {
                SubscribedSnssaiInfo = SubscribedSnssaiInfoMap->value;
                if (SubscribedSnssaiInfo) {
                    DnnInfoList = SubscribedSnssaiInfo->dnn_infos;
                    if (DnnInfoList) {
                        OpenAPI_list_for_each(DnnInfoList, node2) {
                            DnnInfo = node2->data;
                            if (DnnInfo) {
                                ogs_free(DnnInfo);
                            }
                        }
                        OpenAPI_list_free(DnnInfoList);
                    }
                    ogs_free(SubscribedSnssaiInfo);
                }
                if (SubscribedSnssaiInfoMap->key)
                    ogs_free(SubscribedSnssaiInfoMap->key);
                ogs_free(SubscribedSnssaiInfoMap);
            }
        }
        OpenAPI_list_free(SubscribedSnssaiInfoList);
    }
    if (processSmData) {
        OpenAPI_lnode_t *node = NULL, *node2 = NULL, *node3 = NULL;

        OpenAPI_list_for_each(SessionManagementSubscriptionDataList, node) {
            SessionManagementSubscriptionData = node->data;
            if (SessionManagementSubscriptionData->single_nssai) {
                singleNSSAI = SessionManagementSubscriptionData->single_nssai;
                if (singleNSSAI->sd)
                    ogs_free(singleNSSAI->sd);
                ogs_free(singleNSSAI);
            }

            if (SessionManagementSubscriptionData->dnn_configurations) {
                dnnConfigurationList =
                        SessionManagementSubscriptionData->dnn_configurations;
                OpenAPI_list_for_each(dnnConfigurationList, node2) {
                    dnnConfigurationMap = node2->data;
                    if (dnnConfigurationMap) {
                        dnnConfiguration = dnnConfigurationMap->value;
                        if (dnnConfiguration) {
                            pduSessionTypeList =
                                    dnnConfiguration->pdu_session_types;
                            if (pduSessionTypeList) {
                                if (pduSessionTypeList->allowed_session_types)
                                    OpenAPI_list_free(
                                            pduSessionTypeList->allowed_session_types);
                                ogs_free(pduSessionTypeList);
                            }
                            sscModeList = dnnConfiguration->ssc_modes;;
                            if (sscModeList) {
                                if (sscModeList->allowed_ssc_modes)
                                    OpenAPI_list_free(
                                            sscModeList->allowed_ssc_modes);
                                ogs_free(sscModeList);
                            }
                            _5gQoSProfile = dnnConfiguration->_5g_qos_profile;
                            if (_5gQoSProfile) {
                                if (_5gQoSProfile->arp)
                                    ogs_free(_5gQoSProfile->arp);
                                ogs_free(_5gQoSProfile);
                            }

                            sessionAmbr = dnnConfiguration->session_ambr;
                            if (sessionAmbr) {
                                if (sessionAmbr->uplink)
                                    ogs_free(sessionAmbr->uplink);
                                if (sessionAmbr->downlink)
                                    ogs_free(sessionAmbr->downlink);
                                ogs_free(sessionAmbr);
                            }

                            staticIpAddress =
                                    dnnConfiguration->static_ip_address;
                            if (staticIpAddress) {
                                OpenAPI_list_for_each(staticIpAddress, node3) {
                                    if (node3->data) {
                                        ipAddress = node3->data;
                                        if (ipAddress) {
                                            if (ipAddress->ipv4_addr)
                                                ogs_free(ipAddress->ipv4_addr);
                                            if (ipAddress->ipv6_addr)
                                                ogs_free(ipAddress->ipv6_addr);
                                            ogs_free(ipAddress);
                                        }
                                    }
                                }
                                OpenAPI_list_free(staticIpAddress);
                            }

                            FrameRouteList =
                                    dnnConfiguration->ipv4_frame_route_list;
                            OpenAPI_list_for_each(FrameRouteList, node3) {
                                OpenAPI_frame_route_info_t *frame = node3->data;
                                if (frame)
                                    ogs_free(frame);
                            }
                            OpenAPI_list_free(FrameRouteList);

                            FrameRouteList =
                                    dnnConfiguration->ipv6_frame_route_list;
                            OpenAPI_list_for_each(FrameRouteList, node3) {
                                OpenAPI_frame_route_info_t *frame = node3->data;
                                if (frame)
                                    ogs_free(frame);
                            }
                            OpenAPI_list_free(FrameRouteList);

                            ogs_free(dnnConfiguration);
                        }
                        ogs_free(dnnConfigurationMap);
                    }
                }
                OpenAPI_list_free(dnnConfigurationList);
            }
            ogs_free(SessionManagementSubscriptionData);
        }
        OpenAPI_list_free(SessionManagementSubscriptionDataList);
    }

    ogs_subscription_data_free(&subscription_data);

    return true;

cleanup:
    ogs_assert(strerror);
    ogs_assert(status);
    ogs_error("%s", strerror);
    ogs_assert(true ==
        ogs_sbi_server_send_error(stream, status, recvmsg, strerror, NULL,
                NULL));
    ogs_free(strerror);

    ogs_subscription_data_free(&subscription_data);

    return false;
}

/* The MBSSessionPolicyControlData resource, /policy-data/mbs-session-pol-data/{polSessionId}, has the retrieval only.
 * Basis: 3GPP TS 29.519 V19.9.0, clause 5.2.16.3.1. */
static bool handle_mbs_session_pol_data(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    udr_mbs_answer_t answer;
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response;
    bool ok;

    if (!recvmsg->h.resource.component[2] || recvmsg->h.resource.component[3]) {
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, recvmsg,
                "No polSessionId", recvmsg->h.uri, NULL));
        return false;
    }
    if (strcmp(recvmsg->h.method, OGS_SBI_HTTP_METHOD_GET) != 0) {
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, recvmsg,
                "Invalid HTTP method", recvmsg->h.method, NULL));
        return false;
    }

    udr_mbs_sess_pol_get(recvmsg->h.resource.component[2], recvmsg->param.supp_feat, &answer);
    ok = answer.status == OGS_SBI_HTTP_STATUS_OK;
    if (ok) {
        memset(&sendmsg, 0, sizeof(sendmsg));
        sendmsg.MbsSessPolCtrlData = answer.data;
        response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_OK);
        ogs_assert(response);
        ogs_assert(true == ogs_sbi_server_send_response(stream, response));
    } else {
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, answer.status, recvmsg, answer.title, recvmsg->h.uri, answer.cause));
    }
    udr_mbs_answer_clear(&answer);
    return ok;
}

/* The notification of a change of an IPTV configuration to the subscriptions that match it (TS 29.519 V19.9.0 clauses 6.2.13.1 and
 * 6.3.4): one notification for each subscription. \p before is NULL for a creation, \p after for a deletion. */
static void notify_iptv_change(const char *res_uri_base, const char *id,
        const OpenAPI_iptv_config_data_t *before, const OpenAPI_iptv_config_data_t *after)
{
    OpenAPI_list_t *targets = udr_app_subs_iptv_targets(before, after);
    OpenAPI_lnode_t *node;
    char *res_uri = ogs_msprintf("%s/%s", res_uri_base, id);

    ogs_assert(res_uri);
    OpenAPI_list_for_each(targets, node) {
        udr_app_subs_target_t *target = node->data;
        OpenAPI_application_data_change_notif_t *notif = udr_app_subs_iptv_notif(after, res_uri, target->notif_id);

        if (!udr_sbi_send_application_data_notify(target->notification_uri, notif))
            ogs_error("The notification of the change of [%s] to [%s] was not sent", res_uri, target->notification_uri);
        OpenAPI_application_data_change_notif_free(notif);
    }
    udr_app_subs_targets_free(targets);
    ogs_free(res_uri);
}

/* The Application Data Subscriptions, /application-data/subs-to-notify (POST and GET), and the Individual Application Data
 * Subscription, /application-data/subs-to-notify/{subsId} (PUT, DELETE and GET).
 * Basis: 3GPP TS 29.519 V19.9.0, clauses 6.2.13 and 6.2.14. */
static bool handle_application_data_subs(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    udr_app_subs_answer_t answer;
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response;
    ogs_sbi_server_t *server;
    ogs_sbi_header_t header;
    const char *method = recvmsg->h.method;
    const char *id = recvmsg->h.resource.component[2];
    OpenAPI_data_filter_t *filter = NULL;
    char *location = NULL;
    bool ok;

    server = ogs_sbi_server_from_stream(stream);
    ogs_assert(server);

    if (recvmsg->h.resource.component[3]) {
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, recvmsg,
                "Unknown resource name", recvmsg->h.uri, NULL));
        return false;
    }

    memset(&sendmsg, 0, sizeof(sendmsg));
    memset(&answer, 0, sizeof(answer));
    if (!id) {
        if (!strcmp(method, OGS_SBI_HTTP_METHOD_POST)) {
            if (!recvmsg->ApplicationDataSubs) {
                ogs_assert(true ==
                    ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                        "No ApplicationDataSubs", recvmsg->h.uri, "MANDATORY_IE_MISSING"));
                return false;
            }
            udr_app_subs_create(recvmsg->ApplicationDataSubs, &answer);
            sendmsg.ApplicationDataSubs = answer.data;
            if (answer.id) {
                memset(&header, 0, sizeof(header));
                header.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_nudr_dr);
                header.api.version = (char *)OGS_SBI_API_V1;
                header.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_APPLICATION_DATA;
                header.resource.component[1] = (char *)OGS_SBI_RESOURCE_NAME_SUBS_TO_NOTIFY;
                header.resource.component[2] = answer.id;
                location = ogs_sbi_server_uri(server, &header);
                ogs_assert(location);
                sendmsg.http.location = location;
            }
        } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_GET)) {
            if (recvmsg->param.data_filter) {
                cJSON *json = cJSON_Parse(recvmsg->param.data_filter);

                filter = json ? OpenAPI_data_filter_parseFromJSON(json) : NULL;
                if (json) cJSON_Delete(json);
                if (!filter) {
                    ogs_assert(true ==
                        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                            "The data-filter is not a DataFilter", recvmsg->h.uri, "INVALID_QUERY_PARAM"));
                    return false;
                }
            }
            udr_app_subs_query(filter, &answer);
            sendmsg.ApplicationDataSubsList = answer.list;
            if (filter) OpenAPI_data_filter_free(filter);
        } else {
            ogs_assert(true ==
                ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, recvmsg,
                    "Invalid HTTP method", method, NULL));
            return false;
        }
    } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_PUT)) {
        if (!recvmsg->ApplicationDataSubs) {
            ogs_assert(true ==
                ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                    "No ApplicationDataSubs", recvmsg->h.uri, "MANDATORY_IE_MISSING"));
            return false;
        }
        udr_app_subs_put(id, recvmsg->ApplicationDataSubs, &answer);
        sendmsg.ApplicationDataSubs = answer.data;
    } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_GET)) {
        udr_app_subs_get(id, &answer);
        sendmsg.ApplicationDataSubs = answer.data;
    } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_DELETE)) {
        udr_app_subs_delete(id, &answer);
    } else {
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, recvmsg,
                "Invalid HTTP method", method, NULL));
        return false;
    }

    ok = answer.status < 300;
    if (ok) {
        response = ogs_sbi_build_response(&sendmsg, answer.status);
        ogs_assert(response);
        ogs_assert(true == ogs_sbi_server_send_response(stream, response));
    } else {
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, answer.status, recvmsg, answer.title, recvmsg->h.uri, answer.cause));
    }
    /* the answer owns the data that the response was built from */
    memset(&sendmsg, 0, sizeof(sendmsg));
    udr_app_subs_answer_clear(&answer);
    if (location) ogs_free(location);
    return ok;
}

/* The IPTV Configurations, /application-data/iptvConfigData (a query), and the Individual IPTV Configuration,
 * /application-data/iptvConfigData/{configurationId} (PUT, PATCH and DELETE).
 * Basis: 3GPP TS 29.519 V19.9.0, clauses 6.2.11 and 6.2.12. */
bool udr_nudr_dr_handle_application_data(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    udr_iptv_answer_t answer;
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response;
    ogs_sbi_server_t *server;
    ogs_sbi_header_t header;
    const char *method = recvmsg->h.method;
    char *res_uri_base = NULL, *location = NULL;
    const char *id = recvmsg->h.resource.component[2];
    bool ok;

    ogs_assert(stream);
    server = ogs_sbi_server_from_stream(stream);
    ogs_assert(server);

    if (recvmsg->h.resource.component[1] &&
            !strcmp(recvmsg->h.resource.component[1], OGS_SBI_RESOURCE_NAME_SUBS_TO_NOTIFY))
        return handle_application_data_subs(stream, recvmsg);

    if (!recvmsg->h.resource.component[1] ||
            strcmp(recvmsg->h.resource.component[1], OGS_SBI_RESOURCE_NAME_IPTV_CONFIG_DATA) != 0 ||
            recvmsg->h.resource.component[3]) {
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, recvmsg,
                "Unknown resource name", recvmsg->h.uri, NULL));
        return false;
    }

    memset(&header, 0, sizeof(header));
    header.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_nudr_dr);
    header.api.version = (char *)OGS_SBI_API_V1;
    header.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_APPLICATION_DATA;
    header.resource.component[1] = (char *)OGS_SBI_RESOURCE_NAME_IPTV_CONFIG_DATA;
    res_uri_base = ogs_sbi_server_uri(server, &header);
    ogs_assert(res_uri_base);

    memset(&sendmsg, 0, sizeof(sendmsg));
    if (!id) {
        udr_iptv_query_t query;

        if (strcmp(method, OGS_SBI_HTTP_METHOD_GET) != 0) {
            ogs_free(res_uri_base);
            ogs_assert(true ==
                ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, recvmsg,
                    "Invalid HTTP method", method, NULL));
            return false;
        }
        memset(&query, 0, sizeof(query));
        query.config_ids = recvmsg->param.config_ids;
        query.dnns = recvmsg->param.dnns;
        query.snssais = recvmsg->param.snssais;
        query.supis = recvmsg->param.supis;
        query.inter_group_ids = recvmsg->param.inter_group_ids;
        query.res_uri_base = res_uri_base;
        udr_iptv_config_query(&query, &answer);
        sendmsg.IptvConfigDataList = answer.list;
    } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_PUT)) {
        if (!recvmsg->IptvConfigData) {
            ogs_free(res_uri_base);
            ogs_assert(true ==
                ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                    "No IptvConfigData", recvmsg->h.uri, "MANDATORY_IE_MISSING"));
            return false;
        }
        udr_iptv_config_put(id, recvmsg->IptvConfigData, &answer);
        sendmsg.IptvConfigData = answer.data;
        if (answer.created) {
            header.resource.component[2] = (char *)id;
            location = ogs_sbi_server_uri(server, &header);
            ogs_assert(location);
            sendmsg.http.location = location;
        }
    } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_PATCH)) {
        if (!recvmsg->IptvConfigDataPatch) {
            ogs_free(res_uri_base);
            ogs_assert(true ==
                ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                    "No IptvConfigDataPatch", recvmsg->h.uri, "MANDATORY_IE_MISSING"));
            return false;
        }
        udr_iptv_config_patch(id, recvmsg->IptvConfigDataPatch, &answer);
        sendmsg.IptvConfigData = answer.data;
    } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_DELETE)) {
        udr_iptv_config_delete(id, &answer);
    } else {
        ogs_free(res_uri_base);
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, recvmsg,
                "Invalid HTTP method", method, NULL));
        return false;
    }

    ok = answer.status < 300;
    if (ok) {
        response = ogs_sbi_build_response(&sendmsg, answer.status);
        ogs_assert(response);
        ogs_assert(true == ogs_sbi_server_send_response(stream, response));
    } else {
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, answer.status, recvmsg, answer.title, recvmsg->h.uri, answer.cause));
    }
    /* Why: the subscriptions to the changes of application data are told of a creation, a replacement, a modification and a deletion of
     * an IPTV configuration, after the consumer that made the change has its answer.
     * Basis: 3GPP TS 29.519 V19.9.0, clause 6.2.13.1. */
    if (ok && id && strcmp(method, OGS_SBI_HTTP_METHOD_GET) != 0) {
        if (!strcmp(method, OGS_SBI_HTTP_METHOD_DELETE))
            notify_iptv_change(res_uri_base, id, answer.before, NULL);
        else if (!strcmp(method, OGS_SBI_HTTP_METHOD_PATCH))
            notify_iptv_change(res_uri_base, id, answer.data, answer.data);
        else
            notify_iptv_change(res_uri_base, id, answer.before, answer.data);
    }
    /* the answer owns the data that the response was built from */
    memset(&sendmsg, 0, sizeof(sendmsg));
    udr_iptv_answer_clear(&answer);
    if (location) ogs_free(location);
    ogs_free(res_uri_base);
    return ok;
}

bool udr_nudr_dr_handle_policy_data(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    int rv, i, status = 0;
    char *strerror = NULL;

    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;

    ogs_subscription_data_t subscription_data;
    ogs_slice_data_t *slice_data = NULL;

    ogs_assert(stream);
    ogs_assert(recvmsg);

    memset(&subscription_data, 0, sizeof(ogs_subscription_data_t));

    SWITCH(recvmsg->h.resource.component[1])
    CASE(OGS_SBI_RESOURCE_NAME_UES)
        char *supi = recvmsg->h.resource.component[2];

        if (!supi) {
            strerror = ogs_msprintf("No SUPI");
            status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
            goto cleanup;
        }

        if (strncmp(supi,
                OGS_ID_SUPI_TYPE_IMSI, strlen(OGS_ID_SUPI_TYPE_IMSI)) != 0) {
            strerror = ogs_msprintf("[%s] Unknown SUPI Type", supi);
            status = OGS_SBI_HTTP_STATUS_FORBIDDEN;
            goto cleanup;
        }

        SWITCH(recvmsg->h.method)
        CASE(OGS_SBI_HTTP_METHOD_GET)
            OpenAPI_lnode_t *node = NULL, *node2 = NULL;

            rv = ogs_dbi_subscription_data(supi, &subscription_data);
            if (rv != OGS_OK) {
                strerror = ogs_msprintf("[%s] Cannot find SUPI in DB", supi);
                status = OGS_SBI_HTTP_STATUS_NOT_FOUND;
                goto cleanup;
            }

            SWITCH(recvmsg->h.resource.component[3])
            CASE(OGS_SBI_RESOURCE_NAME_AM_DATA)
                OpenAPI_am_policy_data_t AmPolicyData;

                memset(&AmPolicyData, 0, sizeof(AmPolicyData));

                memset(&sendmsg, 0, sizeof(sendmsg));
                sendmsg.AmPolicyData = &AmPolicyData;

                response = ogs_sbi_build_response(
                        &sendmsg, OGS_SBI_HTTP_STATUS_OK);
                ogs_assert(response);
                ogs_assert(true ==
                        ogs_sbi_server_send_response(stream, response));

                break;

            CASE(OGS_SBI_RESOURCE_NAME_SM_DATA)
                OpenAPI_sm_policy_data_t SmPolicyData;

                OpenAPI_list_t *SmPolicySnssaiDataList = NULL;
                OpenAPI_map_t *SmPolicySnssaiDataMap = NULL;
                OpenAPI_sm_policy_snssai_data_t *SmPolicySnssaiData = NULL;

                OpenAPI_snssai_t *sNSSAI = NULL;

                OpenAPI_list_t *SmPolicyDnnDataList = NULL;
                OpenAPI_map_t *SmPolicyDnnDataMap = NULL;
                OpenAPI_sm_policy_dnn_data_t *SmPolicyDnnData = NULL;

                if (!recvmsg->param.snssai_presence) {
                    strerror = ogs_msprintf("[%s] No S_NSSAI", supi);
                    status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
                    goto cleanup;
                }

                ogs_assert(subscription_data.num_of_slice);
                slice_data = ogs_slice_find_by_s_nssai(
                        subscription_data.slice, subscription_data.num_of_slice,
                        &recvmsg->param.s_nssai);

                if (!slice_data) {
                    strerror = ogs_msprintf(
                            "[%s] Cannot find S_NSSAI[SST:%d SD:0x%x]",
                            supi,
                            recvmsg->param.s_nssai.sst,
                            recvmsg->param.s_nssai.sd.v);
                    status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
                    goto cleanup;
                }

                sNSSAI = ogs_calloc(1, sizeof(*sNSSAI));
                ogs_assert(sNSSAI);
                sNSSAI->sst = slice_data->s_nssai.sst;
                sNSSAI->sd = ogs_s_nssai_sd_to_string(slice_data->s_nssai.sd);

                SmPolicyDnnDataList = OpenAPI_list_create();
                ogs_assert(SmPolicyDnnDataList);

                slice_data = &subscription_data.slice[0];

                for (i = 0; i < slice_data->num_of_session; i++) {
                    ogs_session_t *session = NULL;

                    if (i >= OGS_MAX_NUM_OF_SESS) {
                        ogs_warn("Ignore max session count overflow [%d>=%d]",
                            slice_data->num_of_session, OGS_MAX_NUM_OF_SESS);
                        break;
                    }

                    session = &slice_data->session[i];
                    ogs_assert(session);
                    ogs_assert(session->name);

                    if (recvmsg->param.dnn &&
                        ogs_strcasecmp(recvmsg->param.dnn, session->name) != 0)
                        continue;

                    SmPolicyDnnData = ogs_calloc(1, sizeof(*SmPolicyDnnData));
                    ogs_assert(SmPolicyDnnData);

                    SmPolicyDnnData->dnn = session->name;

                    SmPolicyDnnDataMap = OpenAPI_map_create(
                            session->name, SmPolicyDnnData);
                    ogs_assert(SmPolicyDnnDataMap);

                    OpenAPI_list_add(SmPolicyDnnDataList, SmPolicyDnnDataMap);
                }

                SmPolicySnssaiData = ogs_calloc(1, sizeof(*SmPolicySnssaiData));
                ogs_assert(SmPolicySnssaiData);

                SmPolicySnssaiData->snssai = sNSSAI;
                if (SmPolicyDnnDataList->count)
                    SmPolicySnssaiData->sm_policy_dnn_data =
                        SmPolicyDnnDataList;
                else
                    OpenAPI_list_free(SmPolicyDnnDataList);

                SmPolicySnssaiDataMap = OpenAPI_map_create(
                        ogs_sbi_s_nssai_to_string(&recvmsg->param.s_nssai),
                        SmPolicySnssaiData);
                ogs_assert(SmPolicySnssaiDataMap);
                ogs_assert(SmPolicySnssaiDataMap->key);

                SmPolicySnssaiDataList = OpenAPI_list_create();
                ogs_assert(SmPolicySnssaiDataList);

                OpenAPI_list_add(SmPolicySnssaiDataList, SmPolicySnssaiDataMap);

                memset(&SmPolicyData, 0, sizeof(SmPolicyData));

                if (SmPolicySnssaiDataList->count)
                    SmPolicyData.sm_policy_snssai_data = SmPolicySnssaiDataList;
                else
                    OpenAPI_list_free(SmPolicySnssaiDataList);

                memset(&sendmsg, 0, sizeof(sendmsg));
                sendmsg.SmPolicyData = &SmPolicyData;

                response = ogs_sbi_build_response(
                        &sendmsg, OGS_SBI_HTTP_STATUS_OK);
                ogs_assert(response);
                ogs_assert(true ==
                        ogs_sbi_server_send_response(stream, response));

                SmPolicySnssaiDataList = SmPolicyData.sm_policy_snssai_data;
                OpenAPI_list_for_each(SmPolicySnssaiDataList, node) {
                    SmPolicySnssaiDataMap = node->data;
                    if (SmPolicySnssaiDataMap) {
                        SmPolicySnssaiData = SmPolicySnssaiDataMap->value;
                        if (SmPolicySnssaiData) {
                            sNSSAI = SmPolicySnssaiData->snssai;
                            if (sNSSAI) {
                                if (sNSSAI->sd) ogs_free(sNSSAI->sd);
                                ogs_free(sNSSAI);
                            }
                            SmPolicyDnnDataList =
                                SmPolicySnssaiData->sm_policy_dnn_data;
                            if (SmPolicyDnnDataList) {
                                OpenAPI_list_for_each(
                                        SmPolicyDnnDataList, node2) {
                                    SmPolicyDnnDataMap = node2->data;
                                    if (SmPolicyDnnDataMap) {
                                        SmPolicyDnnData =
                                            SmPolicyDnnDataMap->value;
                                        if (SmPolicyDnnData) {
                                            ogs_free(SmPolicyDnnData);
                                        }
                                        ogs_free(SmPolicyDnnDataMap);
                                    }
                                }
                                OpenAPI_list_free(SmPolicyDnnDataList);
                            }
                            ogs_free(SmPolicySnssaiData);
                        }
                        if (SmPolicySnssaiDataMap->key)
                            ogs_free(SmPolicySnssaiDataMap->key);
                        ogs_free(SmPolicySnssaiDataMap);
                    }
                }
                OpenAPI_list_free(SmPolicySnssaiDataList);

                break;

            DEFAULT
                strerror = ogs_msprintf("Invalid resource name [%s]",
                        recvmsg->h.resource.component[3]);
                status = OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED;
                goto cleanup;
            END

            break;

        DEFAULT
            strerror = ogs_msprintf("Invalid HTTP method [%s]",
                    recvmsg->h.method);
            status = OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED;
            goto cleanup;
        END

        break;

    CASE(OGS_SBI_RESOURCE_NAME_MBS_SESSION_POL_DATA)
        bool handled = handle_mbs_session_pol_data(stream, recvmsg);

        ogs_subscription_data_free(&subscription_data);
        return handled;

    DEFAULT
        strerror = ogs_msprintf("Invalid resource name [%s]",
                recvmsg->h.resource.component[1]);
        status = OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED;
        goto cleanup;
    END

    ogs_subscription_data_free(&subscription_data);

    return true;

cleanup:
    ogs_assert(strerror);
    ogs_assert(status);
    ogs_error("%s", strerror);
    ogs_assert(true ==
        ogs_sbi_server_send_error(stream, status, recvmsg, strerror,
                NULL, NULL));
    ogs_free(strerror);

    ogs_subscription_data_free(&subscription_data);

    return false;
}
