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

#ifndef NEF_NORTHBOUND_H
#define NEF_NORTHBOUND_H

#include "resource.h"

#ifdef __cplusplus
extern "C" {
#endif

/* An API of TS 29.522, or the callbacks of the NEF in other NFs */
struct nef_api_s {
    const char *name;           /* in the URI */
    OpenAPI_service_name_e service_name;    /* in the NRF; NULL: callbacks */
    const char *version;        /* of its OpenAPI */
    uint64_t features;          /* that the NEF supports */
    bool is_public;             /* an API without service for all the servers */
    const nef_route_t *routes;  /* the last one without method */
};

struct nef_route_s {
    const char *method;
    /*
     * Of the resource, after the API version; {} is a variable, and
     * NEF_AF_ID the AF. The routes of a resource go together, and the
     * constant paths before the variable ones.
     */
    const char *path;
    void (*handler)(nef_txn_t *txn);

    /* That the variable names; the handler has it in txn->resource. */
    nef_resource_type_e type;
    /* If the NEF does not have it, perhaps another NF does: this gives the resource to the handler, or it ends the transaction */
    void (*recover)(nef_txn_t *txn);

    const char *content_type;   /* of the request; of the response in a GET */
    const nef_schema_t *schema;
};

#define NEF_AF_ID "{afId}"

#define NEF_CALLBACK_API_NAME "nnef-callback"

extern const nef_api_t nef_api_mbs_tmgi;
extern const nef_api_t nef_api_mbs_session;
extern const nef_api_t nef_api_mbs_user_service;
extern const nef_api_t nef_api_mbs_ingest;
extern const nef_api_t nef_api_group_msg;
extern const nef_api_t nef_api_group_msg_file;
extern const nef_api_t nef_api_iptv;

/* Whether the first segment of the path is the name of one of these APIs */
bool nef_northbound_handles(const char *uri);
void nef_northbound_handle_request(
        ogs_pool_id_t stream_id, ogs_sbi_request_t *request);

/* The APIs that the configuration leaves on go to the profile in the NRF. */
void nef_northbound_register(ogs_sbi_nf_instance_t *nf_instance);

/* "suppFeat" of the response, if the request had it */
void nef_add_features(const nef_txn_t *txn, cJSON *json);

cJSON *nef_features_to_json(uint64_t features);

/* The URI of a resource of the NEF in the server that received the request */
char *nef_resource_uri(ogs_pool_id_t stream_id,
        const char *api_name, const char *path, const char *ref);
/* The URI that is given to other NFs for their notifications */
char *nef_callback_uri(const char *path, const char *ref);

/*
 * Generic handlers: the representation of a resource, and the collection of
 * the ones of a type.
 */
void nef_handle_get(nef_txn_t *txn);
void nef_respond_collection(nef_txn_t *txn, nef_resource_type_e type);

/*
 * The failure of another NF as the AF must see it: its cause, if it is one of
 * the list (that ends with NULL); each element is the cause of the other NF,
 * the one of the API and its status.
 */
typedef struct nef_cause_s {
    const char *upstream;
    const char *cause;
    int status;
} nef_cause_t;
void nef_txn_relay_failure(nef_txn_t *txn,
        const nef_answer_t *answer, const nef_cause_t *causes);
/* The same without sending it: the status, and the problem to send */
int nef_failure_from_answer(const nef_answer_t *answer,
        const nef_cause_t *causes, cJSON **problem);

#ifdef __cplusplus
}
#endif

#endif /* NEF_NORTHBOUND_H */
