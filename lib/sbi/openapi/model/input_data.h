/*
 * input_data.h
 *
 * Input data of the DetermineLocation request of the Nlmf_Location service (TS 29.572 V19.7.0 clause 6.1.6.2.2). A subset: only the attributes of the AMF for a UE served by an MBSR (amfId, supi, ncgi, mbsrInfo, additionalUeInfo, supportedFeatures); the other attributes are not parsed and not built.
 */
#ifndef _OpenAPI_input_data_H_
#define _OpenAPI_input_data_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_input_data_s OpenAPI_input_data_t;
#include "ncgi.h"
#include "mbsr_info.h"
#include "additional_ue_info.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_input_data_s {
    char *amf_id;
    char *supi;
    struct OpenAPI_ncgi_s *ncgi;
    struct OpenAPI_mbsr_info_s *mbsr_info;
    struct OpenAPI_additional_ue_info_s *additional_ue_info;
    char *supported_features;
};

OpenAPI_input_data_t *OpenAPI_input_data_create(
    char *amf_id,
    char *supi,
    OpenAPI_ncgi_t *ncgi,
    OpenAPI_mbsr_info_t *mbsr_info,
    OpenAPI_additional_ue_info_t *additional_ue_info,
    char *supported_features
);
void OpenAPI_input_data_free(OpenAPI_input_data_t *input_data);
OpenAPI_input_data_t *OpenAPI_input_data_parseFromJSON(cJSON *input_dataJSON);
cJSON *OpenAPI_input_data_convertToJSON(OpenAPI_input_data_t *input_data);
OpenAPI_input_data_t *OpenAPI_input_data_copy(OpenAPI_input_data_t *dst, OpenAPI_input_data_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_input_data_H_ */

