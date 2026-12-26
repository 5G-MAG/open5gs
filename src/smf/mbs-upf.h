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

#ifndef SMF_MBS_UPF_H
#define SMF_MBS_UPF_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The selection of the MB-UPF of an MBS session: TS 23.247 V19.3.0 clause 7.1.3: "The selection and reselection of the MB-UPF
 * are performed by the MB-SMF by considering MB-UPF deployment. For the local Broadcast/Multicast MBS session and location
 * dependent MBS session, the service area is taken into consideration for MB-UPF selection." */

/* The configuration `smf.mbUpf`: what each MB-UPF of the PFCP peers serves. Returns false, and logs why, when it is not
 * valid. */
bool smf_mbs_upf_parse_config(ogs_yaml_iter_t *iter);
void smf_mbs_upf_final(void);

/* A list of TAIs with plmn_id and tac, added to *\p area. \p name is that of the key, for the log. */
bool smf_mbs_parse_tai_list(ogs_yaml_iter_t *iter, const char *name, ogs_mbs_service_area_t **area);

/* The associated MB-UPF that suits the MBS session best, the next one in turn when several do; NULL when there is none.
 * \p failed is left out, NULL for none. */
ogs_pfcp_node_t *smf_mbs_select_upf(const smf_mbs_sess_t *mbs_sess, const ogs_pfcp_node_t *failed);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_UPF_H */
