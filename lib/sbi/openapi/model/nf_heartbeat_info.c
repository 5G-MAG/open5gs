
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "nf_heartbeat_info.h"

OpenAPI_nf_heartbeat_info_t *OpenAPI_nf_heartbeat_info_create(
    bool is_num_of_retrans,
    int num_of_retrans,
    bool is_hb_intvl,
    int hb_intvl
)
{
    OpenAPI_nf_heartbeat_info_t *nf_heartbeat_info_local_var = ogs_malloc(sizeof(OpenAPI_nf_heartbeat_info_t));
    ogs_assert(nf_heartbeat_info_local_var);

    nf_heartbeat_info_local_var->is_num_of_retrans = is_num_of_retrans;
    nf_heartbeat_info_local_var->num_of_retrans = num_of_retrans;
    nf_heartbeat_info_local_var->is_hb_intvl = is_hb_intvl;
    nf_heartbeat_info_local_var->hb_intvl = hb_intvl;

    return nf_heartbeat_info_local_var;
}

void OpenAPI_nf_heartbeat_info_free(OpenAPI_nf_heartbeat_info_t *nf_heartbeat_info)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == nf_heartbeat_info) {
        return;
    }
    ogs_free(nf_heartbeat_info);
}

cJSON *OpenAPI_nf_heartbeat_info_convertToJSON(OpenAPI_nf_heartbeat_info_t *nf_heartbeat_info)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (nf_heartbeat_info == NULL) {
        ogs_error("OpenAPI_nf_heartbeat_info_convertToJSON() failed [NfHeartbeatInfo]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (nf_heartbeat_info->is_num_of_retrans) {
    if (cJSON_AddNumberToObject(item, "numOfRetrans", nf_heartbeat_info->num_of_retrans) == NULL) {
        ogs_error("OpenAPI_nf_heartbeat_info_convertToJSON() failed [num_of_retrans]");
        goto end;
    }
    }

    if (nf_heartbeat_info->is_hb_intvl) {
    if (cJSON_AddNumberToObject(item, "hbIntvl", nf_heartbeat_info->hb_intvl) == NULL) {
        ogs_error("OpenAPI_nf_heartbeat_info_convertToJSON() failed [hb_intvl]");
        goto end;
    }
    }

end:
    return item;
}

OpenAPI_nf_heartbeat_info_t *OpenAPI_nf_heartbeat_info_parseFromJSON(cJSON *nf_heartbeat_infoJSON)
{
    OpenAPI_nf_heartbeat_info_t *nf_heartbeat_info_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *num_of_retrans = NULL;
    cJSON *hb_intvl = NULL;
    num_of_retrans = cJSON_GetObjectItemCaseSensitive(nf_heartbeat_infoJSON, "numOfRetrans");
    if (num_of_retrans) {
    if (!cJSON_IsNumber(num_of_retrans)) {
        ogs_error("OpenAPI_nf_heartbeat_info_parseFromJSON() failed [num_of_retrans]");
        goto end;
    }
    }

    hb_intvl = cJSON_GetObjectItemCaseSensitive(nf_heartbeat_infoJSON, "hbIntvl");
    if (hb_intvl) {
    if (!cJSON_IsNumber(hb_intvl)) {
        ogs_error("OpenAPI_nf_heartbeat_info_parseFromJSON() failed [hb_intvl]");
        goto end;
    }
    }

    nf_heartbeat_info_local_var = OpenAPI_nf_heartbeat_info_create (
        num_of_retrans ? true : false,
        num_of_retrans ? num_of_retrans->valuedouble : 0,
        hb_intvl ? true : false,
        hb_intvl ? hb_intvl->valuedouble : 0
    );

    return nf_heartbeat_info_local_var;
end:
    return NULL;
}

OpenAPI_nf_heartbeat_info_t *OpenAPI_nf_heartbeat_info_copy(OpenAPI_nf_heartbeat_info_t *dst, OpenAPI_nf_heartbeat_info_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_nf_heartbeat_info_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_nf_heartbeat_info_convertToJSON() failed");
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

    OpenAPI_nf_heartbeat_info_free(dst);
    dst = OpenAPI_nf_heartbeat_info_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

