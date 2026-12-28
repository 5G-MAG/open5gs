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

#ifndef OGS_SBI_RESOURCE_SCOPE_H
#define OGS_SBI_RESOURCE_SCOPE_H

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The resource/operation-level scopes of the APIs of MBS, that are asked for besides the name of the service (TS 29.500 V19.7.1 clause 6.7.3).
 */

/* The scopes, with a space between them, that the OpenAPI of the service has for the request; NULL if there are none, or it is not of MBS */
const char *ogs_sbi_resource_scope(const char *method, const char *uri);
/* The access token has all these scopes */
bool ogs_sbi_resource_scope_is_granted(const char *granted, const char *needed);
/* What each NF type can ask the NRF for, in the services of an NFProfile */
void ogs_sbi_resource_scope_set_allowed(cJSON *nf_profile);

#ifdef __cplusplus
}
#endif

#endif /* OGS_SBI_RESOURCE_SCOPE_H */
