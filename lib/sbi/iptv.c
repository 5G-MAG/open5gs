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

/* False if the member is there and is not an address of the family */
static bool parse_address(ogs_ip_t *ip, const cJSON *control, const char *name, int family)
{
    const cJSON *item = ogs_sbi_json_get(control, name);

    memset(ip, 0, sizeof(*ip));
    if (!item)
        return true;
    if (!cJSON_IsString(item) || inet_pton(family, item->valuestring, family == AF_INET ? (void *)&ip->addr : (void *)ip->addr6) != 1)
        return false;
    ip->ipv4 = family == AF_INET;
    ip->ipv6 = family == AF_INET6;
    ip->len = family == AF_INET ? OGS_IPV4_LEN : OGS_IPV6_LEN;
    return true;
}

static bool is_multicast(const ogs_ip_t *ip)
{
    return ip->ipv4 ? IN_MULTICAST(be32toh(ip->addr)) : ((const uint8_t *)ip->addr6)[0] == 0xff;
}

/* TS 29.522 V19.8.0 clause 5.9.2.3.3 */
bool ogs_sbi_multicast_access_control_parse(ogs_sbi_multicast_access_control_t *control, const cJSON *item)
{
    static const struct {
        int family;
        const char *group, *source;
    } families[] = {
        { AF_INET, "multicastV4Addr", "srcIpv4Addr" },
        { AF_INET6, "multicastV6Addr", "srcIpv6Addr" },
    };
    const char *status = ogs_sbi_json_get_string(item, "accStatus");
    int i;

    ogs_assert(control);

    memset(control, 0, sizeof(*control));
    if (!status)
        return false;
    control->status = OpenAPI_access_right_status_FromString((char *)status);
    for (i = 0; i < (int)OGS_ARRAY_SIZE(families); i++) {
        ogs_sbi_multicast_channel_t *channel = &control->channel[control->num_of_channel];

        if (!parse_address(&channel->group, item, families[i].group, families[i].family) ||
            !parse_address(&channel->source, item, families[i].source, families[i].family))
            return false;
        if (channel->group.len ? !is_multicast(&channel->group) : channel->source.len != 0)
            return false;
        if (channel->source.len && is_multicast(&channel->source))
            return false;
        if (channel->group.len)
            control->num_of_channel++;
    }
    return control->num_of_channel > 0;
}

bool ogs_sbi_multicast_access_controls_are_valid(const cJSON *map)
{
    ogs_sbi_multicast_access_control_t control;
    const cJSON *item = NULL;

    if (!cJSON_IsObject(map) || !cJSON_GetArraySize(map))
        return false;
    cJSON_ArrayForEach(item, map)
        if (!ogs_sbi_multicast_access_control_parse(&control, item))
            return false;
    return true;
}

bool ogs_sbi_snssai_parse(ogs_s_nssai_t *s_nssai, const cJSON *item)
{
    const cJSON *sst = ogs_sbi_json_get(item, "sst"), *sd = ogs_sbi_json_get(item, "sd");

    ogs_assert(s_nssai);

    if (!ogs_sbi_json_is_integer(sst, 0, 255))
        return false;
    if (sd && (!cJSON_IsString(sd) || strlen(sd->valuestring) != 6 || strspn(sd->valuestring, "0123456789abcdefABCDEF") != 6))
        return false;
    s_nssai->sst = sst->valuedouble;
    s_nssai->sd = ogs_s_nssai_sd_from_string(sd ? sd->valuestring : NULL);
    return true;
}
