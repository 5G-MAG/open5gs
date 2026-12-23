/*
 * mm_transaction_slice_report_item.h
 *
 * UE MM Transaction Report Item per Slice
 */

#ifndef _OpenAPI_mm_transaction_slice_report_item_H_
#define _OpenAPI_mm_transaction_slice_report_item_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_mm_transaction_slice_report_item_s OpenAPI_mm_transaction_slice_report_item_t;
#include "snssai.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_mm_transaction_slice_report_item_s {
    struct OpenAPI_snssai_s *snssai;
    char *timestamp;
    int transactions;
};

OpenAPI_mm_transaction_slice_report_item_t *OpenAPI_mm_transaction_slice_report_item_create(
    OpenAPI_snssai_t *snssai,
    char *timestamp,
    int transactions
);
void OpenAPI_mm_transaction_slice_report_item_free(OpenAPI_mm_transaction_slice_report_item_t *mm_transaction_slice_report_item);
OpenAPI_mm_transaction_slice_report_item_t *OpenAPI_mm_transaction_slice_report_item_parseFromJSON(cJSON *mm_transaction_slice_report_itemJSON);
cJSON *OpenAPI_mm_transaction_slice_report_item_convertToJSON(OpenAPI_mm_transaction_slice_report_item_t *mm_transaction_slice_report_item);
OpenAPI_mm_transaction_slice_report_item_t *OpenAPI_mm_transaction_slice_report_item_copy(OpenAPI_mm_transaction_slice_report_item_t *dst, OpenAPI_mm_transaction_slice_report_item_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_mm_transaction_slice_report_item_H_ */

