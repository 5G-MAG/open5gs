/*
 * Copyright (C) 2026 by 5G-MAG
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
 * GNU Affero General Public License for more details.
 *
 * You should have received a copy of the GNU Affero General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#ifndef UPF_SBI_PATH_H
#define UPF_SBI_PATH_H

#include "ogs-sbi.h"
#include "event.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The UPF registers at the NRF when it is configured with one (upf.sbi.client.nrf). It registers its own NF instance, and
 * the MB-UPF collocated with it as an NF instance of its own when upf.mbs.info gives the MbUpfInfo.
 *
 * upf_sbi_build_nf_instances() builds the two NF instances; upf_sbi_mbs_nf_instance() is the MB-UPF one, NULL when there is
 * none. upf_sbi_open() builds them and starts their registration; it does nothing without an NRF.
 */
void upf_sbi_build_nf_instances(void);
ogs_sbi_nf_instance_t *upf_sbi_mbs_nf_instance(void);
int upf_sbi_open(void);
void upf_sbi_close(void);

/* The response of the NRF and the timers of the NF instances, as events of the SBI library */
void upf_sbi_handle_client_event(ogs_event_t *e);
void upf_sbi_handle_timer_event(ogs_event_t *e);

#ifdef __cplusplus
}
#endif

#endif /* UPF_SBI_PATH_H */
