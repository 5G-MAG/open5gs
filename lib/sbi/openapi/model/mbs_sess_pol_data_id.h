/*
 * mbs_sess_pol_data_id.h
 *
 * Represents the identifier used to access the MBS Session Policy Control Data.
 */

#ifndef _OpenAPI_mbs_sess_pol_data_id_H_
#define _OpenAPI_mbs_sess_pol_data_id_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_mbs_sess_pol_data_id_s OpenAPI_mbs_sess_pol_data_id_t;
#include "mbs_session_id.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_mbs_sess_pol_data_id_s {
    bool is_mbs_session_id_null;
    struct OpenAPI_mbs_session_id_s *mbs_session_id;
    char *af_app_id;
};

OpenAPI_mbs_sess_pol_data_id_t *OpenAPI_mbs_sess_pol_data_id_create(
    bool is_mbs_session_id_null,
    OpenAPI_mbs_session_id_t *mbs_session_id,
    char *af_app_id
);
void OpenAPI_mbs_sess_pol_data_id_free(OpenAPI_mbs_sess_pol_data_id_t *mbs_sess_pol_data_id);
OpenAPI_mbs_sess_pol_data_id_t *OpenAPI_mbs_sess_pol_data_id_parseFromJSON(cJSON *mbs_sess_pol_data_idJSON);
cJSON *OpenAPI_mbs_sess_pol_data_id_convertToJSON(OpenAPI_mbs_sess_pol_data_id_t *mbs_sess_pol_data_id);
OpenAPI_mbs_sess_pol_data_id_t *OpenAPI_mbs_sess_pol_data_id_copy(OpenAPI_mbs_sess_pol_data_id_t *dst, OpenAPI_mbs_sess_pol_data_id_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_mbs_sess_pol_data_id_H_ */

