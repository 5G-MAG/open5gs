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

#ifndef UDR_IPTV_CONFIG_H
#define UDR_IPTV_CONFIG_H

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The IPTV configuration data that the UDR holds (TS 29.519 V19.9.0 clauses 6.2.11 and 6.2.12, data type 6.4.2.9): the
 * resources IPTV Configurations (a query) and Individual IPTV Configuration (create, replace, modify and delete). The data is
 * held in memory, so it is what the consumers wrote since the UDR started. The functions take their input as arguments and
 * answer with a udr_iptv_answer_t, so that they run without a peer; src/udr/nudr-handler.c puts them on the SBI.
 */

/* The optional features of the Nudr_DataRepository application data that the UDR supports for this data: none */
#define UDR_IPTV_FEATURES_SUPPORTED 0

typedef struct udr_iptv_answer_s {
    int status;                                 /* HTTP status code of the response */
    const char *title;                          /* the problem title of an error status */
    const char *cause;                          /* the problem cause of an error status, or NULL */
    bool created;                               /* 201 of a PUT: the resource did not exist */
    OpenAPI_iptv_config_data_t *data;           /* IptvConfigData of the 200 and 201 of a PUT and the 200 of a PATCH */
    OpenAPI_list_t *list;                       /* IptvConfigData of the 200 of a query; the caller frees it with the answer */
    OpenAPI_iptv_config_data_t *before;         /* what the 200 of a PUT replaced and what a DELETE removed, for the subscriptions to match */
} udr_iptv_answer_t;

/* The query of the IPTV Configurations: the text of the query parameters of table 6.2.11.3.1-1 (the lists comma separated,
 * snssais a JSON array of Snssai), NULL for a parameter that the query does not have. \p res_uri_base is the URI of the
 * resource IPTV Configurations, {apiRoot}/nudr-dr/<apiVersion>/application-data/iptvConfigData, which the resUri of each
 * configuration of the answer is made from. */
typedef struct udr_iptv_query_s {
    const char *config_ids;
    const char *dnns;
    const char *snssais;
    const char *supis;
    const char *inter_group_ids;
    const char *res_uri_base;
} udr_iptv_query_t;

void udr_iptv_config_init(void);
void udr_iptv_config_final(void);

/* The configurations that match the query: 200 with the array (empty when none matches), 400 when no query parameter is given
 * or one cannot be read */
void udr_iptv_config_query(const udr_iptv_query_t *query, udr_iptv_answer_t *answer);

/* Creates (201) or replaces (200) the configuration \p id with \p data (copied): 400 when the identifier cannot be used in a URI
 * or the data is not an IPTV configuration */
void udr_iptv_config_put(const char *id, const OpenAPI_iptv_config_data_t *data, udr_iptv_answer_t *answer);

/* Modifies the multicast address access control entries of the configuration \p id (200 with the data as stored, 404 when there
 * is none, 400 when the patch would leave no entry) */
void udr_iptv_config_patch(const char *id, const OpenAPI_iptv_config_data_patch_t *patch, udr_iptv_answer_t *answer);

/* Deletes the configuration \p id (204, or 404 when there is none) */
void udr_iptv_config_delete(const char *id, udr_iptv_answer_t *answer);

void udr_iptv_answer_clear(udr_iptv_answer_t *answer);

#ifdef __cplusplus
}
#endif

#endif /* UDR_IPTV_CONFIG_H */
