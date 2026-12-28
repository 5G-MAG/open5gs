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

#include "ogs-sbi.h"

/* === Selection by priority and capacity === */

static bool is_better(
        const ogs_sbi_candidate_t *a, const ogs_sbi_candidate_t *b)
{
    if (a->priority != b->priority)
        return a->priority < b->priority;
    return a->info_priority < b->info_priority;
}

/*
 * TS 29.510 V19.8.0 clause 6.2.6.2.3: “The priority and capacity attributes
 * shall be used for NF selection in the same way that priority and weight are
 * used for server selection as defined in IETF RFC 2782 [23].”
 */
void *ogs_sbi_candidate_select(
        const ogs_sbi_candidate_t *candidates, int num, uint32_t random)
{
    const ogs_sbi_candidate_t *best = NULL;
    uint64_t sum = 0, target, running = 0;
    int i, num_of_zero = 0, zero;

    for (i = 0; i < num; i++)
        if (!best || is_better(&candidates[i], best))
            best = &candidates[i];
    if (!best)
        return NULL;

    for (i = 0; i < num; i++) {
        if (is_better(best, &candidates[i]))
            continue;
        sum += candidates[i].capacity;
        if (!candidates[i].capacity)
            num_of_zero++;
    }

    target = random % (sum + 1);
    if (target == 0 && num_of_zero) {
        zero = (random / (sum + 1)) % num_of_zero;
        for (i = 0; i < num; i++)
            if (!is_better(best, &candidates[i]) &&
                !candidates[i].capacity && zero-- == 0)
                return candidates[i].item;
    }
    for (i = 0; i < num; i++) {
        if (is_better(best, &candidates[i]) || !candidates[i].capacity)
            continue;
        running += candidates[i].capacity;
        if (running >= target)
            return candidates[i].item;
    }
    ogs_assert_if_reached();
    return NULL;
}

static int info_priority(ogs_sbi_nf_instance_t *nf_instance,
        const ogs_sbi_discovery_option_t *discovery_option, int priority);

/*
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “Priority in the nfServiceList has
 * precedence over the priority in this attribute (NOTE 4). Priority in xxxInfo
 * parameter shall only be used to determine the relative priority among NF
 * instances with the same priority at NFProfile/NFService.”
 */
void ogs_sbi_candidate_from_nf_instance(ogs_sbi_candidate_t *candidate,
        ogs_sbi_nf_instance_t *nf_instance,
        const ogs_sbi_discovery_option_t *discovery_option)
{
    ogs_sbi_nf_service_t *nf_service = NULL;
    int i, num = discovery_option ? discovery_option->num_of_service_names : 0;
    bool found = false;

    ogs_assert(candidate);
    ogs_assert(nf_instance);

    candidate->item = nf_instance;
    candidate->priority = nf_instance->priority;
    candidate->capacity = nf_instance->capacity;

    ogs_list_for_each(&nf_instance->nf_service_list, nf_service) {
        for (i = 0; i < num; i++)
            if (discovery_option->service_names[i] == nf_service->name)
                break;
        if (i == num)
            continue;
        if (!found || nf_service->priority < candidate->priority) {
            candidate->priority = nf_service->priority;
            candidate->capacity = nf_service->capacity;
        } else if (nf_service->priority == candidate->priority)
            candidate->capacity += nf_service->capacity;
        found = true;
    }

    candidate->info_priority = discovery_option ? info_priority(
            nf_instance, discovery_option, candidate->priority) :
        candidate->priority;
}

/*
 * The best one of the xxxInfo that match the query. TS 29.510 V19.8.0 clause
 * 6.1.6.2.12: “Absence of this attribute equals to having the same smfInfo
 * priority as the priority defined at NFProfile/NFService level. (NOTE 2)”
 */
static int info_priority(ogs_sbi_nf_instance_t *nf_instance,
        const ogs_sbi_discovery_option_t *discovery_option, int priority)
{
    ogs_sbi_nf_info_t *nf_info = NULL;
    bool found = false;
    int best = priority;

    ogs_list_for_each(&nf_instance->nf_info_list, nf_info) {
        int value = priority;

        if (nf_info->nf_type == OpenAPI_nf_type_SMF) {
            if (!ogs_sbi_smf_info_is_matched(&nf_info->smf, discovery_option))
                continue;
            if (nf_info->smf.is_priority)
                value = nf_info->smf.priority;
        } else if (nf_info->nf_type == OpenAPI_nf_type_MB_UPF) {
            if (!ogs_sbi_mb_upf_info_is_matched(
                        nf_info->mb_upf.info, discovery_option))
                continue;
            if (nf_info->mb_upf.info->is_priority)
                value = nf_info->mb_upf.info->priority;
        }
        if (!found || value < best)
            best = value;
        found = true;
    }
    return best;
}

ogs_sbi_nf_service_t *ogs_sbi_nf_service_select(
        ogs_sbi_nf_instance_t *nf_instance,
        OpenAPI_service_name_e service_name, const char *version)
{
    ogs_sbi_candidate_t *candidates = NULL;
    ogs_sbi_nf_service_t *nf_service = NULL;
    int i, num = 0;

    ogs_assert(nf_instance);
    ogs_assert(service_name);

    i = ogs_list_count(&nf_instance->nf_service_list);
    if (!i)
        return NULL;
    candidates = ogs_calloc(i, sizeof(*candidates));
    ogs_assert(candidates);

    ogs_list_for_each(&nf_instance->nf_service_list, nf_service) {
        if (nf_service->name != service_name || !nf_service->client)
            continue;
        for (i = 0; version && i < nf_service->num_of_version; i++)
            if (!strcmp(nf_service->version[i].in_uri, version))
                break;
        if (version && i == nf_service->num_of_version)
            continue;
        candidates[num].item = nf_service;
        candidates[num].priority = nf_service->priority;
        candidates[num].capacity = nf_service->capacity;
        num++;
    }

    /*
     * [Implementation-defined] Jaime (UPV): the requests for what the NF
     * instance has already go to the same service instance as the one that
     * created it, so the random number is one for each NF instance.
     */
    nf_service = ogs_sbi_candidate_select(candidates, num, nf_instance->lot);
    ogs_free(candidates);
    return nf_service;
}
