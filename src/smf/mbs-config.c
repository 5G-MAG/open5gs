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

#include "mbs-config.h"

bool smf_mbs_config_number(const char *value, int min, int max, int *number)
{
    char *end = NULL;
    long parsed;

    if (!value || *value < '0' || *value > '9')
        return false;
    parsed = strtol(value, &end, 10);
    if (*end || parsed < min || parsed > max)
        return false;
    *number = parsed;
    return true;
}

bool smf_mbs_config_bool(const char *value, bool *on)
{
    if (!value || (strcmp(value, "true") && strcmp(value, "false")))
        return false;
    *on = strcmp(value, "true") == 0;
    return true;
}

bool smf_mbs_config_is_api_root(const char *value)
{
    const char *authority = !value ? NULL : !strncmp(value, "http://", 7) ? value + 7 :
        !strncmp(value, "https://", 8) ? value + 8 : NULL;

    return authority && *authority && !strpbrk(authority, "/?# ");
}
