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

#if !defined(OGS_SBI_INSIDE) && !defined(OGS_SBI_COMPILATION)
#error "This header cannot be included directly."
#endif

#ifndef OGS_SBI_IPTV_H
#define OGS_SBI_IPTV_H

#ifdef __cplusplus
extern "C" {
#endif

/* What the NEF, the UDR and the PCF share about the IPTV configuration data, that they handle as JSON */

/* A multicast group with a source, or with any if source.len is 0 */
typedef struct ogs_sbi_multicast_channel_s {
    ogs_ip_t group;
    ogs_ip_t source;
} ogs_sbi_multicast_channel_t;

/* MulticastAccessControl: it can have an IPv4 channel and an IPv6 one */
typedef struct ogs_sbi_multicast_access_control_s {
    int num_of_channel;
    ogs_sbi_multicast_channel_t channel[2];
    OpenAPI_access_right_status_e status;       /* NULL if it is a value that is not known */
} ogs_sbi_multicast_access_control_t;

/* False if it is not a valid one */
bool ogs_sbi_multicast_access_control_parse(ogs_sbi_multicast_access_control_t *control, const cJSON *item);
/* multiAccCtrls: a map with at least one, and all are valid */
bool ogs_sbi_multicast_access_controls_are_valid(const cJSON *map);

bool ogs_sbi_snssai_parse(ogs_s_nssai_t *s_nssai, const cJSON *item);

#ifdef __cplusplus
}
#endif

#endif /* OGS_SBI_IPTV_H */
