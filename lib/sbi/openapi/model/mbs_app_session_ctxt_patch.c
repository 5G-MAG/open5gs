
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "mbs_app_session_ctxt_patch.h"

OpenAPI_mbs_app_session_ctxt_patch_t *OpenAPI_mbs_app_session_ctxt_patch_create(
    OpenAPI_mbs_service_info_t *mbs_serv_info
)
{
    OpenAPI_mbs_app_session_ctxt_patch_t *mbs_app_session_ctxt_patch_local_var = ogs_malloc(sizeof(OpenAPI_mbs_app_session_ctxt_patch_t));
    ogs_assert(mbs_app_session_ctxt_patch_local_var);

    mbs_app_session_ctxt_patch_local_var->mbs_serv_info = mbs_serv_info;

    return mbs_app_session_ctxt_patch_local_var;
}

void OpenAPI_mbs_app_session_ctxt_patch_free(OpenAPI_mbs_app_session_ctxt_patch_t *mbs_app_session_ctxt_patch)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == mbs_app_session_ctxt_patch) {
        return;
    }
    if (mbs_app_session_ctxt_patch->mbs_serv_info) {
        OpenAPI_mbs_service_info_free(mbs_app_session_ctxt_patch->mbs_serv_info);
        mbs_app_session_ctxt_patch->mbs_serv_info = NULL;
    }
    ogs_free(mbs_app_session_ctxt_patch);
}

cJSON *OpenAPI_mbs_app_session_ctxt_patch_convertToJSON(OpenAPI_mbs_app_session_ctxt_patch_t *mbs_app_session_ctxt_patch)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (mbs_app_session_ctxt_patch == NULL) {
        ogs_error("OpenAPI_mbs_app_session_ctxt_patch_convertToJSON() failed [MbsAppSessionCtxtPatch]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (mbs_app_session_ctxt_patch->mbs_serv_info) {
    cJSON *mbs_serv_info_local_JSON = OpenAPI_mbs_service_info_convertToJSON(mbs_app_session_ctxt_patch->mbs_serv_info);
    if (mbs_serv_info_local_JSON == NULL) {
        ogs_error("OpenAPI_mbs_app_session_ctxt_patch_convertToJSON() failed [mbs_serv_info]");
        goto end;
    }
    cJSON_AddItemToObject(item, "mbsServInfo", mbs_serv_info_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_mbs_app_session_ctxt_patch_convertToJSON() failed [mbs_serv_info]");
        goto end;
    }
    }

end:
    return item;
}

OpenAPI_mbs_app_session_ctxt_patch_t *OpenAPI_mbs_app_session_ctxt_patch_parseFromJSON(cJSON *mbs_app_session_ctxt_patchJSON)
{
    OpenAPI_mbs_app_session_ctxt_patch_t *mbs_app_session_ctxt_patch_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *mbs_serv_info = NULL;
    OpenAPI_mbs_service_info_t *mbs_serv_info_local_nonprim = NULL;
    mbs_serv_info = cJSON_GetObjectItemCaseSensitive(mbs_app_session_ctxt_patchJSON, "mbsServInfo");
    if (mbs_serv_info) {
    mbs_serv_info_local_nonprim = OpenAPI_mbs_service_info_parseFromJSON(mbs_serv_info);
    if (!mbs_serv_info_local_nonprim) {
        ogs_error("OpenAPI_mbs_service_info_parseFromJSON failed [mbs_serv_info]");
        goto end;
    }
    }

    mbs_app_session_ctxt_patch_local_var = OpenAPI_mbs_app_session_ctxt_patch_create (
        mbs_serv_info ? mbs_serv_info_local_nonprim : NULL
    );

    return mbs_app_session_ctxt_patch_local_var;
end:
    if (mbs_serv_info_local_nonprim) {
        OpenAPI_mbs_service_info_free(mbs_serv_info_local_nonprim);
        mbs_serv_info_local_nonprim = NULL;
    }
    return NULL;
}

OpenAPI_mbs_app_session_ctxt_patch_t *OpenAPI_mbs_app_session_ctxt_patch_copy(OpenAPI_mbs_app_session_ctxt_patch_t *dst, OpenAPI_mbs_app_session_ctxt_patch_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_mbs_app_session_ctxt_patch_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_mbs_app_session_ctxt_patch_convertToJSON() failed");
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

    OpenAPI_mbs_app_session_ctxt_patch_free(dst);
    dst = OpenAPI_mbs_app_session_ctxt_patch_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

