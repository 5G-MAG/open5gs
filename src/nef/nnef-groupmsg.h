/*
 * Copyright (C) 2026 by 5G-MAG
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

#ifndef NEF_NNEF_GROUPMSG_H
#define NEF_NNEF_GROUPMSG_H

#include "relay.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The MBSGroupMsgDelivery API of the NEF (TS 29.522 V19.7.0 clause 5.29) is served by provisioning the MBSF as the MBS Application
 * Provider of TS 26.502 with the Object Distribution Method: an MBS User Service (Nmbsf_MBSUserService, TS 29.580 V19.6.0) and an
 * MBS User Data Ingest Session (Nmbsf_MBSUserDataIngestSession) whose object the MBSTF pulls from the NEF.
 */

typedef enum {
    NEF_GM_ROUTE_NONE = 0,
    NEF_GM_ROUTE_DELIVERIES,        /* /deliveries */
    NEF_GM_ROUTE_DELIVERY,          /* /deliveries/{delRef} */
} nef_gm_route_e;

nef_gm_route_e nef_gm_route(const char *seg0, const char *seg1, const char *seg2);

/*
 * The checks of the body of a request before the MBSF is asked: 0 if it can be, else the HTTP status of the answer, with the
 * attribute (detail) and the cause.
 */
int nef_gm_check_create(cJSON *doc, const char **detail, const char **cause);
int nef_gm_check_patch(cJSON *doc, const char **detail, const char **cause);
/*
 * The check of the MBS service area of a creation request or a modification (\p doc, with mbsServArea or without) once the AF is
 * authorized: 0 if the MBSF can be given the area, else 403 with the cause MBS_SERVICE_AREA_NOT_SUPPORTED, for an external area that the
 * table of the NEF cannot translate.
 */
int nef_gm_check_area(cJSON *doc, const char **detail, const char **cause);
/* The representation \p stored_text of a delivery with the changes \p patch of the AF, as JSON text for cJSON_free() */
char *nef_gm_stored_patched(const char *stored_text, cJSON *patch);

/* The representation of a delivery the NEF keeps from the MbsGroupMsgDel \p af of a request, as JSON text for cJSON_free() */
char *nef_gm_stored(cJSON *af);
/* The MbsGroupMsgDel for the AF from the representation \p stored_text and what the MBSF answered to the ingest session (may be NULL) */
char *nef_gm_af_representation(const char *stored_text, const char *ingest_text);
/* The same with the service area without MBS capability \p unserved_text (JSON text of an MbsServArea, NULL for none) of a creation or modification response */
char *nef_gm_af_representation_with(const char *stored_text, const char *ingest_text, const char *unserved_text);
/*
 * The part of the MBS service area of the modification \p patch_text (the area of a creation, if it is the representation) that the
 * MBSF did not retain in the answer \p mbsf_answer (the reduced area of the distribution session of the delivery), as the JSON text of
 * an MbsServiceArea; NULL if the patch has no area, the MBSF reduced none or everything was retained.
 */
char *nef_gm_area_without_mbs(const char *patch_text, const char *mbsf_answer);

/* The MBSUserService for the MBSF for the group \p ext_group_id, from the configuration \p conf */
char *nef_gm_build_user_service(const nef_group_msg_conf_t *conf, const char *ext_group_id);
/*
 * The MBSUserDataIngSession for the MBSF for the user service \p us_id and the delivery \p stored_text: one distribution session of
 * the Object Distribution Method whose object, \p object_id below \p object_base, the MBSTF pulls.
 */
char *nef_gm_build_ingest(const nef_group_msg_conf_t *conf, const char *us_id, const char *stored_text, const char *object_base,
        const char *object_id);
/*
 * The MBSUserDataIngSessionPatch for the changes \p patch of the AF to the delivery \p stored_text, with the configuration \p conf;
 * NULL if the MBSF has none to make.
 */
char *nef_gm_build_ingest_patch(const nef_group_msg_conf_t *conf, cJSON *patch, const char *stored_text);
/*
 * The MBSUserDataIngStatSubsc for the MBSF for the ingest session \p ing_id with the notification URI \p callback;
 * \p dist_sess_id, when not NULL, is the distribution session the events of that level are subscribed for.
 */
char *nef_gm_build_status_subsc(const char *ing_id, const char *dist_sess_id, const char *callback);
/* The key of the distribution session in the ingest session */
const char *nef_gm_dist_key(void);

/*
 * The feature of Nmbsf_MBSUserDataIngestSession (TS 29.580 V19.6.0 clause 6.2.8) the NEF names to the MBSF in the creation of an
 * ingest session, and the features the ingest session representation \p ingest_text says the MBSF supports (0 if it says none)
 */
#define NEF_GM_FEAT_5MBS2 0x1
unsigned nef_gm_mbsf_features(const char *ingest_text);

/*
 * Whether the announcement of the MBS User Service can be had from the MBSF now: \p ingest_text, the ingest session representation,
 * has no announcement yet, all its distribution sessions are ESTABLISHED or ACTIVE, and the PASSED_BACK announcement mode is among
 * those of the user service in \p conf.
 */
bool nef_gm_announcement_due(const nef_group_msg_conf_t *conf, const char *ingest_text);
/*
 * Whether the creation of the delivery \p stored_text waits for the MBSF to establish it, to have the announcement for the AF: the
 * ingest session \p ingest_text has none, its distribution sessions are INACTIVE, the PASSED_BACK mode is provisioned, the wait
 * \p conf allows is not 0 and the start time of the delivery is not after \p now.
 */
bool nef_gm_announcement_awaited(const nef_group_msg_conf_t *conf, const char *ingest_text, const char *stored_text, ogs_time_t now);
/* The wait of the AF for the announcement of the delivery \p res is over (nef.group_msg_delivery.announcement_wait_ms has elapsed) */
void nef_groupmsg_announcement_wait_over(nef_res_t *res);
/* The MBSUserDataIngSessionPatch that asks the MBSF for the announcement: it changes nothing; JSON text for cJSON_free() */
char *nef_gm_build_announcement_request(const char *stored_text);
/*
 * \p ingest_text with the announcement (mbsUserServiceAnmt) of \p response_text, an answer of the MBSF; as JSON text for cJSON_free().
 * NULL if the answer has none. \p ingest_text may be NULL.
 */
char *nef_gm_with_announcement(const char *ingest_text, const char *response_text);

/* Whether the MBSUserDataIngStatNotif \p notif reports the event \p name */
bool nef_gm_has_event(cJSON *notif, const char *name);
/* What the events of a MBSUserDataIngStatNotif say of the delivery: 0 it failed, 1 it is successful, -1 they say nothing of it */
int nef_gm_del_status(cJSON *notif);
/* The MbsGroupMsgDelStatusNotif for the AF */
char *nef_gm_af_notif(bool del_status);

/*
 * With nef.group_msg_delivery.object_acquisition push, the NEF pushes the object to the MBSTF: the URL that it goes to (the object ingest
 * base URI that the MBSF named in the answer to the creation of the ingest session, and the object below it; NULL when the MBSF named
 * none, for a free()), the request that pushes the decoded payload (HTTP PUT; NULL when the payload is not base64) and the request
 * that cancels it (HTTP DELETE).
 */
char *nef_gm_push_uri(const char *ingest_text, const char *object_id);
ogs_sbi_request_t *nef_gm_build_push(const char *uri, const char *payload_base64);
ogs_sbi_request_t *nef_gm_build_push_cancel(const char *uri);
/* The answer of the MBSTF (\p code, 0 when there was none) to a request of the NEF; \p res is NULL when the delivery is gone */
void nef_groupmsg_mbstf_result(nef_res_t *res, ogs_sbi_stream_t *stream, int code);

/* The base URL of the object server the MBSTF is given (ends with the slash); a new string, NULL if the server is not configured */
char *nef_gm_object_base(const nef_group_msg_conf_t *conf);

/* The AF request on the API (the API name has been checked) */
void nef_groupmsg_handle_request(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request);
/* The answer of the MBSF to a request that nef_groupmsg_handle_request() or a notification caused for \p res */
void nef_groupmsg_handle_response(nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);
/* A notification of the MBSF at a callback URI of the NEF (NEF_CALLBACK_RESOURCE_GROUP_STATUS) */
void nef_groupmsg_handle_notification(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request);
/* A request of the MBSTF at the object server (NEF_OBJECT_API_NAME) */
void nef_groupmsg_handle_object_request(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request);

#ifdef __cplusplus
}
#endif

#endif /* NEF_NNEF_GROUPMSG_H */
