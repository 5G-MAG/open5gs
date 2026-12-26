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

OpenAPI_nf_identification_t *smf_mbs_chf_nf_consumer(void)
{
    ogs_sbi_nf_instance_t *self = ogs_sbi_self()->collocated_instance ?
        ogs_sbi_self()->collocated_instance : ogs_sbi_self()->nf_instance;
    ogs_sbi_nf_instance_t *smf = ogs_sbi_self()->nf_instance;
    char *ipv4 = NULL, *ipv6 = NULL;

    ogs_assert(self);
    ogs_assert(smf);
    /* the PLMN and the addresses are those of the process */
    if (smf->num_of_ipv4)
        ipv4 = ogs_ipstrdup(smf->ipv4[0]);
    if (smf->num_of_ipv6)
        ipv6 = ogs_ipstrdup(smf->ipv6[0]);
    return OpenAPI_nf_identification_create(ogs_strdup(self->id), ipv4, ipv6,
            smf->num_of_plmn_id > 0 ? ogs_sbi_build_plmn_id(&smf->plmn_id[0]) : NULL,
            OpenAPI_node_functionality_MB_SMF, smf->fqdn ? ogs_strdup(smf->fqdn) : NULL);
}

char *smf_mbs_chf_tenant_identifier(const smf_mbs_sess_t *mbs_sess)
{
    cJSON *json = mbs_sess->mbs_serv_info_json ? cJSON_Parse(mbs_sess->mbs_serv_info_json) : NULL;
    cJSON *id = cJSON_GetObjectItemCaseSensitive(json, "afAppId");
    char *tenant = cJSON_IsString(id) ? ogs_strdup(id->valuestring) : NULL;

    cJSON_Delete(json);
    return tenant;
}

static bool is_listed(const OpenAPI_list_t *ran_ids, const char *ran_id)
{
    OpenAPI_lnode_t *node = NULL;

    OpenAPI_list_for_each(ran_ids, node)
        if (strcmp(node->data, ran_id) == 0)
            return true;
    return false;
}

/* The NG-RAN nodes with a DL tunnel or with the shared delivery of the session, each one once */
static OpenAPI_list_t *ran_nodes(smf_mbs_sess_t *mbs_sess)
{
    OpenAPI_list_t *ran_ids = OpenAPI_list_create(), *nodes = OpenAPI_list_create();
    OpenAPI_lnode_t *node = NULL;
    smf_mbs_dl_tunnel_t *tunnel = NULL;
    smf_mbs_shared_node_t *shared = NULL;

    ogs_list_for_each(&mbs_sess->dl_tunnel_list, tunnel)
        if (tunnel->ran_id && !is_listed(ran_ids, tunnel->ran_id))
            OpenAPI_list_add(ran_ids, tunnel->ran_id);
    ogs_list_for_each(&mbs_sess->shared_node_list, shared)
        if (shared->ran_id && !is_listed(ran_ids, shared->ran_id))
            OpenAPI_list_add(ran_ids, shared->ran_id);

    OpenAPI_list_for_each(ran_ids, node) {
        cJSON *json = cJSON_Parse(node->data);
        OpenAPI_global_ran_node_id_t *ran = json ? OpenAPI_global_ran_node_id_parseFromJSON(json) : NULL;

        cJSON_Delete(json);
        if (ran)
            OpenAPI_list_add(nodes, ran);
    }
    OpenAPI_list_free(ran_ids);
    if (nodes->count == 0) {
        OpenAPI_list_free(nodes);
        return NULL;
    }
    return nodes;
}

OpenAPI_service_area_t *smf_mbs_chf_service_area(smf_mbs_sess_t *mbs_sess)
{
    OpenAPI_list_t *nodes = NULL;

    if (mbs_sess->mbs_service_area)
        return OpenAPI_service_area_create(false, ogs_sbi_build_mbs_service_area(mbs_sess->mbs_service_area), NULL, NULL);
    nodes = ran_nodes(mbs_sess);
    return nodes ? OpenAPI_service_area_create(false, NULL, NULL, nodes) : NULL;
}

/* [Implementation-defined] Jaime (UPV): the first AMF that serves the session. TS 32.279 V19.0.0 table 6.2.1.2-1 says that
 * the Serving Network Function ID "may have multiple occurrences", but the type of TS 32.291 V19.7.0 clause 6.1.6.2.14.6 has
 * room for one. */
OpenAPI_serving_network_function_id_t *smf_mbs_chf_serving_amf(smf_mbs_sess_t *mbs_sess)
{
    const char *id = NULL;
    smf_mbs_amf_t *amf = NULL;
    smf_mbs_shared_node_t *shared = ogs_list_first(&mbs_sess->shared_node_list);
    ogs_sbi_nf_instance_t *nf_instance = NULL;
    ogs_sbi_nf_info_t *nf_info = NULL;
    OpenAPI_plmn_id_t *plmn = NULL;
    char *amf_id = NULL;

    ogs_list_for_each(&mbs_sess->amf_list, amf)
        if (!id && amf->nf_instance_id)
            id = amf->nf_instance_id;
    if (!id && shared)
        id = shared->amf_instance_id;
    if (!id)
        return NULL;

    nf_instance = ogs_sbi_nf_instance_find((char *)id);
    if (nf_instance)
        nf_info = ogs_sbi_nf_info_find(&nf_instance->nf_info_list, OpenAPI_nf_type_AMF);
    if (nf_info && nf_info->amf.num_of_guami) {
        plmn = ogs_sbi_build_plmn_id(&nf_info->amf.guami[0].plmn_id);
        amf_id = ogs_amf_id_to_string(&nf_info->amf.guami[0].amf_id);
    }
    return OpenAPI_serving_network_function_id_create(
            OpenAPI_nf_identification_create(ogs_strdup(id), NULL, NULL, plmn, OpenAPI_node_functionality_AMF, NULL), amf_id);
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
