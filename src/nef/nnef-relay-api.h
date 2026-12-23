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
/* A feature of an API of the NEF and the number the same feature has in the API of the producer; the lists end with 0 */
typedef struct nef_feature_s {
    unsigned nef_number;                /* in the table of used features of TS 29.522 */
    unsigned producer_number;           /* in the table of supported features of TS 29.580 */
} nef_feature_t;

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
    const nef_feature_t *features;      /* the features the NEF negotiates for the "suppFeat" of the bodies, or NULL if they have none */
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
 * Removes from the representation \p doc the attributes that belong to a feature of \p api that \p nef_bits (the feature numbers of the
 * API of the NEF) does not hold; returns how many it removed.
 */
int nef_api_strip_ungranted(const nef_api_t *api, cJSON *doc, unsigned nef_bits);
/*
 * The body of the AF as the producer takes it: the attributes of the features the AF did not negotiate are removed (\p af_bits holds
 * the features it did) and the reference of the API is mapped; true when \p doc is no longer the AF's (\p features_changed: the
 * "suppFeat" of the body has been replaced).
 */
bool nef_api_map_request(const nef_api_t *api, cJSON *doc, unsigned af_bits, bool features_changed);

/*
 * A notification of a producer at a callback URI of the NEF: it is relayed to the notification URI the AF gave for the
 * subscription, and acknowledged to the producer.
 */
void nef_api_handle_notification(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request);

/*
 * The features are numbered for each API (TS 29.571 clause 5.2.2), so those the AF negotiates with the NEF are not those the NEF
 * negotiates with the MBSF: the bitmask \p nef_bits of the AF is that of the MBSF for the features \p map lists, and the other way.
 * A feature of one API the other has no number for is not passed on.
 */
unsigned nef_features_to_producer(const nef_feature_t *map, unsigned nef_bits);
unsigned nef_features_from_producer(const nef_feature_t *map, unsigned producer_bits);

/*
 * The body of a request of the AF for the producer: its "suppFeat" becomes the features the NEF passes on. 0 if there was nothing to
 * translate or it was done (\p af_bits the features of the AF the NEF supports, \p named whether the AF named any), -1 if the
 * attribute is not a SupportedFeatures string.
 */
int nef_api_features_to_producer(const nef_api_t *api, cJSON *doc, unsigned *af_bits, bool *named);
/*
 * The body of an answer of the producer for the AF: its "suppFeat" becomes the features both the AF (\p af_bits) and the producer
 * support, or goes if the AF named none (\p af_named false). \p effective, if not NULL, gets those features. True if \p doc changed.
 */
bool nef_api_features_to_af(const nef_api_t *api, cJSON *doc, unsigned af_bits, bool af_named, unsigned *effective);

/* RFC 7386 JSON merge patch of \p target by \p patch; target is changed and returned (a non-object patch replaces it) */
cJSON *nef_json_merge_patch(cJSON *target, cJSON *patch);

#ifdef __cplusplus
}
#endif

#endif /* NEF_NNEF_RELAY_API_H */
