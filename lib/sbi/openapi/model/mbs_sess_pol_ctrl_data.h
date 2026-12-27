/*
 * mbs_sess_pol_ctrl_data.h
 *
 * Represents MBS Session Policy Control Data.
 */

#ifndef _OpenAPI_mbs_sess_pol_ctrl_data_H_
#define _OpenAPI_mbs_sess_pol_ctrl_data_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_mbs_sess_pol_ctrl_data_s OpenAPI_mbs_sess_pol_ctrl_data_t;

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_mbs_sess_pol_ctrl_data_s {
    OpenAPI_list_t *_5qis;
    bool is_max_mbs_arp_level_null;
    bool is_max_mbs_arp_level;
    int max_mbs_arp_level;
    char *max_mbs_session_ambr;
    char *max_gbr;
    char *supp_feat;
};

OpenAPI_mbs_sess_pol_ctrl_data_t *OpenAPI_mbs_sess_pol_ctrl_data_create(
    OpenAPI_list_t *_5qis,
    bool is_max_mbs_arp_level_null,
    bool is_max_mbs_arp_level,
    int max_mbs_arp_level,
    char *max_mbs_session_ambr,
    char *max_gbr,
    char *supp_feat
);
void OpenAPI_mbs_sess_pol_ctrl_data_free(OpenAPI_mbs_sess_pol_ctrl_data_t *mbs_sess_pol_ctrl_data);
OpenAPI_mbs_sess_pol_ctrl_data_t *OpenAPI_mbs_sess_pol_ctrl_data_parseFromJSON(cJSON *mbs_sess_pol_ctrl_dataJSON);
cJSON *OpenAPI_mbs_sess_pol_ctrl_data_convertToJSON(OpenAPI_mbs_sess_pol_ctrl_data_t *mbs_sess_pol_ctrl_data);
OpenAPI_mbs_sess_pol_ctrl_data_t *OpenAPI_mbs_sess_pol_ctrl_data_copy(OpenAPI_mbs_sess_pol_ctrl_data_t *dst, OpenAPI_mbs_sess_pol_ctrl_data_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_mbs_sess_pol_ctrl_data_H_ */

