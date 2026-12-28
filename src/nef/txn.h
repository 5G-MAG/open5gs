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

#ifndef NEF_TXN_H
#define NEF_TXN_H

#include "json.h"
#include "schema.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * What the NEF does for one request, that it received or that it started itself: one step after another, each one with
 * a request to another NF whose answer starts the next one.
 */

typedef struct nef_txn_s nef_txn_t;
typedef struct nef_api_s nef_api_t;
typedef struct nef_route_s nef_route_t;
typedef struct nef_resource_s nef_resource_t;

typedef struct nef_answer_s {
    int status;                 /* 0 if the other NF did not answer */
    cJSON *json;
    const char *location;
    const char *nf_instance_id; /* NULL if it is not known who answered */
    const char *binding;        /* for the later requests to the resource, as routing_binding */
} nef_answer_t;

#define NEF_IS_SUCCESS(__sTATUS) ((__sTATUS) >= 200 && (__sTATUS) < 300)

typedef void (*nef_next_f)(nef_txn_t *txn, nef_answer_t *answer);

#define NEF_MAX_NUM_OF_COMPONENT 4
#define NEF_MAX_NUM_OF_PARAM 3

typedef struct nef_request_s {
    OpenAPI_service_name_e service_name;
    const char *method;

    const char *uri;            /* of a resource of the other NF, or else */
    const char *component[NEF_MAX_NUM_OF_COMPONENT];
    struct {
        const char *name, *value;
    } param[NEF_MAX_NUM_OF_PARAM];

    cJSON *body;                /* taken */
    const char *content_type;   /* application/json if NULL */

    const char *nf_instance_id; /* the one that must receive it */
    const char *routing_binding; /* the value of 3gpp-Sbi-Routing-Binding */
    const ogs_5gs_tai_t *tai;   /* that it must serve */
} nef_request_t;

struct nef_txn_s {
    ogs_sbi_object_t sbi;       /* must be first */
    ogs_pool_id_t id;
    ogs_lnode_t to_waiting_node;

    ogs_pool_id_t stream_id;    /* that waits for the response */

    const nef_api_t *api;
    const nef_route_t *route;
    char *variable;             /* of the path */
    char *af_id;                /* the same, in the APIs that have it there */
    char *client_id;            /* the AF of the access token, if it needs one */
    cJSON *body;
    bool has_features;          /* suppFeat in the request */
    uint64_t features;          /* that both sides support */

    nef_resource_t *resource;   /* only this transaction can use it */
    void (*handler)(nef_txn_t *txn);

    nef_next_f next;
    ogs_timer_t *t_answer;

    /* What the steps of a procedure leave for the next ones */
    cJSON *state;
    int step;
    int error_status;
    cJSON *error;
};

void nef_txn_init(void);
void nef_txn_final(void);

nef_txn_t *nef_txn_add(ogs_pool_id_t stream_id);
/* Without a response if it was not sent before */
void nef_txn_remove(nef_txn_t *txn);

/* next is always called, perhaps before this function returns */
void nef_txn_send(nef_txn_t *txn, nef_request_t *request, nef_next_f next);
/* A request whose answer does not change anything */
void nef_send_and_forget(nef_request_t *request);

/*
 * The response to the request of the transaction. False if there is nobody
 * to receive it any more. body is taken.
 */
bool nef_txn_respond(nef_txn_t *txn,
        int status, cJSON *body, const char *location);
/* content is taken */
bool nef_txn_respond_content(nef_txn_t *txn,
        void *content, size_t length, const char *content_type);
bool nef_txn_respond_problem(nef_txn_t *txn, int status, cJSON *problem);

/* The response and the end of the transaction */
void nef_txn_finish(nef_txn_t *txn, int status, cJSON *body);
void nef_txn_fail(nef_txn_t *txn,
        int status, const char *cause, const char *detail);
/* 400 or 403 with the parameter that is wrong */
void nef_txn_fail_param(nef_txn_t *txn, int status, const char *cause,
        const char *param, const char *reason);
void nef_txn_fail_schema(nef_txn_t *txn, const nef_schema_error_t *error);

cJSON *nef_problem(int status, const char *cause, const char *detail);

/* Handlers of the events of the SBI client */
void nef_txn_handle_response(
        ogs_pool_id_t xact_id, ogs_sbi_response_t *response);
void nef_txn_handle_discovery(
        ogs_pool_id_t xact_id, ogs_sbi_message_t *message);
void nef_txn_handle_no_response(ogs_pool_id_t xact_id);

#ifdef __cplusplus
}
#endif

#endif /* NEF_TXN_H */
