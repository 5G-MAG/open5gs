
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "mm_transaction_location_report_item.h"

OpenAPI_mm_transaction_location_report_item_t *OpenAPI_mm_transaction_location_report_item_create(
    OpenAPI_tai_t *tai,
    OpenAPI_ncgi_t *ncgi,
    OpenAPI_ecgi_t *ecgi,
    OpenAPI_n3ga_location_t *n3ga_location,
    char *timestamp,
    int transactions
)
{
    OpenAPI_mm_transaction_location_report_item_t *mm_transaction_location_report_item_local_var = ogs_malloc(sizeof(OpenAPI_mm_transaction_location_report_item_t));
    ogs_assert(mm_transaction_location_report_item_local_var);

    mm_transaction_location_report_item_local_var->tai = tai;
    mm_transaction_location_report_item_local_var->ncgi = ncgi;
    mm_transaction_location_report_item_local_var->ecgi = ecgi;
    mm_transaction_location_report_item_local_var->n3ga_location = n3ga_location;
    mm_transaction_location_report_item_local_var->timestamp = timestamp;
    mm_transaction_location_report_item_local_var->transactions = transactions;

    return mm_transaction_location_report_item_local_var;
}

void OpenAPI_mm_transaction_location_report_item_free(OpenAPI_mm_transaction_location_report_item_t *mm_transaction_location_report_item)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == mm_transaction_location_report_item) {
        return;
    }
    if (mm_transaction_location_report_item->tai) {
        OpenAPI_tai_free(mm_transaction_location_report_item->tai);
        mm_transaction_location_report_item->tai = NULL;
    }
    if (mm_transaction_location_report_item->ncgi) {
        OpenAPI_ncgi_free(mm_transaction_location_report_item->ncgi);
        mm_transaction_location_report_item->ncgi = NULL;
    }
    if (mm_transaction_location_report_item->ecgi) {
        OpenAPI_ecgi_free(mm_transaction_location_report_item->ecgi);
        mm_transaction_location_report_item->ecgi = NULL;
    }
    if (mm_transaction_location_report_item->n3ga_location) {
        OpenAPI_n3ga_location_free(mm_transaction_location_report_item->n3ga_location);
        mm_transaction_location_report_item->n3ga_location = NULL;
    }
    if (mm_transaction_location_report_item->timestamp) {
        ogs_free(mm_transaction_location_report_item->timestamp);
        mm_transaction_location_report_item->timestamp = NULL;
    }
    ogs_free(mm_transaction_location_report_item);
}

cJSON *OpenAPI_mm_transaction_location_report_item_convertToJSON(OpenAPI_mm_transaction_location_report_item_t *mm_transaction_location_report_item)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (mm_transaction_location_report_item == NULL) {
        ogs_error("OpenAPI_mm_transaction_location_report_item_convertToJSON() failed [MmTransactionLocationReportItem]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (mm_transaction_location_report_item->tai) {
    cJSON *tai_local_JSON = OpenAPI_tai_convertToJSON(mm_transaction_location_report_item->tai);
    if (tai_local_JSON == NULL) {
        ogs_error("OpenAPI_mm_transaction_location_report_item_convertToJSON() failed [tai]");
        goto end;
    }
    cJSON_AddItemToObject(item, "tai", tai_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_mm_transaction_location_report_item_convertToJSON() failed [tai]");
        goto end;
    }
    }

    if (mm_transaction_location_report_item->ncgi) {
    cJSON *ncgi_local_JSON = OpenAPI_ncgi_convertToJSON(mm_transaction_location_report_item->ncgi);
    if (ncgi_local_JSON == NULL) {
        ogs_error("OpenAPI_mm_transaction_location_report_item_convertToJSON() failed [ncgi]");
        goto end;
    }
    cJSON_AddItemToObject(item, "ncgi", ncgi_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_mm_transaction_location_report_item_convertToJSON() failed [ncgi]");
        goto end;
    }
    }

    if (mm_transaction_location_report_item->ecgi) {
    cJSON *ecgi_local_JSON = OpenAPI_ecgi_convertToJSON(mm_transaction_location_report_item->ecgi);
    if (ecgi_local_JSON == NULL) {
        ogs_error("OpenAPI_mm_transaction_location_report_item_convertToJSON() failed [ecgi]");
        goto end;
    }
    cJSON_AddItemToObject(item, "ecgi", ecgi_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_mm_transaction_location_report_item_convertToJSON() failed [ecgi]");
        goto end;
    }
    }

    if (mm_transaction_location_report_item->n3ga_location) {
    cJSON *n3ga_location_local_JSON = OpenAPI_n3ga_location_convertToJSON(mm_transaction_location_report_item->n3ga_location);
    if (n3ga_location_local_JSON == NULL) {
        ogs_error("OpenAPI_mm_transaction_location_report_item_convertToJSON() failed [n3ga_location]");
        goto end;
    }
    cJSON_AddItemToObject(item, "n3gaLocation", n3ga_location_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_mm_transaction_location_report_item_convertToJSON() failed [n3ga_location]");
        goto end;
    }
    }

    if (!mm_transaction_location_report_item->timestamp) {
        ogs_error("OpenAPI_mm_transaction_location_report_item_convertToJSON() failed [timestamp]");
        return NULL;
    }
    if (cJSON_AddStringToObject(item, "timestamp", mm_transaction_location_report_item->timestamp) == NULL) {
        ogs_error("OpenAPI_mm_transaction_location_report_item_convertToJSON() failed [timestamp]");
        goto end;
    }

    if (cJSON_AddNumberToObject(item, "transactions", mm_transaction_location_report_item->transactions) == NULL) {
        ogs_error("OpenAPI_mm_transaction_location_report_item_convertToJSON() failed [transactions]");
        goto end;
    }

end:
    return item;
}

OpenAPI_mm_transaction_location_report_item_t *OpenAPI_mm_transaction_location_report_item_parseFromJSON(cJSON *mm_transaction_location_report_itemJSON)
{
    OpenAPI_mm_transaction_location_report_item_t *mm_transaction_location_report_item_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *tai = NULL;
    OpenAPI_tai_t *tai_local_nonprim = NULL;
    cJSON *ncgi = NULL;
    OpenAPI_ncgi_t *ncgi_local_nonprim = NULL;
    cJSON *ecgi = NULL;
    OpenAPI_ecgi_t *ecgi_local_nonprim = NULL;
    cJSON *n3ga_location = NULL;
    OpenAPI_n3ga_location_t *n3ga_location_local_nonprim = NULL;
    cJSON *timestamp = NULL;
    cJSON *transactions = NULL;
    tai = cJSON_GetObjectItemCaseSensitive(mm_transaction_location_report_itemJSON, "tai");
    if (tai) {
    tai_local_nonprim = OpenAPI_tai_parseFromJSON(tai);
    if (!tai_local_nonprim) {
        ogs_error("OpenAPI_tai_parseFromJSON failed [tai]");
        goto end;
    }
    }

    ncgi = cJSON_GetObjectItemCaseSensitive(mm_transaction_location_report_itemJSON, "ncgi");
    if (ncgi) {
    ncgi_local_nonprim = OpenAPI_ncgi_parseFromJSON(ncgi);
    if (!ncgi_local_nonprim) {
        ogs_error("OpenAPI_ncgi_parseFromJSON failed [ncgi]");
        goto end;
    }
    }

    ecgi = cJSON_GetObjectItemCaseSensitive(mm_transaction_location_report_itemJSON, "ecgi");
    if (ecgi) {
    ecgi_local_nonprim = OpenAPI_ecgi_parseFromJSON(ecgi);
    if (!ecgi_local_nonprim) {
        ogs_error("OpenAPI_ecgi_parseFromJSON failed [ecgi]");
        goto end;
    }
    }

    n3ga_location = cJSON_GetObjectItemCaseSensitive(mm_transaction_location_report_itemJSON, "n3gaLocation");
    if (n3ga_location) {
    n3ga_location_local_nonprim = OpenAPI_n3ga_location_parseFromJSON(n3ga_location);
    if (!n3ga_location_local_nonprim) {
        ogs_error("OpenAPI_n3ga_location_parseFromJSON failed [n3ga_location]");
        goto end;
    }
    }

    timestamp = cJSON_GetObjectItemCaseSensitive(mm_transaction_location_report_itemJSON, "timestamp");
    if (!timestamp) {
        ogs_error("OpenAPI_mm_transaction_location_report_item_parseFromJSON() failed [timestamp]");
        goto end;
    }
    if (!cJSON_IsString(timestamp) && !cJSON_IsNull(timestamp)) {
        ogs_error("OpenAPI_mm_transaction_location_report_item_parseFromJSON() failed [timestamp]");
        goto end;
    }

    transactions = cJSON_GetObjectItemCaseSensitive(mm_transaction_location_report_itemJSON, "transactions");
    if (!transactions) {
        ogs_error("OpenAPI_mm_transaction_location_report_item_parseFromJSON() failed [transactions]");
        goto end;
    }
    if (!cJSON_IsNumber(transactions)) {
        ogs_error("OpenAPI_mm_transaction_location_report_item_parseFromJSON() failed [transactions]");
        goto end;
    }

    mm_transaction_location_report_item_local_var = OpenAPI_mm_transaction_location_report_item_create (
        tai ? tai_local_nonprim : NULL,
        ncgi ? ncgi_local_nonprim : NULL,
        ecgi ? ecgi_local_nonprim : NULL,
        n3ga_location ? n3ga_location_local_nonprim : NULL,
        ogs_strdup(timestamp->valuestring),
        
        transactions->valuedouble
    );

    return mm_transaction_location_report_item_local_var;
end:
    if (tai_local_nonprim) {
        OpenAPI_tai_free(tai_local_nonprim);
        tai_local_nonprim = NULL;
    }
    if (ncgi_local_nonprim) {
        OpenAPI_ncgi_free(ncgi_local_nonprim);
        ncgi_local_nonprim = NULL;
    }
    if (ecgi_local_nonprim) {
        OpenAPI_ecgi_free(ecgi_local_nonprim);
        ecgi_local_nonprim = NULL;
    }
    if (n3ga_location_local_nonprim) {
        OpenAPI_n3ga_location_free(n3ga_location_local_nonprim);
        n3ga_location_local_nonprim = NULL;
    }
    return NULL;
}

OpenAPI_mm_transaction_location_report_item_t *OpenAPI_mm_transaction_location_report_item_copy(OpenAPI_mm_transaction_location_report_item_t *dst, OpenAPI_mm_transaction_location_report_item_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_mm_transaction_location_report_item_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_mm_transaction_location_report_item_convertToJSON() failed");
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

    OpenAPI_mm_transaction_location_report_item_free(dst);
    dst = OpenAPI_mm_transaction_location_report_item_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

