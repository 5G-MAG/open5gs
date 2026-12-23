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

#include "mbs-group.h"

/*
 * The store of the 5G MBS groups in the "mbs_groups" collection of the database (assumption A-D7), a thin layer over
 * lib/dbi/mbs-group.c that gives its results the codes of udr_mbs_group_store_t.
 */

static int result(int rv)
{
    if (rv == OGS_OK) return UDR_MBS_GROUP_OK;
    if (rv == OGS_DONE) return UDR_MBS_GROUP_NOT_FOUND;
    return UDR_MBS_GROUP_ERROR;
}

static int dbi_create(void *ctx, const udr_mbs_group_t *group)
{
    int rv = ogs_dbi_mbs_group_create(group);

    if (rv == OGS_DONE) return UDR_MBS_GROUP_EXISTS;
    return result(rv);
}

static int dbi_read(void *ctx, const char *ext_group_id, udr_mbs_group_t *group)
{
    return result(ogs_dbi_mbs_group_read(ext_group_id, group));
}

static int dbi_update(void *ctx, const udr_mbs_group_t *group)
{
    return result(ogs_dbi_mbs_group_update(group));
}

static int dbi_remove(void *ctx, const char *ext_group_id)
{
    return result(ogs_dbi_mbs_group_remove(ext_group_id));
}

static int dbi_query(void *ctx, char *const *gpsi, int num_of_gpsi, char *const *internal_group_id, int num_of_internal,
        udr_mbs_group_list_t *list)
{
    return result(ogs_dbi_mbs_group_query(gpsi, num_of_gpsi, internal_group_id, num_of_internal, list));
}

udr_mbs_group_store_t *udr_mbs_group_store_dbi(void)
{
    static udr_mbs_group_store_t store = {
        NULL, dbi_create, dbi_read, dbi_update, dbi_remove, dbi_query
    };

    return &store;
}
