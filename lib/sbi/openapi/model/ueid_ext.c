
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "ueid_ext.h"

OpenAPI_ueid_ext_t *OpenAPI_ueid_ext_create(
    char *supi,
    char *gpsi,
    char *ue_pos_cap,
    OpenAPI_list_t *ue_up_pos_cap
)
{
    OpenAPI_ueid_ext_t *ueid_ext_local_var = ogs_malloc(sizeof(OpenAPI_ueid_ext_t));
    ogs_assert(ueid_ext_local_var);

    ueid_ext_local_var->supi = supi;
    ueid_ext_local_var->gpsi = gpsi;
    ueid_ext_local_var->ue_pos_cap = ue_pos_cap;
    ueid_ext_local_var->ue_up_pos_cap = ue_up_pos_cap;

    return ueid_ext_local_var;
}

void OpenAPI_ueid_ext_free(OpenAPI_ueid_ext_t *ueid_ext)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == ueid_ext) {
        return;
    }
    if (ueid_ext->supi) {
        ogs_free(ueid_ext->supi);
        ueid_ext->supi = NULL;
    }
    if (ueid_ext->gpsi) {
        ogs_free(ueid_ext->gpsi);
        ueid_ext->gpsi = NULL;
    }
    if (ueid_ext->ue_pos_cap) {
        ogs_free(ueid_ext->ue_pos_cap);
        ueid_ext->ue_pos_cap = NULL;
    }
    if (ueid_ext->ue_up_pos_cap) {
        OpenAPI_list_free(ueid_ext->ue_up_pos_cap);
        ueid_ext->ue_up_pos_cap = NULL;
    }
    ogs_free(ueid_ext);
}

cJSON *OpenAPI_ueid_ext_convertToJSON(OpenAPI_ueid_ext_t *ueid_ext)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (ueid_ext == NULL) {
        ogs_error("OpenAPI_ueid_ext_convertToJSON() failed [UEIdExt]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (ueid_ext->supi) {
    if (cJSON_AddStringToObject(item, "supi", ueid_ext->supi) == NULL) {
        ogs_error("OpenAPI_ueid_ext_convertToJSON() failed [supi]");
        goto end;
    }
    }

    if (ueid_ext->gpsi) {
    if (cJSON_AddStringToObject(item, "gpsi", ueid_ext->gpsi) == NULL) {
        ogs_error("OpenAPI_ueid_ext_convertToJSON() failed [gpsi]");
        goto end;
    }
    }

    if (ueid_ext->ue_pos_cap) {
    if (cJSON_AddStringToObject(item, "uePosCap", ueid_ext->ue_pos_cap) == NULL) {
        ogs_error("OpenAPI_ueid_ext_convertToJSON() failed [ue_pos_cap]");
        goto end;
    }
    }

    if (ueid_ext->ue_up_pos_cap != OpenAPI_ue_up_positioning_capabilities_NULL) {
    cJSON *ue_up_pos_capList = cJSON_AddArrayToObject(item, "ueUpPosCap");
    if (ue_up_pos_capList == NULL) {
        ogs_error("OpenAPI_ueid_ext_convertToJSON() failed [ue_up_pos_cap]");
        goto end;
    }
    OpenAPI_list_for_each(ueid_ext->ue_up_pos_cap, node) {
        if (cJSON_AddStringToObject(ue_up_pos_capList, "", OpenAPI_ue_up_positioning_capabilities_ToString((intptr_t)node->data)) == NULL) {
            ogs_error("OpenAPI_ueid_ext_convertToJSON() failed [ue_up_pos_cap]");
            goto end;
        }
    }
    }

end:
    return item;
}

OpenAPI_ueid_ext_t *OpenAPI_ueid_ext_parseFromJSON(cJSON *ueid_extJSON)
{
    OpenAPI_ueid_ext_t *ueid_ext_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *supi = NULL;
    cJSON *gpsi = NULL;
    cJSON *ue_pos_cap = NULL;
    cJSON *ue_up_pos_cap = NULL;
    OpenAPI_list_t *ue_up_pos_capList = NULL;
    supi = cJSON_GetObjectItemCaseSensitive(ueid_extJSON, "supi");
    if (supi) {
    if (!cJSON_IsString(supi) && !cJSON_IsNull(supi)) {
        ogs_error("OpenAPI_ueid_ext_parseFromJSON() failed [supi]");
        goto end;
    }
    }

    gpsi = cJSON_GetObjectItemCaseSensitive(ueid_extJSON, "gpsi");
    if (gpsi) {
    if (!cJSON_IsString(gpsi) && !cJSON_IsNull(gpsi)) {
        ogs_error("OpenAPI_ueid_ext_parseFromJSON() failed [gpsi]");
        goto end;
    }
    }

    ue_pos_cap = cJSON_GetObjectItemCaseSensitive(ueid_extJSON, "uePosCap");
    if (ue_pos_cap) {
    if (!cJSON_IsString(ue_pos_cap) && !cJSON_IsNull(ue_pos_cap)) {
        ogs_error("OpenAPI_ueid_ext_parseFromJSON() failed [ue_pos_cap]");
        goto end;
    }
    }

    ue_up_pos_cap = cJSON_GetObjectItemCaseSensitive(ueid_extJSON, "ueUpPosCap");
    if (ue_up_pos_cap) {
        cJSON *ue_up_pos_cap_local = NULL;
        if (!cJSON_IsArray(ue_up_pos_cap)) {
            ogs_error("OpenAPI_ueid_ext_parseFromJSON() failed [ue_up_pos_cap]");
            goto end;
        }

        ue_up_pos_capList = OpenAPI_list_create();

        cJSON_ArrayForEach(ue_up_pos_cap_local, ue_up_pos_cap) {
            OpenAPI_ue_up_positioning_capabilities_e localEnum = OpenAPI_ue_up_positioning_capabilities_NULL;
            if (!cJSON_IsString(ue_up_pos_cap_local)) {
                ogs_error("OpenAPI_ueid_ext_parseFromJSON() failed [ue_up_pos_cap]");
                goto end;
            }
            localEnum = OpenAPI_ue_up_positioning_capabilities_FromString(ue_up_pos_cap_local->valuestring);
            if (!localEnum) {
                ogs_info("Enum value \"%s\" for field \"ue_up_pos_cap\" is not supported. Ignoring it ...",
                         ue_up_pos_cap_local->valuestring);
            } else {
                OpenAPI_list_add(ue_up_pos_capList, (void *)localEnum);
            }
        }
        if (ue_up_pos_capList->count == 0) {
            ogs_error("OpenAPI_ueid_ext_parseFromJSON() failed: Expected ue_up_pos_capList to not be empty (after ignoring unsupported enum values).");
            goto end;
        }
    }

    ueid_ext_local_var = OpenAPI_ueid_ext_create (
        supi && !cJSON_IsNull(supi) ? ogs_strdup(supi->valuestring) : NULL,
        gpsi && !cJSON_IsNull(gpsi) ? ogs_strdup(gpsi->valuestring) : NULL,
        ue_pos_cap && !cJSON_IsNull(ue_pos_cap) ? ogs_strdup(ue_pos_cap->valuestring) : NULL,
        ue_up_pos_cap ? ue_up_pos_capList : NULL
    );

    return ueid_ext_local_var;
end:
    if (ue_up_pos_capList) {
        OpenAPI_list_free(ue_up_pos_capList);
        ue_up_pos_capList = NULL;
    }
    return NULL;
}

OpenAPI_ueid_ext_t *OpenAPI_ueid_ext_copy(OpenAPI_ueid_ext_t *dst, OpenAPI_ueid_ext_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_ueid_ext_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_ueid_ext_convertToJSON() failed");
        return NULL;
    }

    content = cJSON_Print(item);
    cJSON_Delete(item);

    if (!content) {
        ogs_error("cJSON_Print() failed");
        return NULL;
    }

    item = cJSON_Parse(content);
    ogs_free(content);
    if (!item) {
        ogs_error("cJSON_Parse() failed");
        return NULL;
    }

    OpenAPI_ueid_ext_free(dst);
    dst = OpenAPI_ueid_ext_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

