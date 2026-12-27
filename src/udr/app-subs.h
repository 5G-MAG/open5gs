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


#ifndef UDR_APP_SUBS_H
#define UDR_APP_SUBS_H

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The subscriptions to notification of application data modification that the UDR holds (TS 29.519 V19.9.0 clauses 6.2.13 and 6.2.14,
 * data type ApplicationDataSubs of clause 6.4.2.10) and the notification of the changes of the IPTV configuration data (clause 6.3.4,
 * data type ApplicationDataChangeNotif of clause 6.4.2.11). The subscriptions are held in memory, as the IPTV configurations are.
 * The functions take their input as arguments and answer with a udr_app_subs_answer_t, so that they run without a peer;
 * src/udr/nudr-handler.c puts them on the SBI and src/udr/sbi-path.c sends the notifications.
 */

typedef struct udr_app_subs_answer_s {
    int status;                                 /* HTTP status code of the response */
    const char *title;                          /* the problem title of an error status */
    const char *cause;                          /* the problem cause of an error status, or NULL */
    char *id;                                   /* subsId of the 201 of a POST */
    OpenAPI_application_data_subs_t *data;      /* ApplicationDataSubs of the 201, and of the 200 of a PUT and of a GET */
    OpenAPI_list_t *list;                       /* ApplicationDataSubs of the 200 of a query */
} udr_app_subs_answer_t;

/* Where a change is notified: the notificationUri of a subscription and its notification correlation identifier, NULL when it has none */
typedef struct udr_app_subs_target_s {
    char *notification_uri;
    char *notif_id;
} udr_app_subs_target_t;

void udr_app_subs_init(void);
void udr_app_subs_final(void);

/* Creates a subscription (201 with the subscription, and its subsId in \p answer->id): 400 when the notificationUri is missing or a data filter has no dataInd */
void udr_app_subs_create(const OpenAPI_application_data_subs_t *data, udr_app_subs_answer_t *answer);

/* Replaces the subscription \p id (200 with the data as stored; 404 when there is none) */
void udr_app_subs_put(const char *id, const OpenAPI_application_data_subs_t *data, udr_app_subs_answer_t *answer);

/* The subscription \p id (200, or 404) */
void udr_app_subs_get(const char *id, udr_app_subs_answer_t *answer);

/* Deletes the subscription \p id (204, or 404) */
void udr_app_subs_delete(const char *id, udr_app_subs_answer_t *answer);

/* The subscriptions that have an entry of dataFilters that matches \p filter (200 with the array, empty when none matches); all of
 * them when \p filter is NULL */
void udr_app_subs_query(const OpenAPI_data_filter_t *filter, udr_app_subs_answer_t *answer);

/*
 * Where a change of the IPTV configuration data is notified: the subscriptions whose dataFilters match the data before the change or
 * the data after it (either may be NULL: a creation has no data before, a deletion none after). One target for each subscription.
 * The list and its items are freed with udr_app_subs_targets_free().
 */
OpenAPI_list_t *udr_app_subs_iptv_targets(const OpenAPI_iptv_config_data_t *before, const OpenAPI_iptv_config_data_t *after);
void udr_app_subs_targets_free(OpenAPI_list_t *targets);

/* The ApplicationDataChangeNotif of a change: the new IPTV configuration data (copied) for a creation or an update, only the resUri for a deletion */
OpenAPI_application_data_change_notif_t *udr_app_subs_iptv_notif(const OpenAPI_iptv_config_data_t *after, const char *res_uri,
        const char *notif_id);

void udr_app_subs_answer_clear(udr_app_subs_answer_t *answer);

#ifdef __cplusplus
}
#endif

#endif /* UDR_APP_SUBS_H */
