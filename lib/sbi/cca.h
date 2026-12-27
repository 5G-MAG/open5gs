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

#ifndef OGS_SBI_CCA_H
#define OGS_SBI_CCA_H

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Client credentials assertion (TS 33.501 V19.7.0 clause 13.3.8): the token that an NF service consumer signs with the key of its certificate, so that
 * the NRF or the NF service producer knows who it is when there is an SCP between them.
 */
typedef struct ogs_sbi_cca_config_s {
    ogs_sbi_jwt_key_t *private_key;     /* The one of this NF, NULL if it sends no assertions */
    int duration;                       /* Seconds from "iat" to "exp" */
    X509_STORE *store;                  /* The CAs of the certificates of the consumers, NULL if the assertions are not verified */
    bool required;                      /* A service request without an assertion is rejected */
} ogs_sbi_cca_config_t;

ogs_sbi_cca_config_t *ogs_sbi_cca_config(void);
void ogs_sbi_cca_init(void);
void ogs_sbi_cca_final(void);
/* The section client_credentials of sbi */
int ogs_sbi_cca_parse_config(ogs_yaml_iter_t *parent);

/*
 * The NF Instance IDs of this process are the ones of the certificate: the first is the NF, and the second the one that is with it. OGS_ERROR if
 * they are already taken from another certificate that has others; nothing is done if the certificate has none.
 */
int ogs_sbi_identity_from_cert(X509 *cert, const char *name);
/* The one of the NF that is with this one, NULL if it is not in the certificates */
const char *ogs_sbi_identity_of_collocated(void);

/* Consumer: add the assertion to a request of service that goes to the client. One that is there is replaced, as it can have expired */
void ogs_sbi_cca_add(const ogs_sbi_client_t *client, ogs_sbi_request_t *request);
/* The same for a request to the NRF of the SCP or of the SEPP: ogs_sbi_cca_add() leaves their requests as they are, as they forward the ones of others */
void ogs_sbi_cca_add_of_proxy(ogs_sbi_request_t *request);
/* The assertion of an NF for the audience, which ends in OpenAPI_nf_type_NULL; to be freed */
char *ogs_sbi_cca_create(const char *nf_instance_id, const OpenAPI_nf_type_e *audience);

/*
 * Producer and NRF: false if the request has been answered because its assertion is wrong, or because it has none and it is required. Otherwise,
 * request->cca_subject is the NF Instance ID of the consumer, if there is an assertion that has been verified.
 */
bool ogs_sbi_cca_authenticate(ogs_sbi_request_t *request, ogs_sbi_stream_t *stream);

#ifdef __cplusplus
}
#endif

#endif /* OGS_SBI_CCA_H */
