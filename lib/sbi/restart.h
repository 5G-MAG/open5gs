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

#ifndef OGS_SBI_RESTART_H
#define OGS_SBI_RESTART_H

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The other NF of this instance started at nf_instance->recovery_time.
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “A requester NF may consider that all the
 * resources created in the NF before the NF recovery time have been lost.”
 *
 * It is also called for an NF that was not known until now, since it can be one
 * that was forgotten: what was created after that time is not lost.
 */
typedef void (*ogs_sbi_restart_cb_f)(ogs_sbi_nf_instance_t *nf_instance);

void ogs_sbi_restart_set_cb(ogs_sbi_restart_cb_f cb);

/* The NF profile has just been taken; previous is the recovery time before it */
void ogs_sbi_restart_check(
        ogs_sbi_nf_instance_t *nf_instance, ogs_time_t previous);

#ifdef __cplusplus
}
#endif

#endif /* OGS_SBI_RESTART_H */
