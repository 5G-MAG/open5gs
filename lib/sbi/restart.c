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

static ogs_sbi_restart_cb_f restart_cb;

void ogs_sbi_restart_set_cb(ogs_sbi_restart_cb_f cb)
{
    restart_cb = cb;
}

void ogs_sbi_restart_check(
        ogs_sbi_nf_instance_t *nf_instance, ogs_time_t previous)
{
    ogs_assert(nf_instance);

    if (nf_instance->recovery_time <= previous)
        return;
    if (previous)
        ogs_warn("[%s] NF restarted [type:%s]", nf_instance->id,
                OpenAPI_nf_type_ToString(nf_instance->nf_type));
    if (restart_cb)
        restart_cb(nf_instance);
}
