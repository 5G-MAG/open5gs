
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "mbs_sess_pol_ctrl_data.h"

OpenAPI_mbs_sess_pol_ctrl_data_t *OpenAPI_mbs_sess_pol_ctrl_data_create(
    OpenAPI_list_t *_5qis,
    bool is_max_mbs_arp_level_null,
    bool is_max_mbs_arp_level,
    int max_mbs_arp_level,
    char *max_mbs_session_ambr,
    char *max_gbr,
    char *supp_feat
)
{
    OpenAPI_mbs_sess_pol_ctrl_data_t *mbs_sess_pol_ctrl_data_local_var = ogs_malloc(sizeof(OpenAPI_mbs_sess_pol_ctrl_data_t));
    ogs_assert(mbs_sess_pol_ctrl_data_local_var);

    mbs_sess_pol_ctrl_data_local_var->_5qis = _5qis;
    mbs_sess_pol_ctrl_data_local_var->is_max_mbs_arp_level_null = is_max_mbs_arp_level_null;
    mbs_sess_pol_ctrl_data_local_var->is_max_mbs_arp_level = is_max_mbs_arp_level;
    mbs_sess_pol_ctrl_data_local_var->max_mbs_arp_level = max_mbs_arp_level;
    mbs_sess_pol_ctrl_data_local_var->max_mbs_session_ambr = max_mbs_session_ambr;
    mbs_sess_pol_ctrl_data_local_var->max_gbr = max_gbr;
    mbs_sess_pol_ctrl_data_local_var->supp_feat = supp_feat;

    return mbs_sess_pol_ctrl_data_local_var;
}

void OpenAPI_mbs_sess_pol_ctrl_data_free(OpenAPI_mbs_sess_pol_ctrl_data_t *mbs_sess_pol_ctrl_data)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == mbs_sess_pol_ctrl_data) {
        return;
    }
    if (mbs_sess_pol_ctrl_data->_5qis) {
        OpenAPI_list_for_each(mbs_sess_pol_ctrl_data->_5qis, node) {
            ogs_free(node->data);
        }
        OpenAPI_list_free(mbs_sess_pol_ctrl_data->_5qis);
        mbs_sess_pol_ctrl_data->_5qis = NULL;
    }
    if (mbs_sess_pol_ctrl_data->max_mbs_session_ambr) {
        ogs_free(mbs_sess_pol_ctrl_data->max_mbs_session_ambr);
        mbs_sess_pol_ctrl_data->max_mbs_session_ambr = NULL;
    }
    if (mbs_sess_pol_ctrl_data->max_gbr) {
        ogs_free(mbs_sess_pol_ctrl_data->max_gbr);
        mbs_sess_pol_ctrl_data->max_gbr = NULL;
    }
    if (mbs_sess_pol_ctrl_data->supp_feat) {
        ogs_free(mbs_sess_pol_ctrl_data->supp_feat);
        mbs_sess_pol_ctrl_data->supp_feat = NULL;
    }
    ogs_free(mbs_sess_pol_ctrl_data);
}

cJSON *OpenAPI_mbs_sess_pol_ctrl_data_convertToJSON(OpenAPI_mbs_sess_pol_ctrl_data_t *mbs_sess_pol_ctrl_data)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (mbs_sess_pol_ctrl_data == NULL) {
        ogs_error("OpenAPI_mbs_sess_pol_ctrl_data_convertToJSON() failed [MbsSessPolCtrlData]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (mbs_sess_pol_ctrl_data->_5qis) {
    cJSON *_5qisList = cJSON_AddArrayToObject(item, "5qis");
    if (_5qisList == NULL) {
        ogs_error("OpenAPI_mbs_sess_pol_ctrl_data_convertToJSON() failed [_5qis]");
        goto end;
    }
    OpenAPI_list_for_each(mbs_sess_pol_ctrl_data->_5qis, node) {
        if (node->data == NULL) {
            ogs_error("OpenAPI_mbs_sess_pol_ctrl_data_convertToJSON() failed [_5qis]");
            goto end;
        }
        if (cJSON_AddNumberToObject(_5qisList, "", *(double *)node->data) == NULL) {
            ogs_error("OpenAPI_mbs_sess_pol_ctrl_data_convertToJSON() failed [_5qis]");
            goto end;
        }
    }
    }

    if (mbs_sess_pol_ctrl_data->is_max_mbs_arp_level) {
    if (cJSON_AddNumberToObject(item, "maxMbsArpLevel", mbs_sess_pol_ctrl_data->max_mbs_arp_level) == NULL) {
        ogs_error("OpenAPI_mbs_sess_pol_ctrl_data_convertToJSON() failed [max_mbs_arp_level]");
        goto end;
    }
    } else if (mbs_sess_pol_ctrl_data->is_max_mbs_arp_level_null) {
        if (cJSON_AddNullToObject(item, "maxMbsArpLevel") == NULL) {
            ogs_error("OpenAPI_mbs_sess_pol_ctrl_data_convertToJSON() failed [max_mbs_arp_level]");
            goto end;
        }
    }

    if (mbs_sess_pol_ctrl_data->max_mbs_session_ambr) {
    if (cJSON_AddStringToObject(item, "maxMbsSessionAmbr", mbs_sess_pol_ctrl_data->max_mbs_session_ambr) == NULL) {
        ogs_error("OpenAPI_mbs_sess_pol_ctrl_data_convertToJSON() failed [max_mbs_session_ambr]");
        goto end;
    }
    }

    if (mbs_sess_pol_ctrl_data->max_gbr) {
    if (cJSON_AddStringToObject(item, "maxGbr", mbs_sess_pol_ctrl_data->max_gbr) == NULL) {
        ogs_error("OpenAPI_mbs_sess_pol_ctrl_data_convertToJSON() failed [max_gbr]");
        goto end;
    }
    }

    if (mbs_sess_pol_ctrl_data->supp_feat) {
    if (cJSON_AddStringToObject(item, "suppFeat", mbs_sess_pol_ctrl_data->supp_feat) == NULL) {
        ogs_error("OpenAPI_mbs_sess_pol_ctrl_data_convertToJSON() failed [supp_feat]");
        goto end;
    }
    }

end:
    return item;
}

OpenAPI_mbs_sess_pol_ctrl_data_t *OpenAPI_mbs_sess_pol_ctrl_data_parseFromJSON(cJSON *mbs_sess_pol_ctrl_dataJSON)
{
    OpenAPI_mbs_sess_pol_ctrl_data_t *mbs_sess_pol_ctrl_data_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *_5qis = NULL;
    OpenAPI_list_t *_5qisList = NULL;
    cJSON *max_mbs_arp_level = NULL;
    cJSON *max_mbs_session_ambr = NULL;
    cJSON *max_gbr = NULL;
    cJSON *supp_feat = NULL;
    _5qis = cJSON_GetObjectItemCaseSensitive(mbs_sess_pol_ctrl_dataJSON, "5qis");
    if (_5qis) {
        cJSON *_5qis_local = NULL;
        if (!cJSON_IsArray(_5qis)) {
            ogs_error("OpenAPI_mbs_sess_pol_ctrl_data_parseFromJSON() failed [_5qis]");
            goto end;
        }

        _5qisList = OpenAPI_list_create();

        cJSON_ArrayForEach(_5qis_local, _5qis) {
            double *localDouble = NULL;
            int *localInt = NULL;
            if (!cJSON_IsNumber(_5qis_local)) {
                ogs_error("OpenAPI_mbs_sess_pol_ctrl_data_parseFromJSON() failed [_5qis]");
                goto end;
            }
            localDouble = (double *)ogs_calloc(1, sizeof(double));
            if (!localDouble) {
                ogs_error("OpenAPI_mbs_sess_pol_ctrl_data_parseFromJSON() failed [_5qis]");
                goto end;
            }
            *localDouble = _5qis_local->valuedouble;
            OpenAPI_list_add(_5qisList, localDouble);
        }
    }

    max_mbs_arp_level = cJSON_GetObjectItemCaseSensitive(mbs_sess_pol_ctrl_dataJSON, "maxMbsArpLevel");
    if (max_mbs_arp_level) {
    if (!cJSON_IsNull(max_mbs_arp_level)) {
    if (!cJSON_IsNumber(max_mbs_arp_level)) {
        ogs_error("OpenAPI_mbs_sess_pol_ctrl_data_parseFromJSON() failed [max_mbs_arp_level]");
        goto end;
    }
    }
    }

    max_mbs_session_ambr = cJSON_GetObjectItemCaseSensitive(mbs_sess_pol_ctrl_dataJSON, "maxMbsSessionAmbr");
    if (max_mbs_session_ambr) {
    if (!cJSON_IsString(max_mbs_session_ambr) && !cJSON_IsNull(max_mbs_session_ambr)) {
        ogs_error("OpenAPI_mbs_sess_pol_ctrl_data_parseFromJSON() failed [max_mbs_session_ambr]");
        goto end;
    }
    }

    max_gbr = cJSON_GetObjectItemCaseSensitive(mbs_sess_pol_ctrl_dataJSON, "maxGbr");
    if (max_gbr) {
    if (!cJSON_IsString(max_gbr) && !cJSON_IsNull(max_gbr)) {
        ogs_error("OpenAPI_mbs_sess_pol_ctrl_data_parseFromJSON() failed [max_gbr]");
        goto end;
    }
    }

    supp_feat = cJSON_GetObjectItemCaseSensitive(mbs_sess_pol_ctrl_dataJSON, "suppFeat");
    if (supp_feat) {
    if (!cJSON_IsString(supp_feat) && !cJSON_IsNull(supp_feat)) {
        ogs_error("OpenAPI_mbs_sess_pol_ctrl_data_parseFromJSON() failed [supp_feat]");
        goto end;
    }
    }

    mbs_sess_pol_ctrl_data_local_var = OpenAPI_mbs_sess_pol_ctrl_data_create (
        _5qis ? _5qisList : NULL,
        max_mbs_arp_level && cJSON_IsNull(max_mbs_arp_level) ? true : false,
        max_mbs_arp_level ? true : false,
        max_mbs_arp_level ? max_mbs_arp_level->valuedouble : 0,
        max_mbs_session_ambr && !cJSON_IsNull(max_mbs_session_ambr) ? ogs_strdup(max_mbs_session_ambr->valuestring) : NULL,
        max_gbr && !cJSON_IsNull(max_gbr) ? ogs_strdup(max_gbr->valuestring) : NULL,
        supp_feat && !cJSON_IsNull(supp_feat) ? ogs_strdup(supp_feat->valuestring) : NULL
    );

    return mbs_sess_pol_ctrl_data_local_var;
end:
    if (_5qisList) {
        OpenAPI_list_for_each(_5qisList, node) {
            ogs_free(node->data);
        }
        OpenAPI_list_free(_5qisList);
        _5qisList = NULL;
    }
    return NULL;
}

OpenAPI_mbs_sess_pol_ctrl_data_t *OpenAPI_mbs_sess_pol_ctrl_data_copy(OpenAPI_mbs_sess_pol_ctrl_data_t *dst, OpenAPI_mbs_sess_pol_ctrl_data_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_mbs_sess_pol_ctrl_data_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_mbs_sess_pol_ctrl_data_convertToJSON() failed");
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

    OpenAPI_mbs_sess_pol_ctrl_data_free(dst);
    dst = OpenAPI_mbs_sess_pol_ctrl_data_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

