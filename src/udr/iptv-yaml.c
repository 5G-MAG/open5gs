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

#include "context.h"
#include "iptv-yaml.h"
#include "iptv-config.h"

/* The current element of \p parent as JSON; the one number of the data types is the sst of an S-NSSAI */
cJSON *udr_yaml_to_json(ogs_yaml_iter_t *parent, const char *key)
{
    ogs_yaml_iter_t child;
    cJSON *json = NULL;

    ogs_yaml_iter_recurse(parent, &child);
    switch (ogs_yaml_iter_type(&child)) {
    case YAML_MAPPING_NODE:
        json = cJSON_CreateObject();
        while (json && ogs_yaml_iter_next(&child)) {
            const char *name = ogs_yaml_iter_key(&child);
            cJSON *item = udr_yaml_to_json(&child, name);

            if (!item) {
                cJSON_Delete(json);
                return NULL;
            }
            cJSON_AddItemToObject(json, name, item);
        }
        return json;
    case YAML_SEQUENCE_NODE:
        json = cJSON_CreateArray();
        while (json && ogs_yaml_iter_next(&child)) {
            cJSON *item = udr_yaml_to_json(&child, NULL);

            if (!item) {
                cJSON_Delete(json);
                return NULL;
            }
            cJSON_AddItemToArray(json, item);
        }
        return json;
    case YAML_SCALAR_NODE: {
        const char *value = ogs_yaml_iter_value(parent);

        if (!value)
            return NULL;
        if (key && !strcmp(key, "sst"))
            return cJSON_CreateNumber(atoi(value));
        return cJSON_CreateString(value);
    }
    default:
        return NULL;
    }
}

/* A channel has an access right status of the data type and at least one multicast address.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 5.9.2.3.3. */
static bool channels_ok(const OpenAPI_iptv_config_data_t *data)
{
    OpenAPI_lnode_t *node;

    OpenAPI_list_for_each(data->multi_acc_ctrls, node) {
        OpenAPI_map_t *map = node->data;
        OpenAPI_multicast_access_control_t *control = map ? map->value : NULL;

        if (!control || control->acc_status == OpenAPI_access_right_status_NULL ||
                (!control->multicast_v4_addr && !control->multicast_v6_addr))
            return false;
    }
    return true;
}

/*
 * udr.iptvConfigData: a list of the IPTV configurations; each entry has the configurationId of the resource and the
 * attributes of the IptvConfigData: supi or interGroupId, afAppId, dnn, snssai (sst, sd) and multiAccCtrls, a mapping of
 * channels, each with multicastV4Addr or multicastV6Addr, srcIpv4Addr or srcIpv6Addr and accStatus (FULLY_ALLOWED,
 * PREVIEW_ALLOWED or NO_ALLOWED). The UDR takes each as the PUT of the Individual IPTV Configuration, which refuses what
 * the data type does not allow.
 */
int udr_iptv_config_parse_config(ogs_yaml_iter_t *parent)
{
    ogs_yaml_iter_t list_iter;

    ogs_yaml_iter_recurse(parent, &list_iter);
    while (ogs_yaml_iter_next(&list_iter)) {
        cJSON *json = udr_yaml_to_json(&list_iter, NULL), *id_item;
        OpenAPI_iptv_config_data_t *data;
        udr_iptv_answer_t answer;
        char *id;

        id_item = json ? cJSON_GetObjectItem(json, "configurationId") : NULL;
        if (!cJSON_IsString(id_item) || !id_item->valuestring[0]) {
            ogs_error("an `udr.iptvConfigData` entry has no `configurationId`");
            if (json) cJSON_Delete(json);
            return OGS_ERROR;
        }
        id = ogs_strdup(id_item->valuestring);
        ogs_assert(id);
        cJSON_DeleteItemFromObject(json, "configurationId");
        data = OpenAPI_iptv_config_data_parseFromJSON(json);
        cJSON_Delete(json);
        if (!data || !channels_ok(data)) {
            ogs_error("an `udr.iptvConfigData` entry [%s] is not an IptvConfigData: each channel of `multiAccCtrls` has "
                    "`accStatus` (FULLY_ALLOWED, PREVIEW_ALLOWED or NO_ALLOWED) and `multicastV4Addr` or `multicastV6Addr`", id);
            if (data) OpenAPI_iptv_config_data_free(data);
            ogs_free(id);
            return OGS_ERROR;
        }

        memset(&answer, 0, sizeof(answer));
        udr_iptv_config_put(id, data, &answer);
        OpenAPI_iptv_config_data_free(data);
        if (answer.status != OGS_SBI_HTTP_STATUS_CREATED) {
            if (answer.status == OGS_SBI_HTTP_STATUS_OK)
                ogs_error("an `udr.iptvConfigData` entry [%s] has the `configurationId` of an earlier entry", id);
            else
                ogs_error("an `udr.iptvConfigData` entry [%s] is refused: %s%s%s", id, answer.title ? answer.title : "",
                        answer.cause ? ": " : "", answer.cause ? answer.cause : "");
            udr_iptv_answer_clear(&answer);
            ogs_free(id);
            return OGS_ERROR;
        }
        udr_iptv_answer_clear(&answer);
        ogs_free(id);
    }
    return OGS_OK;
}
