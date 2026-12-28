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

#ifndef OGS_SBI_AVAILABILITY_H
#define OGS_SBI_AVAILABILITY_H

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The requests that this instance does not take, by the "availability" section of "sbi": it is out of service, the consumer sends too many, or
 * another instance has what they are for. Without the section, nothing changes.
 */

int ogs_sbi_availability_parse_config(ogs_yaml_iter_t *parent);
void ogs_sbi_availability_final(void);

/* True if the request can be processed. Otherwise it has been answered. */
bool ogs_sbi_availability_admit(ogs_sbi_request_t *request, ogs_sbi_stream_t *stream);
/* An answer of this NF that says that it does not have what the request is for becomes a redirection */
void ogs_sbi_availability_redirect(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);

#ifdef __cplusplus
}
#endif

#endif /* OGS_SBI_AVAILABILITY_H */
