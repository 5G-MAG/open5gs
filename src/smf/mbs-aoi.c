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

#include "mbs-aoi.h"

bool smf_mbs_sess_is_local(const smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    return !mbs_sess->location_dependent && mbs_sess->mbs_service_area &&
        !smf_mbs_service_area_is_empty(mbs_sess->mbs_service_area);
}

bool smf_mbs_sess_covers_location(const smf_mbs_sess_t *mbs_sess, const ogs_5gs_tai_t *tai, const ogs_nr_cgi_t *cgi)
{
    ogs_assert(mbs_sess);
    ogs_assert(tai);
    ogs_assert(cgi);

    return smf_mbs_service_area_covers(mbs_sess->mbs_service_area, tai, cgi);
}
