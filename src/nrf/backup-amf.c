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


#include "backup-amf.h"

/* === The GUAMIs of the AMFs that de-registered === */

#define MAX_NUM_OF_REMOVED 1024

typedef struct removed_guami_s {
    ogs_lnode_t lnode;
    ogs_guami_t guami;
} removed_guami_t;

static OGS_LIST(removed_list);

static void forget(removed_guami_t *removed);
static removed_guami_t *find(const ogs_guami_t *guami);

void nrf_backup_amf_left(ogs_sbi_nf_instance_t *nf_instance, bool is_planned)
{
    ogs_sbi_nf_info_t *nf_info = NULL;
    removed_guami_t *removed = NULL;
    int i;

    ogs_assert(nf_instance);

    ogs_list_for_each(&nf_instance->nf_info_list, nf_info) {
        if (nf_info->nf_type != OpenAPI_nf_type_AMF)
            continue;
        for (i = 0; i < nf_info->amf.num_of_guami; i++) {
            removed = find(&nf_info->amf.guami[i]);
            if (removed)
                forget(removed);
            if (!is_planned)
                continue;
            if (ogs_list_count(&removed_list) == MAX_NUM_OF_REMOVED)
                forget(ogs_list_first(&removed_list));
            removed = ogs_calloc(1, sizeof(*removed));
            ogs_assert(removed);
            removed->guami = nf_info->amf.guami[i];
            ogs_list_add(&removed_list, removed);
        }
    }
}

static void forget(removed_guami_t *removed)
{
    ogs_list_remove(&removed_list, removed);
    ogs_free(removed);
}

static removed_guami_t *find(const ogs_guami_t *guami)
{
    removed_guami_t *removed = NULL;

    ogs_list_for_each(&removed_list, removed)
        if (!memcmp(&removed->guami.amf_id,
                    &guami->amf_id, sizeof(ogs_amf_id_t)) &&
            !memcmp(&removed->guami.plmn_id,
                    &guami->plmn_id, OGS_PLMN_ID_LEN))
            return removed;
    return NULL;
}

/*
 * [Implementation-defined] Jaime (UPV): an AMF that is not there and did not
 * de-register has failed. That is also so for the NRF after it restarts.
 */
ogs_sbi_backup_e nrf_backup_amf_of(const ogs_guami_t *guami)
{
    ogs_assert(guami);
    return find(guami) ?
        OGS_SBI_BACKUP_FOR_REMOVAL : OGS_SBI_BACKUP_FOR_FAILURE;
}

void nrf_backup_amf_final(void)
{
    removed_guami_t *removed = NULL, *next = NULL;

    ogs_list_for_each_safe(&removed_list, next, removed)
        forget(removed);
}
