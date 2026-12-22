/*
 * mbs_app_session_ctxt.h
 *
 * Represents the parameter of an MBS Application Session Context. 
 */

#ifndef _OpenAPI_mbs_app_session_ctxt_H_
#define _OpenAPI_mbs_app_session_ctxt_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_mbs_app_session_ctxt_s OpenAPI_mbs_app_session_ctxt_t;
#include "mbs_service_info.h"
#include "mbs_session_id.h"
#include "snssai.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_mbs_app_session_ctxt_s {
    struct OpenAPI_mbs_session_id_s *mbs_session_id;
    struct OpenAPI_mbs_service_info_s *mbs_serv_info;
    char *dnn;
    struct OpenAPI_snssai_s *snssai;
    bool is_area_sess_pol_id;
    int area_sess_pol_id;
    bool is_req_for_loc_dep_mbs;
    int req_for_loc_dep_mbs;
    bool is_contact_pcf_ind;
    int contact_pcf_ind;
    char *supp_feat;
};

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
);
void OpenAPI_mbs_app_session_ctxt_free(OpenAPI_mbs_app_session_ctxt_t *mbs_app_session_ctxt);
OpenAPI_mbs_app_session_ctxt_t *OpenAPI_mbs_app_session_ctxt_parseFromJSON(cJSON *mbs_app_session_ctxtJSON);
cJSON *OpenAPI_mbs_app_session_ctxt_convertToJSON(OpenAPI_mbs_app_session_ctxt_t *mbs_app_session_ctxt);
OpenAPI_mbs_app_session_ctxt_t *OpenAPI_mbs_app_session_ctxt_copy(OpenAPI_mbs_app_session_ctxt_t *dst, OpenAPI_mbs_app_session_ctxt_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_mbs_app_session_ctxt_H_ */

