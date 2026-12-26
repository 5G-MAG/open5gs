
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "nmbsmf_qos_flow_profile.h"

OpenAPI_nmbsmf_qos_flow_profile_t *OpenAPI_nmbsmf_qos_flow_profile_create(
    int _5qi,
    OpenAPI_non_dynamic5_qi_t *non_dynamic5_qi,
    OpenAPI_dynamic5_qi_t *dynamic5_qi,
    OpenAPI_arp_t *arp,
    OpenAPI_nmbsmf_gbr_qos_flow_information_t *gbr_qos_flow_info
)
{
    OpenAPI_nmbsmf_qos_flow_profile_t *nmbsmf_qos_flow_profile_local_var = ogs_malloc(sizeof(OpenAPI_nmbsmf_qos_flow_profile_t));
    ogs_assert(nmbsmf_qos_flow_profile_local_var);

    nmbsmf_qos_flow_profile_local_var->_5qi = _5qi;
    nmbsmf_qos_flow_profile_local_var->non_dynamic5_qi = non_dynamic5_qi;
    nmbsmf_qos_flow_profile_local_var->dynamic5_qi = dynamic5_qi;
    nmbsmf_qos_flow_profile_local_var->arp = arp;
    nmbsmf_qos_flow_profile_local_var->gbr_qos_flow_info = gbr_qos_flow_info;

    return nmbsmf_qos_flow_profile_local_var;
}

void OpenAPI_nmbsmf_qos_flow_profile_free(OpenAPI_nmbsmf_qos_flow_profile_t *nmbsmf_qos_flow_profile)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == nmbsmf_qos_flow_profile) {
        return;
    }
    if (nmbsmf_qos_flow_profile->non_dynamic5_qi) {
        OpenAPI_non_dynamic5_qi_free(nmbsmf_qos_flow_profile->non_dynamic5_qi);
        nmbsmf_qos_flow_profile->non_dynamic5_qi = NULL;
    }
    if (nmbsmf_qos_flow_profile->dynamic5_qi) {
        OpenAPI_dynamic5_qi_free(nmbsmf_qos_flow_profile->dynamic5_qi);
        nmbsmf_qos_flow_profile->dynamic5_qi = NULL;
    }
    if (nmbsmf_qos_flow_profile->arp) {
        OpenAPI_arp_free(nmbsmf_qos_flow_profile->arp);
        nmbsmf_qos_flow_profile->arp = NULL;
    }
    if (nmbsmf_qos_flow_profile->gbr_qos_flow_info) {
        OpenAPI_nmbsmf_gbr_qos_flow_information_free(nmbsmf_qos_flow_profile->gbr_qos_flow_info);
        nmbsmf_qos_flow_profile->gbr_qos_flow_info = NULL;
    }
    ogs_free(nmbsmf_qos_flow_profile);
}

cJSON *OpenAPI_nmbsmf_qos_flow_profile_convertToJSON(OpenAPI_nmbsmf_qos_flow_profile_t *nmbsmf_qos_flow_profile)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (nmbsmf_qos_flow_profile == NULL) {
        ogs_error("OpenAPI_nmbsmf_qos_flow_profile_convertToJSON() failed [NmbsmfQosFlowProfile]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (cJSON_AddNumberToObject(item, "5qi", nmbsmf_qos_flow_profile->_5qi) == NULL) {
        ogs_error("OpenAPI_nmbsmf_qos_flow_profile_convertToJSON() failed [_5qi]");
        goto end;
    }

    if (nmbsmf_qos_flow_profile->non_dynamic5_qi) {
    cJSON *non_dynamic5_qi_local_JSON = OpenAPI_non_dynamic5_qi_convertToJSON(nmbsmf_qos_flow_profile->non_dynamic5_qi);
    if (non_dynamic5_qi_local_JSON == NULL) {
        ogs_error("OpenAPI_nmbsmf_qos_flow_profile_convertToJSON() failed [non_dynamic5_qi]");
        goto end;
    }
    cJSON_AddItemToObject(item, "nonDynamic5Qi", non_dynamic5_qi_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_nmbsmf_qos_flow_profile_convertToJSON() failed [non_dynamic5_qi]");
        goto end;
    }
    }

    if (nmbsmf_qos_flow_profile->dynamic5_qi) {
    cJSON *dynamic5_qi_local_JSON = OpenAPI_dynamic5_qi_convertToJSON(nmbsmf_qos_flow_profile->dynamic5_qi);
    if (dynamic5_qi_local_JSON == NULL) {
        ogs_error("OpenAPI_nmbsmf_qos_flow_profile_convertToJSON() failed [dynamic5_qi]");
        goto end;
    }
    cJSON_AddItemToObject(item, "dynamic5Qi", dynamic5_qi_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_nmbsmf_qos_flow_profile_convertToJSON() failed [dynamic5_qi]");
        goto end;
    }
    }

    if (nmbsmf_qos_flow_profile->arp) {
    cJSON *arp_local_JSON = OpenAPI_arp_convertToJSON(nmbsmf_qos_flow_profile->arp);
    if (arp_local_JSON == NULL) {
        ogs_error("OpenAPI_nmbsmf_qos_flow_profile_convertToJSON() failed [arp]");
        goto end;
    }
    cJSON_AddItemToObject(item, "arp", arp_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_nmbsmf_qos_flow_profile_convertToJSON() failed [arp]");
        goto end;
    }
    }

    if (nmbsmf_qos_flow_profile->gbr_qos_flow_info) {
    cJSON *gbr_qos_flow_info_local_JSON = OpenAPI_nmbsmf_gbr_qos_flow_information_convertToJSON(nmbsmf_qos_flow_profile->gbr_qos_flow_info);
    if (gbr_qos_flow_info_local_JSON == NULL) {
        ogs_error("OpenAPI_nmbsmf_qos_flow_profile_convertToJSON() failed [gbr_qos_flow_info]");
        goto end;
    }
    cJSON_AddItemToObject(item, "gbrQosFlowInfo", gbr_qos_flow_info_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_nmbsmf_qos_flow_profile_convertToJSON() failed [gbr_qos_flow_info]");
        goto end;
    }
    }

end:
    return item;
}

OpenAPI_nmbsmf_qos_flow_profile_t *OpenAPI_nmbsmf_qos_flow_profile_parseFromJSON(cJSON *nmbsmf_qos_flow_profileJSON)
{
    OpenAPI_nmbsmf_qos_flow_profile_t *nmbsmf_qos_flow_profile_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *_5qi = NULL;
    cJSON *non_dynamic5_qi = NULL;
    OpenAPI_non_dynamic5_qi_t *non_dynamic5_qi_local_nonprim = NULL;
    cJSON *dynamic5_qi = NULL;
    OpenAPI_dynamic5_qi_t *dynamic5_qi_local_nonprim = NULL;
    cJSON *arp = NULL;
    OpenAPI_arp_t *arp_local_nonprim = NULL;
    cJSON *gbr_qos_flow_info = NULL;
    OpenAPI_nmbsmf_gbr_qos_flow_information_t *gbr_qos_flow_info_local_nonprim = NULL;
    _5qi = cJSON_GetObjectItemCaseSensitive(nmbsmf_qos_flow_profileJSON, "5qi");
    if (!_5qi) {
        ogs_error("OpenAPI_nmbsmf_qos_flow_profile_parseFromJSON() failed [_5qi]");
        goto end;
    }
    if (!cJSON_IsNumber(_5qi)) {
        ogs_error("OpenAPI_nmbsmf_qos_flow_profile_parseFromJSON() failed [_5qi]");
        goto end;
    }

    non_dynamic5_qi = cJSON_GetObjectItemCaseSensitive(nmbsmf_qos_flow_profileJSON, "nonDynamic5Qi");
    if (non_dynamic5_qi) {
    non_dynamic5_qi_local_nonprim = OpenAPI_non_dynamic5_qi_parseFromJSON(non_dynamic5_qi);
    if (!non_dynamic5_qi_local_nonprim) {
        ogs_error("OpenAPI_non_dynamic5_qi_parseFromJSON failed [non_dynamic5_qi]");
        goto end;
    }
    }

    dynamic5_qi = cJSON_GetObjectItemCaseSensitive(nmbsmf_qos_flow_profileJSON, "dynamic5Qi");
    if (dynamic5_qi) {
    dynamic5_qi_local_nonprim = OpenAPI_dynamic5_qi_parseFromJSON(dynamic5_qi);
    if (!dynamic5_qi_local_nonprim) {
        ogs_error("OpenAPI_dynamic5_qi_parseFromJSON failed [dynamic5_qi]");
        goto end;
    }
    }

    arp = cJSON_GetObjectItemCaseSensitive(nmbsmf_qos_flow_profileJSON, "arp");
    if (arp) {
    arp_local_nonprim = OpenAPI_arp_parseFromJSON(arp);
    if (!arp_local_nonprim) {
        ogs_error("OpenAPI_arp_parseFromJSON failed [arp]");
        goto end;
    }
    }

    gbr_qos_flow_info = cJSON_GetObjectItemCaseSensitive(nmbsmf_qos_flow_profileJSON, "gbrQosFlowInfo");
    if (gbr_qos_flow_info) {
    gbr_qos_flow_info_local_nonprim = OpenAPI_nmbsmf_gbr_qos_flow_information_parseFromJSON(gbr_qos_flow_info);
    if (!gbr_qos_flow_info_local_nonprim) {
        ogs_error("OpenAPI_nmbsmf_gbr_qos_flow_information_parseFromJSON failed [gbr_qos_flow_info]");
        goto end;
    }
    }

    nmbsmf_qos_flow_profile_local_var = OpenAPI_nmbsmf_qos_flow_profile_create (
        
        _5qi->valuedouble,
        non_dynamic5_qi ? non_dynamic5_qi_local_nonprim : NULL,
        dynamic5_qi ? dynamic5_qi_local_nonprim : NULL,
        arp ? arp_local_nonprim : NULL,
        gbr_qos_flow_info ? gbr_qos_flow_info_local_nonprim : NULL
    );

    return nmbsmf_qos_flow_profile_local_var;
end:
    if (non_dynamic5_qi_local_nonprim) {
        OpenAPI_non_dynamic5_qi_free(non_dynamic5_qi_local_nonprim);
        non_dynamic5_qi_local_nonprim = NULL;
    }
    if (dynamic5_qi_local_nonprim) {
        OpenAPI_dynamic5_qi_free(dynamic5_qi_local_nonprim);
        dynamic5_qi_local_nonprim = NULL;
    }
    if (arp_local_nonprim) {
        OpenAPI_arp_free(arp_local_nonprim);
        arp_local_nonprim = NULL;
    }
    if (gbr_qos_flow_info_local_nonprim) {
        OpenAPI_nmbsmf_gbr_qos_flow_information_free(gbr_qos_flow_info_local_nonprim);
        gbr_qos_flow_info_local_nonprim = NULL;
    }
    return NULL;
}

OpenAPI_nmbsmf_qos_flow_profile_t *OpenAPI_nmbsmf_qos_flow_profile_copy(OpenAPI_nmbsmf_qos_flow_profile_t *dst, OpenAPI_nmbsmf_qos_flow_profile_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_nmbsmf_qos_flow_profile_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_nmbsmf_qos_flow_profile_convertToJSON() failed");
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

    OpenAPI_nmbsmf_qos_flow_profile_free(dst);
    dst = OpenAPI_nmbsmf_qos_flow_profile_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

