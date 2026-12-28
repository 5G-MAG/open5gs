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

#ifndef SMF_MBS_UPF_NRF_H
#define SMF_MBS_UPF_NRF_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* What the NRF knows of the MB-UPFs, by TS 23.247 V19.3.0 clause 7.1.3: “The MB-UPF selection functionality in the MB-SMF may
 * optionally utilize the NRF to discover MB-UPF instance(s) which is similar with UPF selection with NRF defined in the TS 23.501 [5] clause
 * 6.3.3.2.” The MB-SMF subscribes to them (TS 23.502 V19.10.0 clause 4.17.6.2) and sets up the PFCP association with each one. */

/* The configuration `smf.mbUpfDiscovery`. Returns false, and logs why, when it is not valid. */
bool smf_mbs_upf_nrf_parse_config(ogs_yaml_iter_t *iter);
bool smf_mbs_upf_nrf_enabled(void);
void smf_mbs_upf_nrf_open(void);
void smf_mbs_upf_nrf_final(void);

/* The NF instances may have changed: the MB-UPFs that are new become PFCP peers */
void smf_mbs_upf_nrf_sync(void);

/* A PFCP peer that comes only from the NRF. It serves no PDU session. */
bool smf_mbs_upf_nrf_is_learnt(const ogs_pfcp_node_t *node);
/* Whether the PFCP association is to be tried: not that of an MB-UPF that left the NRF */
bool smf_mbs_upf_nrf_is_to_associate(const ogs_pfcp_node_t *node);

/* The NF instance of the MB-UPF, NULL when the NRF has none with an address of \p node */
ogs_sbi_nf_instance_t *smf_mbs_upf_nrf_find(const ogs_pfcp_node_t *node);

/* Whether it can be selected for the S-NSSAI and the DNN of the MBS session, and with \p tai for it. \p priority, NULL for not
 * needed, is lower the sooner it is to be selected. */
bool smf_mbs_upf_nrf_serves(ogs_sbi_nf_instance_t *nf_instance, const smf_mbs_sess_t *mbs_sess, const ogs_5gs_tai_t *tai,
        uint32_t *priority);

/* The TAIs that it serves for the MBS session, one by one. Returns false when they are not limited, or cannot be listed. */
bool smf_mbs_upf_nrf_for_each_tai(ogs_sbi_nf_instance_t *nf_instance, const smf_mbs_sess_t *mbs_sess,
        void (*found)(void *data, const ogs_5gs_tai_t *tai), void *data);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_UPF_NRF_H */
