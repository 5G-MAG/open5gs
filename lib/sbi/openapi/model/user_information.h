/*
 * user_information.h
 *
 * 
 */

#ifndef _OpenAPI_user_information_H_
#define _OpenAPI_user_information_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_user_information_s OpenAPI_user_information_t;

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_user_information_s {
    char *served_gpsi;
    char *served_pei;
};

OpenAPI_user_information_t *OpenAPI_user_information_create(
    char *served_gpsi,
    char *served_pei
);
void OpenAPI_user_information_free(OpenAPI_user_information_t *user_information);
OpenAPI_user_information_t *OpenAPI_user_information_parseFromJSON(cJSON *user_informationJSON);
cJSON *OpenAPI_user_information_convertToJSON(OpenAPI_user_information_t *user_information);
OpenAPI_user_information_t *OpenAPI_user_information_copy(OpenAPI_user_information_t *dst, OpenAPI_user_information_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_user_information_H_ */

