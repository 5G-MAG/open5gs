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

#ifndef UDR_IPTV_YAML_H
#define UDR_IPTV_YAML_H

#include "ogs-core.h"
#include "ogs-app.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The udr.iptvConfigData section of udr.yaml: the IPTV configurations that the operator provisions, put into the IPTV
 * configuration data that the UDR holds (iptv-config.h) as a PUT of each would. See configs/open5gs/udr.yaml.in.
 */
int udr_iptv_config_parse_config(ogs_yaml_iter_t *parent);

/* The current element of \p parent as JSON; the one number of the data types is the sst of an S-NSSAI. NULL when the element is
 * not a mapping, a list or a scalar. The sections of udr.yaml that hold data types read their entries with it. */
cJSON *udr_yaml_to_json(ogs_yaml_iter_t *parent, const char *key);

#ifdef __cplusplus
}
#endif

#endif /* UDR_IPTV_YAML_H */
