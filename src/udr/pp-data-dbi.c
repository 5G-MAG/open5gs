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

#include "pp-data.h"

static int dbi_read(void *ctx, const char *ue_id, char **json)
{
    int rv = ogs_dbi_pp_data_read(ue_id, json);

    return rv == OGS_OK ? UDR_PP_DATA_OK : rv == OGS_DONE ? UDR_PP_DATA_NOT_FOUND : UDR_PP_DATA_ERROR;
}

static int dbi_write(void *ctx, const char *ue_id, const char *json)
{
    int rv = ogs_dbi_pp_data_write(ue_id, json);

    return rv == OGS_OK ? UDR_PP_DATA_OK : rv == OGS_DONE ? UDR_PP_DATA_NOT_FOUND : UDR_PP_DATA_ERROR;
}

static udr_pp_data_store_t dbi_store = { NULL, dbi_read, dbi_write };

udr_pp_data_store_t *udr_pp_data_store_dbi(void)
{
    return &dbi_store;
}
