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

#include "nudm-build.h"

ogs_sbi_request_t *smf_nudm_sdm_build_get(smf_sess_t *sess, void *data)
{
    smf_ue_t *smf_ue = NULL;
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;

    ogs_assert(sess);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);
    ogs_assert(smf_ue->supi);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_GET;
    message.h.service.name =
        OpenAPI_service_name_ToString(OpenAPI_service_name_nudm_sdm);
    message.h.api.version = (char *)OGS_SBI_API_V2;
    message.h.resource.component[0] = smf_ue->supi;
    message.h.resource.component[1] = data;

    /* The GET of the MBS subscription data has one query parameter, supported-features: TS 29.503 V19.7.0 table 6.1.3.31.3.1-1
     * lists only "supported-features", clause 5.2.2.2.23 says "The request contains the UE's identity (/{supi}), the type of
     * the requested information (/mbs-data) and query parameters (supported-features)." and the OpenAPI file of the build
     * (TS29503_Nudm_SDM.yaml, operation GetMbsData) declares no other query parameter. The SMF claims no feature, so the request
     * has no query parameter. The GET of the session management data keeps the three that its resource defines. */
    if (!data || strcmp((const char *)data, OGS_SBI_RESOURCE_NAME_5MBS_DATA) != 0) {
        message.param.single_nssai_presence = true;
        memcpy(&message.param.s_nssai, &sess->s_nssai,
                sizeof(message.param.s_nssai));

        message.param.plmn_id_presence = true;
        memcpy(&message.param.plmn_id, &sess->serving_plmn_id,
                sizeof(message.param.plmn_id));

        if (sess->session.name)
            message.param.dnn = sess->session.name;
    }

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

    return request;
}

ogs_sbi_request_t *smf_nudm_uecm_build_registration(
        smf_sess_t *sess, void *data)
{
    smf_ue_t *smf_ue = NULL;
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;

    OpenAPI_smf_registration_t SmfRegistration;
    OpenAPI_snssai_t single_nssai;

    ogs_assert(sess);
    ogs_assert(sess->psi);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);
    ogs_assert(smf_ue->supi);

    memset(&message, 0, sizeof(message));

    memset(&SmfRegistration, 0, sizeof(SmfRegistration));
    message.SmfRegistration = &SmfRegistration;

    memset(&single_nssai, 0, sizeof(single_nssai));
    SmfRegistration.single_nssai = &single_nssai;

    message.h.method = (char *)OGS_SBI_HTTP_METHOD_PUT;
    message.h.service.name =
        OpenAPI_service_name_ToString(OpenAPI_service_name_nudm_uecm);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = smf_ue->supi;
    message.h.resource.component[1] =
        (char *)OGS_SBI_RESOURCE_NAME_REGISTRATIONS;
    message.h.resource.component[2] =
        (char *)OGS_SBI_RESOURCE_NAME_SMF_REGISTRATIONS;
    message.h.resource.component[3] = ogs_msprintf("%d", sess->psi);
    if (!message.h.resource.component[3]) {
        ogs_error("No memory : message.h.resource.component[3]");
        goto end;
    }

    SmfRegistration.smf_instance_id =
        NF_INSTANCE_ID(ogs_sbi_self()->nf_instance);
    SmfRegistration.pdu_session_id = sess->psi;

    single_nssai.sst = sess->s_nssai.sst;
    single_nssai.sd = ogs_s_nssai_sd_to_string(sess->s_nssai.sd);

    SmfRegistration.dnn = sess->session.name;

    SmfRegistration.plmn_id = ogs_sbi_build_plmn_id(&sess->serving_plmn_id);
    if (!SmfRegistration.plmn_id) {
        ogs_error("No memory : SmfRegistration.plmn_id");
        goto end;
    }

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

end:
    ogs_free(message.h.resource.component[3]);
    ogs_free(single_nssai.sd);
    ogs_sbi_free_plmn_id(SmfRegistration.plmn_id);

    return request;
}

ogs_sbi_request_t *smf_nudm_uecm_build_deregistration(
        smf_sess_t *sess, void *data)
{
    smf_ue_t *smf_ue = NULL;
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;

    ogs_assert(sess);
    ogs_assert(sess->psi);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);
    ogs_assert(smf_ue->supi);

    memset(&message, 0, sizeof(message));

    message.h.method = (char *)OGS_SBI_HTTP_METHOD_DELETE;
    message.h.service.name =
        OpenAPI_service_name_ToString(OpenAPI_service_name_nudm_uecm);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = smf_ue->supi;
    message.h.resource.component[1] =
        (char *)OGS_SBI_RESOURCE_NAME_REGISTRATIONS;
    message.h.resource.component[2] =
        (char *)OGS_SBI_RESOURCE_NAME_SMF_REGISTRATIONS;
    message.h.resource.component[3] = ogs_msprintf("%d", sess->psi);
    if (!message.h.resource.component[3]) {
        ogs_error("No memory : message.h.resource.component[3]");
        goto end;
    }

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

end:
    ogs_free(message.h.resource.component[3]);

    return request;
}

ogs_sbi_request_t *smf_nudm_sdm_build_subscription(
        smf_sess_t *sess, void *data)
{
    ogs_sbi_message_t message;
    ogs_sbi_header_t header;
    ogs_sbi_request_t *request = NULL;
    ogs_sbi_server_t *server = NULL;
    smf_ue_t *smf_ue;

    OpenAPI_sdm_subscription_t SDMSubscription;
    OpenAPI_snssai_t sNSSAI;
    uint64_t supported_features = 0;

    char *monres = NULL;

    ogs_assert(sess);
    ogs_assert(data);

    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);
    ogs_assert(smf_ue->supi);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.service.name =
        OpenAPI_service_name_ToString(OpenAPI_service_name_nudm_sdm);
    message.h.api.version = (char *)OGS_SBI_API_V2;
    message.h.resource.component[0] = smf_ue->supi;
    message.h.resource.component[1] =
            (char *)OGS_SBI_RESOURCE_NAME_SDM_SUBSCRIPTIONS;

    memset(&SDMSubscription, 0, sizeof(SDMSubscription));
    memset(&sNSSAI, 0, sizeof(sNSSAI));

    SDMSubscription.nf_instance_id =
        NF_INSTANCE_ID(ogs_sbi_self()->nf_instance);

    server = ogs_sbi_server_first();
    if (!server) {
        ogs_error("No server");
        goto end;
    }

    memset(&header, 0, sizeof(header));
    header.service.name = (char *)OGS_SBI_SERVICE_NAME_NSMF_CALLBACK;
    header.api.version = (char *)OGS_SBI_API_V1;
    header.resource.component[0] =
        (char *)OGS_SBI_RESOURCE_NAME_SDMSUBSCRIPTION_NOTIFY;
    header.resource.component[1] = smf_ue->supi;
    SDMSubscription.callback_reference = ogs_sbi_server_uri(server, &header);
    if (!SDMSubscription.callback_reference) {
        ogs_error("No callback_reference");
        goto end;
    }

    SDMSubscription.monitored_resource_uris = OpenAPI_list_create();

    /* The monitored URI is an absolute-path reference (it begins with a single slash): TS 29.503 V19.7.0 table
     * 6.1.6.2.3-1 asks for "either an absolute URI or an absolute-path reference", and "{supi}/sm-data" is a relative-path
     * reference (IETF RFC 3986 clause 4.2). The same form is used for the monitored URI of the MBS subscription data below. */
    monres = ogs_msprintf("/%s/%s", smf_ue->supi, (char *)data);
    ogs_assert(monres);

    OpenAPI_list_add(SDMSubscription.monitored_resource_uris, monres);
    SDMSubscription.is_implicit_unsubscribe = true;
    SDMSubscription.implicit_unsubscribe = 1;

    OGS_SBI_FEATURES_SET(supported_features,
            OGS_SBI_NUDM_SDM_LIMITED_SUBSCRIPTIONS);
    SDMSubscription.supported_features =
            ogs_uint64_to_string(supported_features);

    SDMSubscription.is_unique_subscription = true;
    SDMSubscription.unique_subscription = 1;

    SDMSubscription.dnn = sess->session.name;
    SDMSubscription.plmn_id = ogs_sbi_build_plmn_id(&sess->serving_plmn_id);

    sNSSAI.sst = sess->s_nssai.sst;
    sNSSAI.sd = ogs_s_nssai_sd_to_string(sess->s_nssai.sd);
    SDMSubscription.single_nssai = &sNSSAI;

    message.SDMSubscription = &SDMSubscription;

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

end:
    if (sNSSAI.sd)
        ogs_free(sNSSAI.sd);
    if (SDMSubscription.plmn_id)
        ogs_sbi_free_plmn_id(SDMSubscription.plmn_id);
    if (SDMSubscription.supported_features)
        ogs_free(SDMSubscription.supported_features);
    if (monres)
        ogs_free(monres);
    OpenAPI_list_free(SDMSubscription.monitored_resource_uris);
    if (SDMSubscription.callback_reference)
        ogs_free(SDMSubscription.callback_reference);
    return request;
}

ogs_sbi_request_t *smf_nudm_sdm_build_subscription_delete(
        smf_sess_t *sess, void *data)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;

    ogs_assert(sess);
    ogs_assert(sess->data_change_subscription.resource_uri);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_DELETE;
    message.h.uri = sess->data_change_subscription.resource_uri;

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

    return request;
}

/*
 * Nudm_SDM_Subscribe of the MBS subscription data of the UE of \p sess.
 *
 * TS 23.247 V18.8.0 clause 7.2.1.2, step 4: "subscribes to be notified when this subscription data is modified using
 * Nudm_SDM_Subscribe (SUPI, MBS subscription data, selected DNN, S-NSSAI of the HPLMN or SNPN, Serving PLMN ID (or PLMN
 * ID and NID))."; the five inputs are the ueId of the URI, monitoredResourceUris, dnn, singleNssai and plmnId.
 *
 * The URI of the monitored resource is an absolute-path reference (TS 29.503 V19.7.0 table 6.1.6.2.3-1: "The URI shall
 * take the form of either an absolute URI or an absolute-path reference"), the resource name is the one of the GET
 * (OGS_SBI_RESOURCE_NAME_5MBS_DATA). The callback URI differs from the one of the sm-data subscription ("it should use
 * distinct callback URIs for each subscription", table 6.1.6.2.21-1).
 *
 * implicitUnsubscribe is true, so the expiry time may be absent. The request claims no optional feature and carries no
 * uniqueSubscription (an IE of the LimitedSubscriptions feature): the sm-data subscription of the UE is the unique one,
 * and the text does not say how a unique subscription of another data type is made.
 */
ogs_sbi_request_t *smf_nudm_sdm_build_mbs_data_subscription(
        smf_sess_t *sess, void *data)
{
    ogs_sbi_message_t message;
    ogs_sbi_header_t header;
    ogs_sbi_request_t *request = NULL;
    ogs_sbi_server_t *server = NULL;
    smf_ue_t *smf_ue;

    OpenAPI_sdm_subscription_t SDMSubscription;
    OpenAPI_snssai_t sNSSAI;

    char *monres = NULL;

    ogs_assert(sess);

    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);
    ogs_assert(smf_ue->supi);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.service.name =
        OpenAPI_service_name_ToString(OpenAPI_service_name_nudm_sdm);
    message.h.api.version = (char *)OGS_SBI_API_V2;
    message.h.resource.component[0] = smf_ue->supi;
    message.h.resource.component[1] =
            (char *)OGS_SBI_RESOURCE_NAME_SDM_SUBSCRIPTIONS;

    memset(&SDMSubscription, 0, sizeof(SDMSubscription));
    memset(&sNSSAI, 0, sizeof(sNSSAI));

    SDMSubscription.nf_instance_id =
        NF_INSTANCE_ID(ogs_sbi_self()->nf_instance);

    server = ogs_sbi_server_first();
    if (!server) {
        ogs_error("No server");
        goto end;
    }

    memset(&header, 0, sizeof(header));
    header.service.name = (char *)OGS_SBI_SERVICE_NAME_NSMF_CALLBACK;
    header.api.version = (char *)OGS_SBI_API_V1;
    header.resource.component[0] =
        (char *)OGS_SBI_RESOURCE_NAME_SDMSUBSCRIPTION_NOTIFY;
    header.resource.component[1] = smf_ue->supi;
    header.resource.component[2] = (char *)OGS_SBI_RESOURCE_NAME_5MBS_DATA;
    SDMSubscription.callback_reference = ogs_sbi_server_uri(server, &header);
    if (!SDMSubscription.callback_reference) {
        ogs_error("No callback_reference");
        goto end;
    }

    SDMSubscription.monitored_resource_uris = OpenAPI_list_create();

    monres = ogs_msprintf("/%s/%s", smf_ue->supi,
            OGS_SBI_RESOURCE_NAME_5MBS_DATA);
    ogs_assert(monres);

    OpenAPI_list_add(SDMSubscription.monitored_resource_uris, monres);
    SDMSubscription.is_implicit_unsubscribe = true;
    SDMSubscription.implicit_unsubscribe = 1;

    SDMSubscription.dnn = sess->session.name;
    SDMSubscription.plmn_id = ogs_sbi_build_plmn_id(&sess->serving_plmn_id);

    sNSSAI.sst = sess->s_nssai.sst;
    sNSSAI.sd = ogs_s_nssai_sd_to_string(sess->s_nssai.sd);
    SDMSubscription.single_nssai = &sNSSAI;

    message.SDMSubscription = &SDMSubscription;

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

end:
    if (sNSSAI.sd)
        ogs_free(sNSSAI.sd);
    if (SDMSubscription.plmn_id)
        ogs_sbi_free_plmn_id(SDMSubscription.plmn_id);
    if (monres)
        ogs_free(monres);
    OpenAPI_list_free(SDMSubscription.monitored_resource_uris);
    if (SDMSubscription.callback_reference)
        ogs_free(SDMSubscription.callback_reference);
    return request;
}

/*
 * Nudm_SDM_Unsubscribe of a subscription made by smf_nudm_sdm_build_mbs_data_subscription().
 *
 * TS 29.503 V19.7.0 clause 5.2.2.4.2: "The NF service consumer sends a DELETE request to the resource identified by the
 * URI previously received during subscription creation."
 */
ogs_sbi_request_t *smf_nudm_sdm_build_mbs_data_unsubscription(
        const char *resource_uri)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;

    ogs_assert(resource_uri);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_DELETE;
    message.h.uri = (char *)resource_uri;

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

    return request;
}
