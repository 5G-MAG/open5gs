/*
 * nmbsmf_qos_flow_profile.h
 *
 * MBS QoS flow profile
 */

#ifndef _OpenAPI_nmbsmf_qos_flow_profile_H_
#define _OpenAPI_nmbsmf_qos_flow_profile_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_nmbsmf_qos_flow_profile_s OpenAPI_nmbsmf_qos_flow_profile_t;
#include "arp.h"
#include "dynamic5_qi.h"
#include "nmbsmf_gbr_qos_flow_information.h"
#include "non_dynamic5_qi.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_nmbsmf_qos_flow_profile_s {
    int _5qi;
    struct OpenAPI_non_dynamic5_qi_s *non_dynamic5_qi;
    struct OpenAPI_dynamic5_qi_s *dynamic5_qi;
    struct OpenAPI_arp_s *arp;
    struct OpenAPI_nmbsmf_gbr_qos_flow_information_s *gbr_qos_flow_info;
};

OpenAPI_nmbsmf_qos_flow_profile_t *OpenAPI_nmbsmf_qos_flow_profile_create(
    int _5qi,
    OpenAPI_non_dynamic5_qi_t *non_dynamic5_qi,
    OpenAPI_dynamic5_qi_t *dynamic5_qi,
    OpenAPI_arp_t *arp,
    OpenAPI_nmbsmf_gbr_qos_flow_information_t *gbr_qos_flow_info
);
void OpenAPI_nmbsmf_qos_flow_profile_free(OpenAPI_nmbsmf_qos_flow_profile_t *nmbsmf_qos_flow_profile);
OpenAPI_nmbsmf_qos_flow_profile_t *OpenAPI_nmbsmf_qos_flow_profile_parseFromJSON(cJSON *nmbsmf_qos_flow_profileJSON);
cJSON *OpenAPI_nmbsmf_qos_flow_profile_convertToJSON(OpenAPI_nmbsmf_qos_flow_profile_t *nmbsmf_qos_flow_profile);
OpenAPI_nmbsmf_qos_flow_profile_t *OpenAPI_nmbsmf_qos_flow_profile_copy(OpenAPI_nmbsmf_qos_flow_profile_t *dst, OpenAPI_nmbsmf_qos_flow_profile_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_nmbsmf_qos_flow_profile_H_ */

