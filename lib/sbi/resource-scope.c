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

#define MAX_NUM_OF_CONSUMER 3

/*
 * The security of the OpenAPI of TS 29.532 V19.3.0, TS 29.503 V19.7.0, TS 29.505 V19.6.0 and TS 29.519 V19.9.0. The first one that has the
 * component of the path and the method, if it has one, is the one of the request.
 * [Implementation-defined] Jaime (UPV): the consumers of each one are those of the tables of the service operations.
 */
static const struct {
    OpenAPI_service_name_e service;
    const char *component;
    const char *method;
    const char *scopes;
    OpenAPI_nf_type_e consumers[MAX_NUM_OF_CONSUMER];
} list[] = {
    { OpenAPI_service_name_nmbsmf_mbssession, "contexts", NULL, "nmbsmf-mbssession:mbs-contexts",
        { OpenAPI_nf_type_SMF, OpenAPI_nf_type_AMF } },
    { OpenAPI_service_name_nmbsmf_mbssession, "mbs-sessions", NULL, "nmbsmf-mbssession:mbs-sessions",
        { OpenAPI_nf_type_NEF, OpenAPI_nf_type_MBSF, OpenAPI_nf_type_AF } },
    { OpenAPI_service_name_nudm_sdm, "5mbs-data", OGS_SBI_HTTP_METHOD_GET, "nudm-sdm:5mbs-data:read", { OpenAPI_nf_type_SMF } },
    { OpenAPI_service_name_nudr_dr, "5mbs-data", NULL, "nudr-dr:subscription-data", { OpenAPI_nf_type_UDM } },
    { OpenAPI_service_name_nudr_dr, "mbs-group-membership", NULL, "nudr-dr:subscription-data", { OpenAPI_nf_type_UDM } },
    { OpenAPI_service_name_nudr_dr, "mbs-session-pol-data", OGS_SBI_HTTP_METHOD_GET,
        "nudr-dr:policy-data nudr-dr:policy-data:mbs-session-pol-data:read", { OpenAPI_nf_type_PCF } },
};

static bool has_component(const char *path, const char *component);

const char *ogs_sbi_resource_scope(const char *method, const char *uri)
{
    OpenAPI_service_name_e service = ogs_sbi_service_from_uri(uri, NULL);
    int i;

    ogs_assert(method);
    for (i = 0; service && i < OGS_ARRAY_SIZE(list); i++)
        if (list[i].service == service && (!list[i].method || !strcmp(list[i].method, method)) && has_component(uri, list[i].component))
            return list[i].scopes;
    return NULL;
}

static bool has_component(const char *path, const char *component)
{
    size_t len = strlen(component), end = strcspn(path, "?#"), n;
    const char *item = path;

    for (; item < path + end; item += n + (item[n] == '/')) {
        n = strcspn(item, "/?#");
        if (n == len && !strncmp(item, component, n))
            return true;
    }
    return false;
}

bool ogs_sbi_resource_scope_is_granted(const char *granted, const char *needed)
{
    char *copy = ogs_strdup(needed), *item = NULL, *saveptr = NULL;
    bool rc = true;

    ogs_assert(copy);
    for (item = ogs_strtok_r(copy, " ", &saveptr); item; item = ogs_strtok_r(NULL, " ", &saveptr))
        rc = rc && ogs_sbi_oauth2_has_scope(granted, item);
    ogs_free(copy);
    return rc;
}

/* === NFProfile === */

static void set_allowed(cJSON *nf_service);
static void add_scopes(cJSON *map, OpenAPI_nf_type_e consumer, const char *scopes);

/*
 * TS 29.510 V19.8.0 table 6.1.6.2.3-1: “this IE should be present if the NF service instance supports and is configured to use resource/operation
 * specific scope(s) for at least one NF type of NF service consumer.”
 */
void ogs_sbi_resource_scope_set_allowed(cJSON *nf_profile)
{
    cJSON *nf_service = NULL;

    cJSON_ArrayForEach(nf_service, ogs_sbi_json_get(nf_profile, "nfServices"))
        set_allowed(nf_service);
    cJSON_ArrayForEach(nf_service, ogs_sbi_json_get(nf_profile, "nfServiceList"))
        set_allowed(nf_service);
}

static void set_allowed(cJSON *nf_service)
{
    const char *name = ogs_sbi_json_get_string(nf_service, "serviceName");
    cJSON *map = cJSON_CreateObject();
    int i, j;

    ogs_assert(map);
    for (i = 0; name && i < OGS_ARRAY_SIZE(list); i++)
        if (!strcmp(name, OpenAPI_service_name_ToString(list[i].service)))
            for (j = 0; j < MAX_NUM_OF_CONSUMER && list[i].consumers[j]; j++)
                add_scopes(map, list[i].consumers[j], list[i].scopes);
    if (map->child)
        ogs_sbi_json_set(nf_service, "allowedOperationsPerNfType", map);
    else
        cJSON_Delete(map);
}

static void add_scopes(cJSON *map, OpenAPI_nf_type_e consumer, const char *scopes)
{
    const char *key = OpenAPI_nf_type_ToString(consumer);
    cJSON *array = ogs_sbi_json_get(map, key);
    char *copy = ogs_strdup(scopes), *item = NULL, *saveptr = NULL;

    ogs_assert(copy);
    if (!array)
        array = cJSON_AddArrayToObject(map, key);
    for (item = ogs_strtok_r(copy, " ", &saveptr); item; item = ogs_strtok_r(NULL, " ", &saveptr)) {
        const cJSON *old = NULL;

        cJSON_ArrayForEach(old, array)
            if (!strcmp(old->valuestring, item))
                break;
        if (!old)
            cJSON_AddItemToArray(array, cJSON_CreateString(item));
    }
    ogs_free(copy);
}
