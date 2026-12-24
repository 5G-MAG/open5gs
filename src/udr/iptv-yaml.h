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

#ifdef __cplusplus
}
#endif

#endif /* UDR_IPTV_YAML_H */
