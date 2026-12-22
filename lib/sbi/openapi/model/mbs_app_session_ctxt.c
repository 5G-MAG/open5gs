
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "mbs_app_session_ctxt.h"

OpenAPI_mbs_app_session_ctxt_t *OpenAPI_mbs_app_session_ctxt_create(
    OpenAPI_mbs_session_id_t *mbs_session_id,
    OpenAPI_mbs_service_info_t *mbs_serv_info,
    char *dnn,
    OpenAPI_snssai_t *snssai,
    bool is_area_sess_pol_id,
    int area_sess_pol_id,
    bool is_req_for_loc_dep_mbs,
    int req_for_loc_dep_mbs,
    bool is_contact_pcf_ind,
    int contact_pcf_ind,
    char *supp_feat
)
{
    OpenAPI_mbs_app_session_ctxt_t *mbs_app_session_ctxt_local_var = ogs_malloc(sizeof(OpenAPI_mbs_app_session_ctxt_t));
    ogs_assert(mbs_app_session_ctxt_local_var);

    mbs_app_session_ctxt_local_var->mbs_session_id = mbs_session_id;
    mbs_app_session_ctxt_local_var->mbs_serv_info = mbs_serv_info;
    mbs_app_session_ctxt_local_var->dnn = dnn;
    mbs_app_session_ctxt_local_var->snssai = snssai;
    mbs_app_session_ctxt_local_var->is_area_sess_pol_id = is_area_sess_pol_id;
    mbs_app_session_ctxt_local_var->area_sess_pol_id = area_sess_pol_id;
    mbs_app_session_ctxt_local_var->is_req_for_loc_dep_mbs = is_req_for_loc_dep_mbs;
    mbs_app_session_ctxt_local_var->req_for_loc_dep_mbs = req_for_loc_dep_mbs;
    mbs_app_session_ctxt_local_var->is_contact_pcf_ind = is_contact_pcf_ind;
    mbs_app_session_ctxt_local_var->contact_pcf_ind = contact_pcf_ind;
    mbs_app_session_ctxt_local_var->supp_feat = supp_feat;

    return mbs_app_session_ctxt_local_var;
}

void OpenAPI_mbs_app_session_ctxt_free(OpenAPI_mbs_app_session_ctxt_t *mbs_app_session_ctxt)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == mbs_app_session_ctxt) {
        return;
    }
    if (mbs_app_session_ctxt->mbs_session_id) {
        OpenAPI_mbs_session_id_free(mbs_app_session_ctxt->mbs_session_id);
        mbs_app_session_ctxt->mbs_session_id = NULL;
    }
    if (mbs_app_session_ctxt->mbs_serv_info) {
        OpenAPI_mbs_service_info_free(mbs_app_session_ctxt->mbs_serv_info);
        mbs_app_session_ctxt->mbs_serv_info = NULL;
    }
    if (mbs_app_session_ctxt->dnn) {
        ogs_free(mbs_app_session_ctxt->dnn);
        mbs_app_session_ctxt->dnn = NULL;
    }
    if (mbs_app_session_ctxt->snssai) {
        OpenAPI_snssai_free(mbs_app_session_ctxt->snssai);
        mbs_app_session_ctxt->snssai = NULL;
    }
    if (mbs_app_session_ctxt->supp_feat) {
        ogs_free(mbs_app_session_ctxt->supp_feat);
        mbs_app_session_ctxt->supp_feat = NULL;
    }
    ogs_free(mbs_app_session_ctxt);
}

cJSON *OpenAPI_mbs_app_session_ctxt_convertToJSON(OpenAPI_mbs_app_session_ctxt_t *mbs_app_session_ctxt)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (mbs_app_session_ctxt == NULL) {
        ogs_error("OpenAPI_mbs_app_session_ctxt_convertToJSON() failed [MbsAppSessionCtxt]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (!mbs_app_session_ctxt->mbs_session_id) {
        ogs_error("OpenAPI_mbs_app_session_ctxt_convertToJSON() failed [mbs_session_id]");
        return NULL;
    }
    cJSON *mbs_session_id_local_JSON = OpenAPI_mbs_session_id_convertToJSON(mbs_app_session_ctxt->mbs_session_id);
    if (mbs_session_id_local_JSON == NULL) {
        ogs_error("OpenAPI_mbs_app_session_ctxt_convertToJSON() failed [mbs_session_id]");
        goto end;
    }
    cJSON_AddItemToObject(item, "mbsSessionId", mbs_session_id_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_mbs_app_session_ctxt_convertToJSON() failed [mbs_session_id]");
        goto end;
    }

    if (mbs_app_session_ctxt->mbs_serv_info) {
    cJSON *mbs_serv_info_local_JSON = OpenAPI_mbs_service_info_convertToJSON(mbs_app_session_ctxt->mbs_serv_info);
    if (mbs_serv_info_local_JSON == NULL) {
        ogs_error("OpenAPI_mbs_app_session_ctxt_convertToJSON() failed [mbs_serv_info]");
        goto end;
    }
    cJSON_AddItemToObject(item, "mbsServInfo", mbs_serv_info_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_mbs_app_session_ctxt_convertToJSON() failed [mbs_serv_info]");
        goto end;
    }
    }

    if (mbs_app_session_ctxt->dnn) {
    if (cJSON_AddStringToObject(item, "dnn", mbs_app_session_ctxt->dnn) == NULL) {
        ogs_error("OpenAPI_mbs_app_session_ctxt_convertToJSON() failed [dnn]");
        goto end;
    }
    }

    if (mbs_app_session_ctxt->snssai) {
    cJSON *snssai_local_JSON = OpenAPI_snssai_convertToJSON(mbs_app_session_ctxt->snssai);
    if (snssai_local_JSON == NULL) {
        ogs_error("OpenAPI_mbs_app_session_ctxt_convertToJSON() failed [snssai]");
        goto end;
    }
    cJSON_AddItemToObject(item, "snssai", snssai_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_mbs_app_session_ctxt_convertToJSON() failed [snssai]");
        goto end;
    }
    }

    if (mbs_app_session_ctxt->is_area_sess_pol_id) {
    if (cJSON_AddNumberToObject(item, "areaSessPolId", mbs_app_session_ctxt->area_sess_pol_id) == NULL) {
        ogs_error("OpenAPI_mbs_app_session_ctxt_convertToJSON() failed [area_sess_pol_id]");
        goto end;
    }
    }

    if (mbs_app_session_ctxt->is_req_for_loc_dep_mbs) {
    if (cJSON_AddBoolToObject(item, "reqForLocDepMbs", mbs_app_session_ctxt->req_for_loc_dep_mbs) == NULL) {
        ogs_error("OpenAPI_mbs_app_session_ctxt_convertToJSON() failed [req_for_loc_dep_mbs]");
        goto end;
    }
    }

    if (mbs_app_session_ctxt->is_contact_pcf_ind) {
    if (cJSON_AddBoolToObject(item, "contactPcfInd", mbs_app_session_ctxt->contact_pcf_ind) == NULL) {
        ogs_error("OpenAPI_mbs_app_session_ctxt_convertToJSON() failed [contact_pcf_ind]");
        goto end;
    }
    }

    if (mbs_app_session_ctxt->supp_feat) {
    if (cJSON_AddStringToObject(item, "suppFeat", mbs_app_session_ctxt->supp_feat) == NULL) {
        ogs_error("OpenAPI_mbs_app_session_ctxt_convertToJSON() failed [supp_feat]");
        goto end;
    }
    }

end:
    return item;
}

OpenAPI_mbs_app_session_ctxt_t *OpenAPI_mbs_app_session_ctxt_parseFromJSON(cJSON *mbs_app_session_ctxtJSON)
{
    OpenAPI_mbs_app_session_ctxt_t *mbs_app_session_ctxt_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *mbs_session_id = NULL;
    OpenAPI_mbs_session_id_t *mbs_session_id_local_nonprim = NULL;
    cJSON *mbs_serv_info = NULL;
    OpenAPI_mbs_service_info_t *mbs_serv_info_local_nonprim = NULL;
    cJSON *dnn = NULL;
    cJSON *snssai = NULL;
    OpenAPI_snssai_t *snssai_local_nonprim = NULL;
    cJSON *area_sess_pol_id = NULL;
    cJSON *req_for_loc_dep_mbs = NULL;
    cJSON *contact_pcf_ind = NULL;
    cJSON *supp_feat = NULL;
    mbs_session_id = cJSON_GetObjectItemCaseSensitive(mbs_app_session_ctxtJSON, "mbsSessionId");
    if (!mbs_session_id) {
        ogs_error("OpenAPI_mbs_app_session_ctxt_parseFromJSON() failed [mbs_session_id]");
        goto end;
    }
    mbs_session_id_local_nonprim = OpenAPI_mbs_session_id_parseFromJSON(mbs_session_id);
    if (!mbs_session_id_local_nonprim) {
        ogs_error("OpenAPI_mbs_session_id_parseFromJSON failed [mbs_session_id]");
        goto end;
    }

    mbs_serv_info = cJSON_GetObjectItemCaseSensitive(mbs_app_session_ctxtJSON, "mbsServInfo");
    if (mbs_serv_info) {
    mbs_serv_info_local_nonprim = OpenAPI_mbs_service_info_parseFromJSON(mbs_serv_info);
    if (!mbs_serv_info_local_nonprim) {
        ogs_error("OpenAPI_mbs_service_info_parseFromJSON failed [mbs_serv_info]");
        goto end;
    }
    }

    dnn = cJSON_GetObjectItemCaseSensitive(mbs_app_session_ctxtJSON, "dnn");
    if (dnn) {
    if (!cJSON_IsString(dnn) && !cJSON_IsNull(dnn)) {
        ogs_error("OpenAPI_mbs_app_session_ctxt_parseFromJSON() failed [dnn]");
        goto end;
    }
    }

    snssai = cJSON_GetObjectItemCaseSensitive(mbs_app_session_ctxtJSON, "snssai");
    if (snssai) {
    snssai_local_nonprim = OpenAPI_snssai_parseFromJSON(snssai);
    if (!snssai_local_nonprim) {
        ogs_error("OpenAPI_snssai_parseFromJSON failed [snssai]");
        goto end;
    }
    }

    area_sess_pol_id = cJSON_GetObjectItemCaseSensitive(mbs_app_session_ctxtJSON, "areaSessPolId");
    if (area_sess_pol_id) {
    if (!cJSON_IsNumber(area_sess_pol_id)) {
        ogs_error("OpenAPI_mbs_app_session_ctxt_parseFromJSON() failed [area_sess_pol_id]");
        goto end;
    }
    }

    req_for_loc_dep_mbs = cJSON_GetObjectItemCaseSensitive(mbs_app_session_ctxtJSON, "reqForLocDepMbs");
    if (req_for_loc_dep_mbs) {
    if (!cJSON_IsBool(req_for_loc_dep_mbs)) {
        ogs_error("OpenAPI_mbs_app_session_ctxt_parseFromJSON() failed [req_for_loc_dep_mbs]");
        goto end;
    }
    }

    contact_pcf_ind = cJSON_GetObjectItemCaseSensitive(mbs_app_session_ctxtJSON, "contactPcfInd");
    if (contact_pcf_ind) {
    if (!cJSON_IsBool(contact_pcf_ind)) {
        ogs_error("OpenAPI_mbs_app_session_ctxt_parseFromJSON() failed [contact_pcf_ind]");
        goto end;
    }
    }

    supp_feat = cJSON_GetObjectItemCaseSensitive(mbs_app_session_ctxtJSON, "suppFeat");
    if (supp_feat) {
    if (!cJSON_IsString(supp_feat) && !cJSON_IsNull(supp_feat)) {
        ogs_error("OpenAPI_mbs_app_session_ctxt_parseFromJSON() failed [supp_feat]");
        goto end;
    }
    }

    mbs_app_session_ctxt_local_var = OpenAPI_mbs_app_session_ctxt_create (
        mbs_session_id_local_nonprim,
        mbs_serv_info ? mbs_serv_info_local_nonprim : NULL,
        dnn && !cJSON_IsNull(dnn) ? ogs_strdup(dnn->valuestring) : NULL,
        snssai ? snssai_local_nonprim : NULL,
        area_sess_pol_id ? true : false,
        area_sess_pol_id ? area_sess_pol_id->valuedouble : 0,
        req_for_loc_dep_mbs ? true : false,
        req_for_loc_dep_mbs ? req_for_loc_dep_mbs->valueint : 0,
        contact_pcf_ind ? true : false,
        contact_pcf_ind ? contact_pcf_ind->valueint : 0,
        supp_feat && !cJSON_IsNull(supp_feat) ? ogs_strdup(supp_feat->valuestring) : NULL
    );

    return mbs_app_session_ctxt_local_var;
end:
    if (mbs_session_id_local_nonprim) {
        OpenAPI_mbs_session_id_free(mbs_session_id_local_nonprim);
        mbs_session_id_local_nonprim = NULL;
    }
    if (mbs_serv_info_local_nonprim) {
        OpenAPI_mbs_service_info_free(mbs_serv_info_local_nonprim);
        mbs_serv_info_local_nonprim = NULL;
    }
    if (snssai_local_nonprim) {
        OpenAPI_snssai_free(snssai_local_nonprim);
        snssai_local_nonprim = NULL;
    }
    return NULL;
}

OpenAPI_mbs_app_session_ctxt_t *OpenAPI_mbs_app_session_ctxt_copy(OpenAPI_mbs_app_session_ctxt_t *dst, OpenAPI_mbs_app_session_ctxt_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_mbs_app_session_ctxt_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_mbs_app_session_ctxt_convertToJSON() failed");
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

    OpenAPI_mbs_app_session_ctxt_free(dst);
    dst = OpenAPI_mbs_app_session_ctxt_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

