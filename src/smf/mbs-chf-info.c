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

#include "mbs-chf-info.h"

char *smf_mbs_chf_tenant_identifier(const smf_mbs_sess_t *mbs_sess)
{
    cJSON *json = mbs_sess->mbs_serv_info_json ? cJSON_Parse(mbs_sess->mbs_serv_info_json) : NULL;
    cJSON *id = cJSON_GetObjectItemCaseSensitive(json, "afAppId");
    char *tenant = cJSON_IsString(id) ? ogs_strdup(id->valuestring) : NULL;

    cJSON_Delete(json);
    return tenant;
}

/* [Implementation-defined] Jaime (UPV): only of a session with one QoS flow. The usage is that of the whole session (one
 * rating group), and the QoS Information of its container holds one QoS. */
OpenAPI_qos_data_t *smf_mbs_chf_qos(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_qos_flow_t *flow = ogs_list_first(&mbs_sess->mbs_qos_flow_list);
    OpenAPI_qos_data_t *qos = NULL;

    if (!flow || ogs_list_next(flow))
        return NULL;

    qos = ogs_calloc(1, sizeof(*qos));
    ogs_assert(qos);
    qos->qos_id = ogs_msprintf("%u", flow->qfi);
    qos->is__5qi = true;
    qos->_5qi = flow->five_qi;
    if (flow->gbr) {
        qos->maxbr_dl = ogs_sbi_bitrate_to_string(flow->mfbr, OGS_SBI_BITRATE_BPS);
        qos->gbr_dl = ogs_sbi_bitrate_to_string(flow->gfbr, OGS_SBI_BITRATE_BPS);
    }
    if (flow->arp_present)
        qos->arp = OpenAPI_arp_create(flow->arp_priority_level,
                flow->arp_may_preempt ? OpenAPI_preemption_capability_MAY_PREEMPT :
                    OpenAPI_preemption_capability_NOT_PREEMPT,
                flow->arp_preemptable ? OpenAPI_preemption_vulnerability_PREEMPTABLE :
                    OpenAPI_preemption_vulnerability_NOT_PREEMPTABLE);
    if (flow->priority_level) {
        qos->is_priority_level = true;
        qos->priority_level = flow->priority_level;
    }
    return qos;
}
