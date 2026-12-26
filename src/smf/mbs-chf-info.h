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

#ifndef SMF_MBS_CHF_INFO_H
#define SMF_MBS_CHF_INFO_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The information about an MBS session that its Charging Data Requests carry (TS 32.279 V19.0.0 tables 6.1.1.2-1 and
 * 6.2.1.3-1). Each one is NULL when the MB-SMF does not have it. */

/* Tenant Identifier: "can hold the identifier of the AF application identifier" */
char *smf_mbs_chf_tenant_identifier(const smf_mbs_sess_t *mbs_sess);
/* The QoS of the only QoS flow of the session */
OpenAPI_qos_data_t *smf_mbs_chf_qos(smf_mbs_sess_t *mbs_sess);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_CHF_INFO_H */
