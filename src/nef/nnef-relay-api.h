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

#ifndef NEF_NNEF_RELAY_API_H
#define NEF_NNEF_RELAY_API_H

#include "relay.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * A NEF northbound API whose resources the NEF relays one to one to a producer service that offers the same data types
 * (TS 29.522 V19.7.0 clause 5.26: the MBSUserService API is the Nmbsf_MBSUserService API of TS 29.580 V19.6.0).
 */
typedef struct nef_api_s {
    const char *nbi_name;               /* the apiName of the AF-facing API */
    const char *collection;             /* the collection resource of both APIs */
    nef_res_kind_e kind;
    const char *sbi_name;               /* the service name of the producer */
    OpenAPI_service_name_e sbi_service;
    const char *const *required;        /* the attributes the representation of the data type requires */
    const char *label;                  /* for the log */
    const char *ref_member;             /* the attribute of the body that names a resource of another API of the NEF, or NULL */
    nef_res_kind_e ref_kind;            /* the kind of that resource */
    const char *notif_member;           /* the attribute of the body that holds the notification URI of the AF, or NULL */
} nef_api_t;

extern const nef_api_t nef_api_mbs_us;
extern const nef_api_t nef_api_mbs_ingest_session;
extern const nef_api_t nef_api_mbs_ingest_subsc;

/* The API of the northbound URI's first two segments and the collection it names; NULL if the NEF does not serve it */
const nef_api_t *nef_api_find(const char *nbi_name, const char *collection);

/* The API that manages resources of \p kind; NULL if there is none */
const nef_api_t *nef_api_find_by_kind(nef_res_kind_e kind);

/* The AF request: collection POST and GET, individual resource GET, PUT, PATCH and DELETE */
void nef_api_handle_request(const nef_api_t *api, ogs_sbi_stream_t *stream,
        ogs_sbi_message_t *message, ogs_sbi_request_t *request);

/* The answer of the producer to a request that nef_api_handle_request() relayed */
void nef_api_handle_response(const nef_api_t *api, nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);

/*
 * The attribute \p member of \p doc names a resource of \p kind by its id at the producer (to_producer false) or by the id the NEF
 * assigned (to_producer true); it is replaced by the id of the other end. True if it was replaced, false if the attribute is
 * absent or names a resource the NEF does not manage.
 */
bool nef_json_map_reference(cJSON *doc, const char *member, nef_res_kind_e kind, bool to_producer);

/*
 * A notification of a producer at a callback URI of the NEF: it is relayed to the notification URI the AF gave for the
 * subscription, and acknowledged to the producer.
 */
void nef_api_handle_notification(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request);

/* RFC 7386 JSON merge patch of \p target by \p patch; target is changed and returned (a non-object patch replaces it) */
cJSON *nef_json_merge_patch(cJSON *target, cJSON *patch);

#ifdef __cplusplus
}
#endif

#endif /* NEF_NNEF_RELAY_API_H */
