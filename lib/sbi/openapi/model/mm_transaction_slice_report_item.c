
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "mm_transaction_slice_report_item.h"

OpenAPI_mm_transaction_slice_report_item_t *OpenAPI_mm_transaction_slice_report_item_create(
    OpenAPI_snssai_t *snssai,
    char *timestamp,
    int transactions
)
{
    OpenAPI_mm_transaction_slice_report_item_t *mm_transaction_slice_report_item_local_var = ogs_malloc(sizeof(OpenAPI_mm_transaction_slice_report_item_t));
    ogs_assert(mm_transaction_slice_report_item_local_var);

    mm_transaction_slice_report_item_local_var->snssai = snssai;
    mm_transaction_slice_report_item_local_var->timestamp = timestamp;
    mm_transaction_slice_report_item_local_var->transactions = transactions;

    return mm_transaction_slice_report_item_local_var;
}

void OpenAPI_mm_transaction_slice_report_item_free(OpenAPI_mm_transaction_slice_report_item_t *mm_transaction_slice_report_item)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == mm_transaction_slice_report_item) {
        return;
    }
    if (mm_transaction_slice_report_item->snssai) {
        OpenAPI_snssai_free(mm_transaction_slice_report_item->snssai);
        mm_transaction_slice_report_item->snssai = NULL;
    }
    if (mm_transaction_slice_report_item->timestamp) {
        ogs_free(mm_transaction_slice_report_item->timestamp);
        mm_transaction_slice_report_item->timestamp = NULL;
    }
    ogs_free(mm_transaction_slice_report_item);
}

cJSON *OpenAPI_mm_transaction_slice_report_item_convertToJSON(OpenAPI_mm_transaction_slice_report_item_t *mm_transaction_slice_report_item)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (mm_transaction_slice_report_item == NULL) {
        ogs_error("OpenAPI_mm_transaction_slice_report_item_convertToJSON() failed [MmTransactionSliceReportItem]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (mm_transaction_slice_report_item->snssai) {
    cJSON *snssai_local_JSON = OpenAPI_snssai_convertToJSON(mm_transaction_slice_report_item->snssai);
    if (snssai_local_JSON == NULL) {
        ogs_error("OpenAPI_mm_transaction_slice_report_item_convertToJSON() failed [snssai]");
        goto end;
    }
    cJSON_AddItemToObject(item, "snssai", snssai_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_mm_transaction_slice_report_item_convertToJSON() failed [snssai]");
        goto end;
    }
    }

    if (!mm_transaction_slice_report_item->timestamp) {
        ogs_error("OpenAPI_mm_transaction_slice_report_item_convertToJSON() failed [timestamp]");
        return NULL;
    }
    if (cJSON_AddStringToObject(item, "timestamp", mm_transaction_slice_report_item->timestamp) == NULL) {
        ogs_error("OpenAPI_mm_transaction_slice_report_item_convertToJSON() failed [timestamp]");
        goto end;
    }

    if (cJSON_AddNumberToObject(item, "transactions", mm_transaction_slice_report_item->transactions) == NULL) {
        ogs_error("OpenAPI_mm_transaction_slice_report_item_convertToJSON() failed [transactions]");
        goto end;
    }

end:
    return item;
}

OpenAPI_mm_transaction_slice_report_item_t *OpenAPI_mm_transaction_slice_report_item_parseFromJSON(cJSON *mm_transaction_slice_report_itemJSON)
{
    OpenAPI_mm_transaction_slice_report_item_t *mm_transaction_slice_report_item_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *snssai = NULL;
    OpenAPI_snssai_t *snssai_local_nonprim = NULL;
    cJSON *timestamp = NULL;
    cJSON *transactions = NULL;
    snssai = cJSON_GetObjectItemCaseSensitive(mm_transaction_slice_report_itemJSON, "snssai");
    if (snssai) {
    snssai_local_nonprim = OpenAPI_snssai_parseFromJSON(snssai);
    if (!snssai_local_nonprim) {
        ogs_error("OpenAPI_snssai_parseFromJSON failed [snssai]");
        goto end;
    }
    }

    timestamp = cJSON_GetObjectItemCaseSensitive(mm_transaction_slice_report_itemJSON, "timestamp");
    if (!timestamp) {
        ogs_error("OpenAPI_mm_transaction_slice_report_item_parseFromJSON() failed [timestamp]");
        goto end;
    }
    if (!cJSON_IsString(timestamp) && !cJSON_IsNull(timestamp)) {
        ogs_error("OpenAPI_mm_transaction_slice_report_item_parseFromJSON() failed [timestamp]");
        goto end;
    }

    transactions = cJSON_GetObjectItemCaseSensitive(mm_transaction_slice_report_itemJSON, "transactions");
    if (!transactions) {
        ogs_error("OpenAPI_mm_transaction_slice_report_item_parseFromJSON() failed [transactions]");
        goto end;
    }
    if (!cJSON_IsNumber(transactions)) {
        ogs_error("OpenAPI_mm_transaction_slice_report_item_parseFromJSON() failed [transactions]");
        goto end;
    }

    mm_transaction_slice_report_item_local_var = OpenAPI_mm_transaction_slice_report_item_create (
        snssai ? snssai_local_nonprim : NULL,
        ogs_strdup(timestamp->valuestring),
        
        transactions->valuedouble
    );

    return mm_transaction_slice_report_item_local_var;
end:
    if (snssai_local_nonprim) {
        OpenAPI_snssai_free(snssai_local_nonprim);
        snssai_local_nonprim = NULL;
    }
    return NULL;
}

OpenAPI_mm_transaction_slice_report_item_t *OpenAPI_mm_transaction_slice_report_item_copy(OpenAPI_mm_transaction_slice_report_item_t *dst, OpenAPI_mm_transaction_slice_report_item_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_mm_transaction_slice_report_item_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_mm_transaction_slice_report_item_convertToJSON() failed");
        return NULL;
    }

    content = cJSON_Print(item);
    cJSON_Delete(item);

    if (!content) {
        ogs_error("cJSON_Print() failed");
        return NULL;
    }

    item = cJSON_Parse(content);
    ogs_free(content);
    if (!item) {
        ogs_error("cJSON_Parse() failed");
        return NULL;
    }

    OpenAPI_mm_transaction_slice_report_item_free(dst);
    dst = OpenAPI_mm_transaction_slice_report_item_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

