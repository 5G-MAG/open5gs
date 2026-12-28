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

#ifndef SMF_MBS_CONFIG_H
#define SMF_MBS_CONFIG_H

#include "ogs-app.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The values of the keys of the MBS configuration. When \p value, that can be NULL, is not one, they return false and the
 * result stays as it was. */

/* A decimal number of \p min to \p max, neither negative */
bool smf_mbs_config_number(const char *value, int min, int max, int *number);
/* true or false */
bool smf_mbs_config_bool(const char *value, bool *on);

/* Whether it is an apiRoot without a path of its own: http(s)://authority */
bool smf_mbs_config_is_api_root(const char *value);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_CONFIG_H */
