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

#include "nudr-build.h"

ogs_sbi_request_t *pcf_nudr_dr_build_query_am_data(
        pcf_ue_am_t *pcf_ue_am, void *data)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;

    ogs_assert(pcf_ue_am);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_GET;
    message.h.service.name =
        OpenAPI_service_name_ToString(OpenAPI_service_name_nudr_dr);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_POLICY_DATA;
    message.h.resource.component[1] = (char *)OGS_SBI_RESOURCE_NAME_UES;
    message.h.resource.component[2] = pcf_ue_am->supi;
    message.h.resource.component[3] = (char *)OGS_SBI_RESOURCE_NAME_AM_DATA;

    request = ogs_sbi_build_request(&message);
    ogs_assert(request);

    return request;
}

ogs_sbi_request_t *pcf_nudr_dr_build_query_sm_data(
        pcf_sess_t *sess, void *data)
{
    pcf_ue_sm_t *pcf_ue_sm = NULL;

    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;

    ogs_assert(sess);
    pcf_ue_sm = pcf_ue_sm_find_by_id(sess->pcf_ue_sm_id);
    ogs_assert(pcf_ue_sm);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_GET;
    message.h.service.name =
        OpenAPI_service_name_ToString(OpenAPI_service_name_nudr_dr);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_POLICY_DATA;
    message.h.resource.component[1] = (char *)OGS_SBI_RESOURCE_NAME_UES;
    message.h.resource.component[2] = pcf_ue_sm->supi;
    message.h.resource.component[3] = (char *)OGS_SBI_RESOURCE_NAME_SM_DATA;

    message.param.snssai_presence = true;
    memcpy(&message.param.s_nssai, &sess->s_nssai,
            sizeof(message.param.s_nssai));

    if (sess->dnn)
        message.param.dnn = sess->dnn;

    request = ogs_sbi_build_request(&message);
    ogs_assert(request);

    return request;
}

/*
 * The Multicast Access Control information of a PDU session is what the UDR holds for its SUPI and for its Internal Group Ids: the
 * query of the IPTV Configurations names the SUPIs or the Internal Group Ids.
 * Basis: 3GPP TS 29.512 V19.7.0, clause C.3.6.1.
 */
ogs_sbi_request_t *pcf_nudr_dr_build_query_iptv_config(
        pcf_sess_t *sess, void *data)
{
    pcf_ue_sm_t *pcf_ue_sm = NULL;
    pcf_iptv_query_e query = (pcf_iptv_query_e)(intptr_t)data;

    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;

    ogs_assert(sess);
    pcf_ue_sm = pcf_ue_sm_find_by_id(sess->pcf_ue_sm_id);
    ogs_assert(pcf_ue_sm);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_GET;
    message.h.service.name =
        OpenAPI_service_name_ToString(OpenAPI_service_name_nudr_dr);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_APPLICATION_DATA;
    message.h.resource.component[1] = (char *)OGS_SBI_RESOURCE_NAME_IPTV_CONFIG_DATA;

    if (query == PCF_IPTV_QUERY_GROUPS) {
        ogs_assert(sess->iptv.inter_grp_ids);
        message.param.inter_group_ids = sess->iptv.inter_grp_ids;
    } else {
        message.param.supis = pcf_ue_sm->supi;
    }

    request = ogs_sbi_build_request(&message);
    ogs_assert(request);

    return request;
}
