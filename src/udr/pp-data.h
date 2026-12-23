/*
 * 5G-MAG Reference Tools
 *
 * This file is part of Open5GS.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#ifndef UDR_PP_DATA_H
#define UDR_PP_DATA_H

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "ogs-dbi.h"
#include "mbs-group.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The provisioned parameter data of a UE (PpData of TS 29.503 clause 6.5.6.2.2) in the pp-data resource of the
 * Nudr_DataRepository service (TS 29.505 clause 5.2.14): GET and PATCH. It is kept as an optional element "pp_data" of the
 * subscriber document (assumption A-D9, the coordinator's decision D9: engineering choice), behind udr_pp_data_store_t so
 * that the logic is tested on a store in memory.
 */

/* 422 Unprocessable Entity: the status of a PATCH whose instructions cannot be processed (clause 5.2.14.3.2) */
#define UDR_PP_DATA_STATUS_UNPROCESSABLE 422

#define UDR_PP_DATA_OK          0
#define UDR_PP_DATA_NOT_FOUND   1       /* the UE is not known */
#define UDR_PP_DATA_ERROR       3

typedef struct udr_pp_data_store_s {
    void *ctx;
    /* the PpData of the UE as JSON text in *json (NULL when it has none); NOT_FOUND for a UE that is not known */
    int (*read)(void *ctx, const char *ue_id, char **json);
    /* replaces the PpData of the UE; json NULL removes it; NOT_FOUND for a UE that is not known */
    int (*write)(void *ctx, const char *ue_id, const char *json);
} udr_pp_data_store_t;

/* The UEs and their data in memory, for the test; the final function frees them */
udr_pp_data_store_t *udr_pp_data_store_memory(void);
void udr_pp_data_store_memory_final(udr_pp_data_store_t *store);
void udr_pp_data_store_memory_add_ue(udr_pp_data_store_t *store, const char *ue_id);
/* The "pp_data" element of the subscriber document (src/udr/pp-data-dbi.c) */
udr_pp_data_store_t *udr_pp_data_store_dbi(void);

/* GET (clause 5.2.14.3.1): 200 and the PpData ("{}" when the UE has none), 404 when the UE is not known */
void udr_pp_data_get(udr_pp_data_store_t *store, const char *ue_id, udr_mbs_group_answer_t *answer);
/* PATCH (clause 5.2.14.3.2): body is an array of PatchItem; 204, 400, 404, 422 */
void udr_pp_data_patch(udr_pp_data_store_t *store, const char *ue_id, const char *body, udr_mbs_group_answer_t *answer);
/* The method and the resource of message ({ueId}/pp-data) */
void udr_pp_data_route(udr_pp_data_store_t *store, const ogs_sbi_message_t *message, const char *body, udr_mbs_group_answer_t *answer);

udr_pp_data_store_t *udr_pp_data_store(void);
void udr_pp_data_store_set(udr_pp_data_store_t *store);
bool udr_nudr_dr_handle_pp_data(ogs_sbi_stream_t *stream, ogs_sbi_request_t *request, ogs_sbi_message_t *message);

#ifdef __cplusplus
}
#endif

#endif
