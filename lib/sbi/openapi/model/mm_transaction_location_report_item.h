/*
 * mm_transaction_location_report_item.h
 *
 * UE MM Transaction Report Item per Location
 */

#ifndef _OpenAPI_mm_transaction_location_report_item_H_
#define _OpenAPI_mm_transaction_location_report_item_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_mm_transaction_location_report_item_s OpenAPI_mm_transaction_location_report_item_t;
#include "ecgi.h"
#include "n3ga_location.h"
#include "ncgi.h"
#include "tai.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_mm_transaction_location_report_item_s {
    struct OpenAPI_tai_s *tai;
    struct OpenAPI_ncgi_s *ncgi;
    struct OpenAPI_ecgi_s *ecgi;
    struct OpenAPI_n3ga_location_s *n3ga_location;
    char *timestamp;
    int transactions;
};

OpenAPI_mm_transaction_location_report_item_t *OpenAPI_mm_transaction_location_report_item_create(
    OpenAPI_tai_t *tai,
    OpenAPI_ncgi_t *ncgi,
    OpenAPI_ecgi_t *ecgi,
    OpenAPI_n3ga_location_t *n3ga_location,
    char *timestamp,
    int transactions
);
void OpenAPI_mm_transaction_location_report_item_free(OpenAPI_mm_transaction_location_report_item_t *mm_transaction_location_report_item);
OpenAPI_mm_transaction_location_report_item_t *OpenAPI_mm_transaction_location_report_item_parseFromJSON(cJSON *mm_transaction_location_report_itemJSON);
cJSON *OpenAPI_mm_transaction_location_report_item_convertToJSON(OpenAPI_mm_transaction_location_report_item_t *mm_transaction_location_report_item);
OpenAPI_mm_transaction_location_report_item_t *OpenAPI_mm_transaction_location_report_item_copy(OpenAPI_mm_transaction_location_report_item_t *dst, OpenAPI_mm_transaction_location_report_item_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_mm_transaction_location_report_item_H_ */

