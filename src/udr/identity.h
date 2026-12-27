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

#ifndef UDR_IDENTITY_H
#define UDR_IDENTITY_H

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The identity data and the group identifiers that the UDR holds for the UDM (TS 29.505 V19.6.0 clauses 5.2.23 and 5.2.33, data
 * types 5.4.2.7 and 5.4.2.35). The MSISDN of a subscriber comes from the subscriber database, the rest from the udr.yaml
 * sections identityData and groupIdentifiers (see configs/open5gs/udr.yaml.in). The functions take their input as arguments and
 * answer with a udr_identity_answer_t, so that they run without a peer; src/udr/identity.c puts them on the SBI.
 */

typedef struct udr_identity_answer_s {
    int status;                                 /* HTTP status code of the response */
    const char *title;                          /* the problem title of an error status */
    const char *cause;                          /* the problem cause of an error status, or NULL */
    OpenAPI_identity_data_t *identity_data;     /* IdentityData of the 200 of the identity data */
    OpenAPI_group_identifiers_t *group_identifiers; /* GroupIdentifiers of the 200 of the group identifiers */
} udr_identity_answer_t;

/* The identity data of \p ue_id, a SUPI ("imsi-...") or a GPSI ("msisdn-...", "extid-..."); \p answer is to be cleared. */
void udr_identity_data_query(const char *ue_id, udr_identity_answer_t *answer);

/* The group identifiers of the External Group ID \p ext_group_id or the Internal Group ID \p int_group_id (either one is given),
 * with the identifiers of the members when \p ue_id_ind is set. */
void udr_group_identifiers_query(const char *ext_group_id, const char *int_group_id, bool ue_id_ind,
        udr_identity_answer_t *answer);

void udr_identity_answer_clear(udr_identity_answer_t *answer);

/* The udr.identityData and udr.groupIdentifiers lists of udr.yaml. Each entry is given as JSON text by the tests. */
int udr_identity_parse_config(ogs_yaml_iter_t *parent);
int udr_group_identifiers_parse_config(ogs_yaml_iter_t *parent);
bool udr_identity_add(const char *json);
bool udr_group_identifiers_add(const char *json);
void udr_identity_clear(void);

bool udr_nudr_dr_handle_identity_data(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);
bool udr_nudr_dr_handle_group_identifiers(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);

#ifdef __cplusplus
}
#endif

#endif /* UDR_IDENTITY_H */
