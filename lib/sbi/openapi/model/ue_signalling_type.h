/*
 * ue_signalling_type.h
 *
 * The UE signalling type(e.g. Registration Request, Mobility and Periodic Registration  Request, Service Request). 
 */

#ifndef _OpenAPI_ue_signalling_type_H_
#define _OpenAPI_ue_signalling_type_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { OpenAPI_ue_signalling_type_NULL = 0, OpenAPI_ue_signalling_type_INITIAL_REGISTRATION, OpenAPI_ue_signalling_type_PERIODIC_REGISTRATION, OpenAPI_ue_signalling_type_MOBILITY_REGISTRATION, OpenAPI_ue_signalling_type_SERVICE_REQUEST, OpenAPI_ue_signalling_type_UL_NAS_TRANSPORT } OpenAPI_ue_signalling_type_e;

char* OpenAPI_ue_signalling_type_ToString(OpenAPI_ue_signalling_type_e ue_signalling_type);

OpenAPI_ue_signalling_type_e OpenAPI_ue_signalling_type_FromString(char* ue_signalling_type);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_ue_signalling_type_H_ */

