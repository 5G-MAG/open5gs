
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "supported_snssai.h"

OpenAPI_supported_snssai_t *OpenAPI_supported_snssai_create(
    OpenAPI_ext_snssai_t *s_nssai,
    bool is_restriction_ind,
    int restriction_ind
)
{
    OpenAPI_supported_snssai_t *supported_snssai_local_var = ogs_malloc(sizeof(OpenAPI_supported_snssai_t));
    ogs_assert(supported_snssai_local_var);

    supported_snssai_local_var->s_nssai = s_nssai;
    supported_snssai_local_var->is_restriction_ind = is_restriction_ind;
    supported_snssai_local_var->restriction_ind = restriction_ind;

    return supported_snssai_local_var;
}

void OpenAPI_supported_snssai_free(OpenAPI_supported_snssai_t *supported_snssai)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == supported_snssai) {
        return;
    }
    if (supported_snssai->s_nssai) {
        OpenAPI_ext_snssai_free(supported_snssai->s_nssai);
        supported_snssai->s_nssai = NULL;
    }
    ogs_free(supported_snssai);
}

cJSON *OpenAPI_supported_snssai_convertToJSON(OpenAPI_supported_snssai_t *supported_snssai)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (supported_snssai == NULL) {
        ogs_error("OpenAPI_supported_snssai_convertToJSON() failed [SupportedSnssai]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (!supported_snssai->s_nssai) {
        ogs_error("OpenAPI_supported_snssai_convertToJSON() failed [s_nssai]");
        return NULL;
    }
    cJSON *s_nssai_local_JSON = OpenAPI_ext_snssai_convertToJSON(supported_snssai->s_nssai);
    if (s_nssai_local_JSON == NULL) {
        ogs_error("OpenAPI_supported_snssai_convertToJSON() failed [s_nssai]");
        goto end;
    }
    cJSON_AddItemToObject(item, "sNssai", s_nssai_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_supported_snssai_convertToJSON() failed [s_nssai]");
        goto end;
    }

    if (supported_snssai->is_restriction_ind) {
    if (cJSON_AddBoolToObject(item, "restrictionInd", supported_snssai->restriction_ind) == NULL) {
        ogs_error("OpenAPI_supported_snssai_convertToJSON() failed [restriction_ind]");
        goto end;
    }
    }

end:
    return item;
}

OpenAPI_supported_snssai_t *OpenAPI_supported_snssai_parseFromJSON(cJSON *supported_snssaiJSON)
{
    OpenAPI_supported_snssai_t *supported_snssai_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *s_nssai = NULL;
    OpenAPI_ext_snssai_t *s_nssai_local_nonprim = NULL;
    cJSON *restriction_ind = NULL;
    s_nssai = cJSON_GetObjectItemCaseSensitive(supported_snssaiJSON, "sNssai");
    if (!s_nssai) {
        ogs_error("OpenAPI_supported_snssai_parseFromJSON() failed [s_nssai]");
        goto end;
    }
    s_nssai_local_nonprim = OpenAPI_ext_snssai_parseFromJSON(s_nssai);
    if (!s_nssai_local_nonprim) {
        ogs_error("OpenAPI_ext_snssai_parseFromJSON failed [s_nssai]");
        goto end;
    }

    restriction_ind = cJSON_GetObjectItemCaseSensitive(supported_snssaiJSON, "restrictionInd");
    if (restriction_ind) {
    if (!cJSON_IsBool(restriction_ind)) {
        ogs_error("OpenAPI_supported_snssai_parseFromJSON() failed [restriction_ind]");
        goto end;
    }
    }

    supported_snssai_local_var = OpenAPI_supported_snssai_create (
        s_nssai_local_nonprim,
        restriction_ind ? true : false,
        restriction_ind ? restriction_ind->valueint : 0
    );

    return supported_snssai_local_var;
end:
    if (s_nssai_local_nonprim) {
        OpenAPI_ext_snssai_free(s_nssai_local_nonprim);
        s_nssai_local_nonprim = NULL;
    }
    return NULL;
}

OpenAPI_supported_snssai_t *OpenAPI_supported_snssai_copy(OpenAPI_supported_snssai_t *dst, OpenAPI_supported_snssai_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_supported_snssai_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_supported_snssai_convertToJSON() failed");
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

    OpenAPI_supported_snssai_free(dst);
    dst = OpenAPI_supported_snssai_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

