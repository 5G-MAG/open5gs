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

#ifndef NEF_MBS_SESSION_H
#define NEF_MBS_SESSION_H

#include "northbound.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Features of the MBSSession API (TS 29.522 clause 5.20.6) */
#define NEF_MBS_SESSION_5MBS2 1
#define NEF_MBS_SESSION_REDUCED_AREA 2
#define NEF_MBS_SESSION_ENNB1 3

#define NEF_CALLBACK_MBS_SESSION_STATUS "mbs-session-status"

extern const nef_cause_t nef_mbs_session_causes[];

/* mbs-session.c */
void nef_handle_mbs_session_create(nef_txn_t *txn);
void nef_handle_mbs_session_update(nef_txn_t *txn);
void nef_handle_mbs_session_delete(nef_txn_t *txn);

/* The session that has this identity, NULL if the NEF has none */
nef_resource_t *nef_mbs_session_find(
        const cJSON *mbs_session_id, const cJSON *area_session_id);
/* The MB-SMF released the session: its PCF is told, and its resources go. */
void nef_mbs_session_released(nef_resource_t *resource);

/* mbs-subsc.c */
void nef_handle_mbs_subsc_create(nef_txn_t *txn);
void nef_handle_mbs_subsc_delete(nef_txn_t *txn);
void nef_handle_mbs_subsc_list(nef_txn_t *txn);
void nef_handle_mbs_session_status(nef_txn_t *txn);

/*
 * The subscription of the AF as it goes to the MB-SMF: the notifications come
 * to the subscription ref of the NEF.
 */
cJSON *nef_mbs_subsc_to_upstream(const cJSON *subscription, const char *ref);
/*
 * Adds the resource of a subscription that the MB-SMF accepted, at the URI
 * uri; created is what it answered. session is the resource that brought it,
 * or NULL. NULL if there are too many.
 */
nef_resource_t *nef_mbs_subsc_add(const char *ref, const char *af_id,
        const cJSON *subscription, const cJSON *created,
        const char *uri, const nef_resource_t *session);
void nef_mbs_subsc_end(nef_resource_t *resource);
void nef_mbs_session_notify(nef_resource_t *resource, const cJSON *events);

#ifdef __cplusplus
}
#endif

#endif /* NEF_MBS_SESSION_H */
