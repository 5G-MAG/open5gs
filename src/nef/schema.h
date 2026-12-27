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

#ifndef NEF_SCHEMA_H
#define NEF_SCHEMA_H

#include "json.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The checks of a body against the OpenAPI schema of its data type. The NEF relays most of what the AF sends, so a body
 * is kept as JSON, with the attributes that the NEF does not know, and what is wrong in it is named with the JSON
 * Pointer that goes in the invalidParams of the response.
 */

typedef struct nef_schema_s nef_schema_t;

typedef struct nef_attribute_s {
    const char *name;
    const nef_schema_t *schema;
    bool mandatory;
} nef_attribute_t;

struct nef_schema_s {
    enum {
        NEF_JSON_ANY = 0,
        NEF_JSON_STRING,
        NEF_JSON_BOOLEAN,
        NEF_JSON_INTEGER,
        NEF_JSON_NUMBER,
        NEF_JSON_OBJECT,
        NEF_JSON_ARRAY,
        NEF_JSON_MAP,
    } type;
    bool nullable;

    bool (*is_valid)(const cJSON *json);    /* beyond the type */
    double min, max;                        /* of a number, if max > min */

    const nef_attribute_t *attributes;      /* of an object, the last one without name */
    const char *one_of[4];                  /* exactly one of these attributes is present */
    const char *any_of[4];                  /* at least one is */
    const char *not_both[3];                /* at most one is */

    const nef_schema_t *items;              /* of an array or a map */
    int min_items, max_items;               /* 0: no limit */
};

typedef struct nef_schema_error_s {
    bool missing;       /* a mandatory attribute is not there */
    bool mandatory;     /* the attribute is mandatory */
    char pointer[256];
    const char *reason;
} nef_schema_error_t;

bool nef_schema_check(const nef_schema_t *schema, const cJSON *json,
        nef_schema_error_t *error);

/* Data types */
extern const nef_schema_t nef_schema_tmgi_alloc_request;
extern const nef_schema_t nef_schema_tmgi_dealloc_request;

extern const nef_schema_t nef_schema_mbs_session_create_req;
extern const nef_schema_t nef_schema_mbs_session;   /* also after a patch */
extern const nef_schema_t nef_schema_mbs_session_subsc;
extern const nef_schema_t nef_schema_patch_items;
extern const nef_schema_t nef_schema_mbs_session_status_notify;

extern const nef_schema_t nef_schema_mbs_pp_data;
extern const nef_schema_t nef_schema_mbs_pp_data_patch;

extern const nef_schema_t nef_schema_user_service;
extern const nef_schema_t nef_schema_user_service_patch;
extern const nef_schema_t nef_schema_ingest_session;
extern const nef_schema_t nef_schema_ingest_session_patch;
extern const nef_schema_t nef_schema_ingest_subscription;
extern const nef_schema_t nef_schema_ingest_subscription_patch;
extern const nef_schema_t nef_schema_ingest_notification;

extern const nef_schema_t nef_schema_group_msg_delivery;
extern const nef_schema_t nef_schema_group_msg_delivery_patch;

extern const nef_schema_t nef_schema_iptv_configuration;
extern const nef_schema_t nef_schema_iptv_configuration_patch;

/* An entry of nef_self()->area_list */
extern const nef_schema_t nef_schema_area_conf;

/* BitRate of TS 29.571 */
bool nef_is_bit_rate(const char *s);

/* An absolute URI to which the NEF can send: TS 29.122 V19.8.0 clause 5.2.5.2 */
bool nef_is_callback_uri(const char *uri);

#ifdef __cplusplus
}
#endif

#endif /* NEF_SCHEMA_H */
