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

#ifndef UDM_IDENTITY_H
#define UDM_IDENTITY_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The Nudm_SDM operations that translate the identifiers: the Identifier Translation of a SUPI or a GPSI (TS 29.503 V19.7.0 clause
 * 5.2.2.2.10, resource id-translation-result of clause 6.1.3.12) and the Group Identifiers (resource group-identifiers of clause
 * 6.1.3.20). The UDM has no identity data itself: it queries the UDR (TS 29.505 V19.6.0 clauses 5.2.23 and 5.2.33) and answers
 * from what the UDR holds. The functions that make the answer take their input as arguments, so that they run without a peer.
 */

typedef struct udm_identity_answer_s {
    int status;                                     /* HTTP status code of the response */
    const char *title;                              /* the problem title of an error status */
    const char *cause;                              /* the problem cause of an error status, or NULL */
    OpenAPI_id_translation_result_t *result;        /* the 200 of the identifier translation */
    OpenAPI_group_identifiers_t *group;             /* the 200 of the group identifiers */
} udm_identity_answer_t;

/* GET {ueId}/id-translation-result and GET group-data/group-identifiers */
bool udm_identity_is_request(const ogs_sbi_message_t *message);

/* The answer of an identifier translation from the IdentityData that the UDR holds for \p ue_id. */
void udm_identity_translate(const char *ue_id, const char *af_id, const char *requested_gpsi_type,
        const OpenAPI_identity_data_t *data, udm_identity_answer_t *answer);

/* The answer of the group identifiers from the GroupIdentifiers that the UDR holds; \p group is taken. */
void udm_group_identifiers_answer(const char *af_id, OpenAPI_group_identifiers_t *group, udm_identity_answer_t *answer);

void udm_identity_answer_clear(udm_identity_answer_t *answer);

/* The request of \p message, or NULL with the status, the title and the cause of the error that answers it; to be freed */
udm_identity_t *udm_identity_new(const ogs_sbi_message_t *message, int *status, const char **title, const char **cause);
void udm_identity_free(udm_identity_t *identity);

/* The context that carries the request of \p message, or NULL (the answer of the error is sent to \p stream) */
udm_ue_t *udm_identity_add_request(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message);

/* The request of the NF service consumer: the query to the UDR. False when the context is to be removed. */
bool udm_nudm_sdm_handle_identity(udm_ue_t *udm_ue, ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);

/* The answer of the UDM to the request \p identity from the answer \p recvmsg of the UDR; it takes the GroupIdentifiers of the message */
void udm_identity_answer_from_udr(const udm_identity_t *identity, ogs_sbi_message_t *recvmsg, udm_identity_answer_t *answer);

/* The answers of the UDR */
bool udm_nudr_dr_handle_identity_data(udm_ue_t *udm_ue, ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);
bool udm_nudr_dr_handle_group_identifiers(udm_ue_t *udm_ue, ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);

ogs_sbi_request_t *udm_nudr_dr_build_query_identity_data(udm_ue_t *udm_ue, void *data);
ogs_sbi_request_t *udm_nudr_dr_build_query_group_identifiers(udm_ue_t *udm_ue, void *data);

#ifdef __cplusplus
}
#endif

#endif /* UDM_IDENTITY_H */
