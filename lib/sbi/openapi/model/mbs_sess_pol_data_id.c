
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "mbs_sess_pol_data_id.h"

OpenAPI_mbs_sess_pol_data_id_t *OpenAPI_mbs_sess_pol_data_id_create(
    bool is_mbs_session_id_null,
    OpenAPI_mbs_session_id_t *mbs_session_id,
    char *af_app_id
)
{
    OpenAPI_mbs_sess_pol_data_id_t *mbs_sess_pol_data_id_local_var = ogs_malloc(sizeof(OpenAPI_mbs_sess_pol_data_id_t));
    ogs_assert(mbs_sess_pol_data_id_local_var);

    mbs_sess_pol_data_id_local_var->is_mbs_session_id_null = is_mbs_session_id_null;
    mbs_sess_pol_data_id_local_var->mbs_session_id = mbs_session_id;
    mbs_sess_pol_data_id_local_var->af_app_id = af_app_id;

    return mbs_sess_pol_data_id_local_var;
}

void OpenAPI_mbs_sess_pol_data_id_free(OpenAPI_mbs_sess_pol_data_id_t *mbs_sess_pol_data_id)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == mbs_sess_pol_data_id) {
        return;
    }
    if (mbs_sess_pol_data_id->mbs_session_id) {
        OpenAPI_mbs_session_id_free(mbs_sess_pol_data_id->mbs_session_id);
        mbs_sess_pol_data_id->mbs_session_id = NULL;
    }
    if (mbs_sess_pol_data_id->af_app_id) {
        ogs_free(mbs_sess_pol_data_id->af_app_id);
        mbs_sess_pol_data_id->af_app_id = NULL;
    }
    ogs_free(mbs_sess_pol_data_id);
}

cJSON *OpenAPI_mbs_sess_pol_data_id_convertToJSON(OpenAPI_mbs_sess_pol_data_id_t *mbs_sess_pol_data_id)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (mbs_sess_pol_data_id == NULL) {
        ogs_error("OpenAPI_mbs_sess_pol_data_id_convertToJSON() failed [MbsSessPolDataId]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (mbs_sess_pol_data_id->mbs_session_id) {
    cJSON *mbs_session_id_local_JSON = OpenAPI_mbs_session_id_convertToJSON(mbs_sess_pol_data_id->mbs_session_id);
    if (mbs_session_id_local_JSON == NULL) {
        ogs_error("OpenAPI_mbs_sess_pol_data_id_convertToJSON() failed [mbs_session_id]");
        goto end;
    }
    cJSON_AddItemToObject(item, "mbsSessionId", mbs_session_id_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_mbs_sess_pol_data_id_convertToJSON() failed [mbs_session_id]");
        goto end;
    }
    } else if (mbs_sess_pol_data_id->is_mbs_session_id_null) {
        if (cJSON_AddNullToObject(item, "mbsSessionId") == NULL) {
            ogs_error("OpenAPI_mbs_sess_pol_data_id_convertToJSON() failed [mbs_session_id]");
            goto end;
        }
    }

    if (mbs_sess_pol_data_id->af_app_id) {
    if (cJSON_AddStringToObject(item, "afAppId", mbs_sess_pol_data_id->af_app_id) == NULL) {
        ogs_error("OpenAPI_mbs_sess_pol_data_id_convertToJSON() failed [af_app_id]");
        goto end;
    }
    }

end:
    return item;
}

OpenAPI_mbs_sess_pol_data_id_t *OpenAPI_mbs_sess_pol_data_id_parseFromJSON(cJSON *mbs_sess_pol_data_idJSON)
{
    OpenAPI_mbs_sess_pol_data_id_t *mbs_sess_pol_data_id_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *mbs_session_id = NULL;
    OpenAPI_mbs_session_id_t *mbs_session_id_local_nonprim = NULL;
    cJSON *af_app_id = NULL;
    mbs_session_id = cJSON_GetObjectItemCaseSensitive(mbs_sess_pol_data_idJSON, "mbsSessionId");
    if (mbs_session_id) {
    if (!cJSON_IsNull(mbs_session_id)) {
    mbs_session_id_local_nonprim = OpenAPI_mbs_session_id_parseFromJSON(mbs_session_id);
    if (!mbs_session_id_local_nonprim) {
        ogs_error("OpenAPI_mbs_session_id_parseFromJSON failed [mbs_session_id]");
        goto end;
    }
    }
    }

    af_app_id = cJSON_GetObjectItemCaseSensitive(mbs_sess_pol_data_idJSON, "afAppId");
    if (af_app_id) {
    if (!cJSON_IsString(af_app_id) && !cJSON_IsNull(af_app_id)) {
        ogs_error("OpenAPI_mbs_sess_pol_data_id_parseFromJSON() failed [af_app_id]");
        goto end;
    }
    }

    mbs_sess_pol_data_id_local_var = OpenAPI_mbs_sess_pol_data_id_create (
        mbs_session_id && cJSON_IsNull(mbs_session_id) ? true : false,
        mbs_session_id ? mbs_session_id_local_nonprim : NULL,
        af_app_id && !cJSON_IsNull(af_app_id) ? ogs_strdup(af_app_id->valuestring) : NULL
    );

    return mbs_sess_pol_data_id_local_var;
end:
    if (mbs_session_id_local_nonprim) {
        OpenAPI_mbs_session_id_free(mbs_session_id_local_nonprim);
        mbs_session_id_local_nonprim = NULL;
    }
    return NULL;
}

OpenAPI_mbs_sess_pol_data_id_t *OpenAPI_mbs_sess_pol_data_id_copy(OpenAPI_mbs_sess_pol_data_id_t *dst, OpenAPI_mbs_sess_pol_data_id_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_mbs_sess_pol_data_id_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_mbs_sess_pol_data_id_convertToJSON() failed");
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

    OpenAPI_mbs_sess_pol_data_id_free(dst);
    dst = OpenAPI_mbs_sess_pol_data_id_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

