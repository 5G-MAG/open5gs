#ifndef OGS_SBI_MAP_OF_ARRAYS_H
#define OGS_SBI_MAP_OF_ARRAYS_H

#include "../external/cJSON.h"
#include "list.h"
#include "keyValuePair.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * A JSON object whose values are arrays (map(array(string)) or map(array(VendorSpecificFeature)) of an OpenAPI description), as a list
 * of OpenAPI_map_t whose key is the key of the member and whose value is an OpenAPI_list_t of the items of the array: char * for the
 * strings, OpenAPI_vendor_specific_feature_t * for the VendorSpecificFeature objects.
 */
typedef enum {
    OpenAPI_map_of_arrays_of_string = 0,
    OpenAPI_map_of_arrays_of_vendor_specific_feature
} OpenAPI_map_of_arrays_e;

/* the list for the JSON object; NULL when it is not a map of arrays of that item type (nothing is left allocated) */
OpenAPI_list_t *OpenAPI_map_of_arrays_parseFromJSON(const cJSON *object, OpenAPI_map_of_arrays_e kind);
/* the members of the list added to the JSON object \p object; false when it cannot be made */
bool OpenAPI_map_of_arrays_addToJSON(cJSON *object, OpenAPI_list_t *map, OpenAPI_map_of_arrays_e kind);
void OpenAPI_map_of_arrays_free(OpenAPI_list_t *map, OpenAPI_map_of_arrays_e kind);

#ifdef __cplusplus
}
#endif

#endif /* OGS_SBI_MAP_OF_ARRAYS_H */
