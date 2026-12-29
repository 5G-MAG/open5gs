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

#ifndef UDM_NUDM_PP_H
#define UDM_NUDM_PP_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The Nudm_ParameterProvision service (TS 29.503 V19.7.0 clause 5.6, API clause 6.5) for the PpData of a UE (.../{ueId}/pp-data: GET and
 * PATCH) and the Parameter Provisioning Data Entry of an AF (.../{ueId}/pp-data-store/{afInstanceId}: PUT, GET and DELETE). The UDM keeps
 * what it is given in its own memory: this UDR has no resource for it.
 */

/* The checks of the modification instructions \p patch (a JSON Merge Patch of a PpData): 0 if they can be applied, else the HTTP status */
int udm_pp_check_patch(const cJSON *patch, const char **detail, const char **cause);

/* The Steering of Roaming information that the UDM cannot convey to the UE is taken out of \p patch; true when there was some */
bool udm_pp_discard_sor(cJSON *patch);

/* The CAG provision information is applied to a UE that is served in its HPLMN only: \p serving is the PLMN of its AMF (NULL: none) */
bool udm_pp_cag_applies(const ogs_plmn_id_t *serving);

/* The PpData of \p ue_id kept by the UDM as JSON text for ogs_free(); NULL if none */
char *udm_pp_data_get(const char *ue_id);

/* Whether the first segment of the path of \p uri is the name of the API: the request is one of the Nudm_ParameterProvision service */
bool udm_nudm_pp_is_request(const char *uri);

/*
 * The authorization of the AFs and of the MTC providers of the Nudm_ParameterProvision requests. The UDM checks an AF only when it is
 * configured to (a list of AF Instance IDs was given) and only when the request names the AF; it checks an MTC provider only when it
 * is configured to (a list of MTC provider identifiers was given) and the request names one. The lists are for every UE (the UDM
 * has no data that allows an AF or an MTC provider per UE).
 */
bool udm_pp_authorize_af_configure(const char *af_instance_id);
bool udm_pp_authorize_mtc_provider_configure(const char *mtc_provider);
void udm_pp_authorization_reset(void);
/* 0 if \p af_instance_id (NULL: none) and \p mtc_provider (NULL: none) may operate, else 403 and the application error in \p cause */
int udm_pp_authorize(const char *af_instance_id, const char *mtc_provider, const char **cause);

/* The request of an NF service consumer on the API: \p message has its header parsed, and \p request has the body */
void udm_nudm_pp_handle_request(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, const ogs_sbi_request_t *request);

void udm_nudm_pp_final(void);

#ifdef __cplusplus
}
#endif

#endif /* UDM_NUDM_PP_H */
