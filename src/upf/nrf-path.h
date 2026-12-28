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

#ifndef UPF_NRF_PATH_H
#define UPF_NRF_PATH_H

#include "ogs-sbi.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The registration in the NRF of the UPF and of its MB-UPF, an NF of its own: TS 29.510 V19.8.0 clause 6.1.6.2.99,
 * collocatedNfInstances. It is optional, and without `upf.sbi` nothing of the SBI is set up.
 * [Not implemented] Jaime (UPV): the upfInfo of the UPF, optional: the SMF selects the UPFs by its configuration. */

/* `upf.sbi` and `upf.mbUpfInfo`. Logs why when they are not valid. */
int upf_nrf_init(void);
void upf_nrf_open(void);

/* An event of the SBI, that is not one of upf_event_t */
void upf_nrf_handle_event(ogs_event_t *e);

/* The deregistration, while the main loop runs, and then the end of the SBI */
void upf_nrf_deregister(void);
void upf_nrf_final(void);

#ifdef __cplusplus
}
#endif

#endif /* UPF_NRF_PATH_H */
