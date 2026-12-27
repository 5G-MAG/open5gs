/*
 * 5G-MAG Reference Tools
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

#include "ogs-sbi.h"

ogs_sbi_nf_instance_t *ogs_sbi_collocated_nf_add(OpenAPI_nf_type_e nf_type)
{
    ogs_sbi_nf_instance_t *self = ogs_sbi_self()->nf_instance, *nf_instance = NULL;
    ogs_uuid_t uuid;
    char id[OGS_UUID_FORMATTED_LENGTH + 1];

    ogs_assert(self);
    ogs_assert(self->id);
    ogs_assert(!ogs_sbi_self()->collocated_instance);

    nf_instance = ogs_sbi_nf_instance_add();
    ogs_assert(nf_instance);
    ogs_uuid_get(&uuid);
    ogs_uuid_format(id, &uuid);
    if (ogs_sbi_identity_of_collocated())
        ogs_cpystrn(id, ogs_sbi_identity_of_collocated(), sizeof(id));
    ogs_sbi_nf_instance_set_id(nf_instance, id);
    ogs_sbi_nf_instance_set_type(nf_instance, nf_type);
    ogs_sbi_nf_instance_build_default(nf_instance);

    /* TS 29.510 V19.8.0 clause 6.1.6.2.99, collocatedNfInstances: each one names the other */
    ogs_list_add(&self->collocated_nf_list,
            ogs_collocated_nf_instance_create(nf_instance->id, ogs_collocated_nf_type_from_nf_type(nf_type)));
    if (ogs_collocated_nf_type_from_nf_type(self->nf_type))
        ogs_list_add(&nf_instance->collocated_nf_list, ogs_collocated_nf_instance_create(
                self->id, ogs_collocated_nf_type_from_nf_type(self->nf_type)));

    ogs_sbi_self()->collocated_instance = nf_instance;
    return nf_instance;
}

static void send_to_nrf(ogs_sbi_request_t *request);
static ogs_sbi_request_t *build_patch(OpenAPI_list_t *patch_items);

void ogs_sbi_collocated_nf_register(void)
{
    ogs_sbi_nf_instance_t *nf_instance = ogs_sbi_self()->collocated_instance;

    if (!nf_instance)
        return;

    ogs_sbi_self()->collocated_registered = false;
    send_to_nrf(ogs_nnrf_nfm_build_register_of(nf_instance));
}

void ogs_sbi_collocated_nf_heartbeat(void)
{
    ogs_sbi_nf_instance_t *nf_instance = ogs_sbi_self()->collocated_instance;

    if (!nf_instance)
        return;

    if (!ogs_sbi_self()->collocated_registered) {
        ogs_warn("[%s] Retry registration with NRF", nf_instance->id);
        ogs_sbi_collocated_nf_register();
        return;
    }
    send_to_nrf(ogs_nnrf_nfm_build_update_of(nf_instance));
}

void ogs_sbi_collocated_nf_de_register(void)
{
    if (ogs_sbi_self()->collocated_instance && ogs_sbi_self()->collocated_registered)
        send_to_nrf(ogs_nnrf_nfm_build_de_register_of(ogs_sbi_self()->collocated_instance));
    ogs_sbi_self()->collocated_registered = false;
}

void ogs_sbi_collocated_nf_patch(OpenAPI_patch_operation_e op, const char *path, cJSON *value)
{
    OpenAPI_patch_item_t item;
    OpenAPI_list_t *items = NULL;

    ogs_assert(path);

    /* The registration takes the whole NFProfile */
    if (!ogs_sbi_self()->collocated_instance || !ogs_sbi_self()->collocated_registered) {
        if (value)
            cJSON_Delete(value);
        return;
    }

    memset(&item, 0, sizeof(item));
    item.op = op;
    item.path = (char *)path;
    if (value) {
        item.value = OpenAPI_any_type_parseFromJSON(value);
        ogs_assert(item.value);
    }
    items = OpenAPI_list_create();
    ogs_assert(items);
    OpenAPI_list_add(items, &item);
    send_to_nrf(build_patch(items));
    OpenAPI_list_free(items);
    if (item.value)
        OpenAPI_any_type_free(item.value);
    if (value)
        cJSON_Delete(value);
}

static ogs_sbi_request_t *build_patch(OpenAPI_list_t *patch_items)
{
    ogs_sbi_message_t message;

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_PATCH;
    message.h.service.name = OpenAPI_service_name_ToString(OpenAPI_service_name_nnrf_nfm);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_NF_INSTANCES;
    message.h.resource.component[1] = ogs_sbi_self()->collocated_instance->id;
    message.http.content_type = (char *)OGS_SBI_CONTENT_PATCH_TYPE;
    message.PatchItemList = patch_items;

    return ogs_sbi_build_request(&message);
}

static void send_to_nrf(ogs_sbi_request_t *request)
{
    if (!request) {
        ogs_error("No Request");
        return;
    }
    ogs_expect(true == ogs_sbi_send_request_to_nrf(OpenAPI_service_name_nnrf_nfm, NULL,
                ogs_sbi_client_handler, request, ogs_sbi_self()->nrf_instance));
    ogs_sbi_request_free(request);
}

bool ogs_sbi_collocated_nf_handle_response(ogs_sbi_message_t *message)
{
    ogs_sbi_nf_instance_t *nf_instance = ogs_sbi_self()->collocated_instance;

    ogs_assert(message);

    if (!nf_instance || !message->h.resource.component[1] ||
            strcmp(message->h.resource.component[1], nf_instance->id) != 0)
        return false;

    SWITCH(message->h.method)
    CASE(OGS_SBI_HTTP_METHOD_PUT)
        if (message->res_status == OGS_SBI_HTTP_STATUS_OK || message->res_status == OGS_SBI_HTTP_STATUS_CREATED) {
            ogs_sbi_self()->collocated_registered = true;
            ogs_info("[%s] NF registered [type:%s]", nf_instance->id, OpenAPI_nf_type_ToString(nf_instance->nf_type));
        } else
            ogs_error("[%s] HTTP Response Status Code [%d]", nf_instance->id, message->res_status);
        break;
    CASE(OGS_SBI_HTTP_METHOD_PATCH)
        /* The NRF does not have it, or not with the same NFProfile: it is registered again as a whole */
        if (message->res_status != OGS_SBI_HTTP_STATUS_NO_CONTENT && message->res_status != OGS_SBI_HTTP_STATUS_OK) {
            ogs_warn("[%s] HTTP response error [%d]", nf_instance->id, message->res_status);
            if (ogs_sbi_self()->collocated_registered)
                ogs_sbi_collocated_nf_register();
        }
        break;
    DEFAULT
    END

    return true;
}
