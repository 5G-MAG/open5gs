/*
 * Copyright (C) 2019-2024 by Sukchan Lee <acetcom@gmail.com>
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

#include "nnssf-build.h"

ogs_sbi_request_t *amf_nnssf_nsselection_build_get(
        amf_sess_t *sess, void *data)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;
    amf_nnssf_nsselection_param_t *param = data;

    amf_ue_t *amf_ue = NULL;

    ogs_assert(param);
    ogs_assert(sess);
    amf_ue = amf_ue_find_by_id(sess->amf_ue_id);
    ogs_assert(amf_ue);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_GET;
    message.h.service.name =
        OpenAPI_service_name_ToString(OpenAPI_service_name_nnssf_nsselection);
    message.h.api.version = (char *)OGS_SBI_API_V2;
    message.h.resource.component[0] =
        (char *)OGS_SBI_RESOURCE_NAME_NETWORK_SLICE_INFORMATION;

    message.param.nf_id = NF_INSTANCE_ID(ogs_sbi_self()->nf_instance);
    if (!message.param.nf_id) {
        ogs_error("No nf-id");
        goto end;
    }
    message.param.nf_type = NF_INSTANCE_TYPE(ogs_sbi_self()->nf_instance);
    if (!message.param.nf_type) {
        ogs_error("No nf-type");
        goto end;
    }

    message.param.slice_info_for_pdu_session_presence =
        param->slice_info_for_pdu_session.presence;

    if (!message.param.slice_info_for_pdu_session_presence) {
        ogs_error("No sliceInfoForPDUSession");
        goto end;
    }

    if (!param->slice_info_for_pdu_session.snssai) {
        ogs_error("No sNssai");
        goto end;
    }

    message.param.snssai_presence = true;
    memcpy(&message.param.s_nssai,
            param->slice_info_for_pdu_session.snssai,
            sizeof(message.param.s_nssai));

    message.param.roaming_indication =
        param->slice_info_for_pdu_session.roaming_indication;

    if (!message.param.roaming_indication) {
        ogs_error("No roamingIndication");
        goto end;
    }

    if (param->slice_info_for_pdu_session.home_snssai) {
        message.param.home_snssai_presence = true;
        if (message.param.home_snssai_presence)
            memcpy(&message.param.home_snssai,
                    param->slice_info_for_pdu_session.home_snssai,
                    sizeof(message.param.home_snssai));
    }

    if (param->home_plmn_id) {
        message.param.home_plmn_id_presence = true;
        memcpy(&message.param.home_plmn_id,
                param->home_plmn_id, sizeof(message.param.home_plmn_id));
    }

    if (param->tai) {
        message.param.tai_presence = true;
        memcpy(&message.param.tai, param->tai, sizeof(message.param.tai));
    }

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

end:

    return request;
}

/* An S-NSSAI as the OpenAPI type of the query */
static OpenAPI_snssai_t *build_snssai(uint8_t sst, ogs_uint24_t sd)
{
    return OpenAPI_snssai_create(sst, ogs_s_nssai_sd_to_string(sd));
}

ogs_sbi_request_t *amf_nnssf_nsselection_build_get_registration(
        amf_ue_t *amf_ue, void *data)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;
    OpenAPI_list_t *subscribed = NULL, *requested = NULL;
    int i;

    (void)data;
    ogs_assert(amf_ue);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_GET;
    message.h.service.name =
        OpenAPI_service_name_ToString(OpenAPI_service_name_nnssf_nsselection);
    message.h.api.version = (char *)OGS_SBI_API_V2;
    message.h.resource.component[0] =
        (char *)OGS_SBI_RESOURCE_NAME_NETWORK_SLICE_INFORMATION;

    message.param.nf_id = NF_INSTANCE_ID(ogs_sbi_self()->nf_instance);
    message.param.nf_type = NF_INSTANCE_TYPE(ogs_sbi_self()->nf_instance);
    if (!message.param.nf_id || !message.param.nf_type) {
        ogs_error("No nf-id or nf-type");
        return NULL;
    }

    /* The subscribed S-NSSAIs with the indication if marked as default, and the Requested NSSAI of the UE.
     * Basis: 3GPP TS 29.531 V19.7.0, clause 5.2.2.2.2. */
    subscribed = OpenAPI_list_create();
    requested = OpenAPI_list_create();
    ogs_assert(subscribed && requested);
    for (i = 0; i < amf_ue->num_of_slice; i++) {
        ogs_slice_data_t *slice = &amf_ue->slice[i];

        OpenAPI_list_add(subscribed, OpenAPI_subscribed_snssai_create(
                    build_snssai(slice->s_nssai.sst, slice->s_nssai.sd),
                    true, slice->default_indicator ? 1 : 0, NULL));
    }
    for (i = 0; i < amf_ue->requested_nssai.num_of_s_nssai; i++)
        OpenAPI_list_add(requested, build_snssai(amf_ue->requested_nssai.s_nssai[i].sst,
                    amf_ue->requested_nssai.s_nssai[i].sd));

    /* Cardinality 1..N: a list without an element is not sent */
    if (!requested->count) {
        OpenAPI_list_free(requested);
        requested = NULL;
    }
    if (!subscribed->count) {
        OpenAPI_list_free(subscribed);
        subscribed = NULL;
    }
    message.param.slice_info_for_registration = OpenAPI_slice_info_for_registration_create(
            subscribed, NULL, NULL, NULL, requested, false, 0, NULL, false, 0, false, 0, false, 0, false, 0);
    ogs_assert(message.param.slice_info_for_registration);

    message.param.tai_presence = true;
    memcpy(&message.param.tai, &amf_ue->nr_tai, sizeof(message.param.tai));

    /* The PLMN ID of the SUPI of a roamer.
     * Basis: 3GPP TS 29.531 V19.7.0, clause 5.2.2.2.2. */
    if (ogs_sbi_plmn_id_in_vplmn(&amf_ue->home_plmn_id) == true) {
        message.param.home_plmn_id_presence = true;
        memcpy(&message.param.home_plmn_id, &amf_ue->home_plmn_id, sizeof(message.param.home_plmn_id));
    }

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

    /* The builder keeps its own query value (the message was not parsed, so it owns nothing of it) */
    OpenAPI_slice_info_for_registration_free(message.param.slice_info_for_registration);

    return request;
}
