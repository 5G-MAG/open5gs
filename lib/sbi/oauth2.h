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


#if !defined(OGS_SBI_INSIDE) && !defined(OGS_SBI_COMPILATION)
#error "This header cannot be included directly."
#endif

#ifndef OGS_SBI_OAUTH2_H
#define OGS_SBI_OAUTH2_H

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Token-based authorization of the access to the NF services (TS 33.501 V19.7.0 clause 13.4.1): the NRF is the authorization server, and gives access
 * tokens to the NF service consumers, which send them to the NF service producers. It is off unless the NF has an "oauth2" section in "sbi".
 */

#define OGS_SBI_OAUTH2_MAX_NUM_OF_KEY 8

typedef struct ogs_sbi_oauth2_config_s {
    bool enabled;
    bool required;              /* Reject the requests that have no access token */
    bool resource_scopes;       /* Ask for the scopes of the resources, as a producer and as a consumer */
    bool by_nf_instance;        /* Ask for tokens for one NF instance and not for an NF type */

    /* The NF Instance IDs of the NRFs whose tokens are valid; in the NRF, its own */
    char *issuer[OGS_SBI_OAUTH2_MAX_NUM_OF_KEY];
    int num_of_issuer;
    /* The public keys of the NRFs */
    ogs_sbi_jwt_key_t *nrf_key[OGS_SBI_OAUTH2_MAX_NUM_OF_KEY];
    int num_of_nrf_key;

    /* Only in the NRF: the key that signs the tokens, and how long they are valid in seconds */
    ogs_sbi_jwt_key_t *private_key;
    int token_duration;
} ogs_sbi_oauth2_config_t;

ogs_sbi_oauth2_config_t *ogs_sbi_oauth2_config(void);
void ogs_sbi_oauth2_init(void);
void ogs_sbi_oauth2_final(void);
/* The "oauth2" section of "sbi" */
int ogs_sbi_oauth2_parse_config(ogs_yaml_iter_t *parent);
/* What it needs of the rest of the configuration, once it is read */
int ogs_sbi_oauth2_validate(void);
/* A path or a list of paths, a text or a list of texts: the values are kept while the configuration is */
int ogs_sbi_oauth2_yaml_strings(ogs_yaml_iter_t *parent, const char **value, int max);

/*
 * The request is for a resource of the consumer and not for an NF service: a notification.
 *
 * TS 33.501 V19.7.0 clause 13.4.1.0: “The OAuth 2.0 framework does not apply to the notification operation.”
 */
bool ogs_sbi_is_notification(const ogs_sbi_message_t *message);
/* The NF service that the URI of a request is for; OpenAPI_service_name_NULL if there is none. version can be NULL, or is to be freed */
OpenAPI_service_name_e ogs_sbi_service_from_uri(const char *uri, char **version);
/* The URI of a request is for the service of this name, which may be one that 3GPP does not define. version as above */
bool ogs_sbi_uri_is_of_service(const char *uri, const char *service, char **version);
/* The same, only if the access to the service needs a token */
OpenAPI_service_name_e ogs_sbi_oauth2_service_from_uri(const char *uri, char **version);

/*
 * Producer: true if the request can be processed. Otherwise it has been answered.
 */
bool ogs_sbi_oauth2_authorize(ogs_sbi_request_t *request, ogs_sbi_stream_t *stream);

/* One of the names of the scope is the one of the service */
bool ogs_sbi_oauth2_has_scope(const char *scope, const char *service);
/* The TLS certificate of the client does not say that the request is from another NF */
bool ogs_sbi_oauth2_is_from(const ogs_sbi_request_t *request, const char *nf_instance_id);
/* The credentials of a header field of the form "Bearer <token>", NULL if the scheme is another one */
const char *ogs_sbi_oauth2_bearer(const char *header);
/* The response rejects the token, or the lack of it */
bool ogs_sbi_oauth2_is_challenge(const ogs_sbi_response_t *response);

#ifdef __cplusplus
}
#endif

#endif /* OGS_SBI_OAUTH2_H */
