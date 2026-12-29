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

#ifndef PCF_IPTV_SBI_H
#define PCF_IPTV_SBI_H

#include "ogs-sbi.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The exchanges of the IPTV service with the UDR that no SM policy association waits for (TS 29.519 V19.9.0 clauses 6.2.13 and 6.2.2):
 * the subscription to the changes of the IPTV configurations that is made again after a failure, and the configurations that are
 * fetched again for a session that had no subscription when it was established. The exchange of the establishment is that of
 * src/pcf/nudr-handler.c, on the stream of the creation of the association.
 */

/* The type of the SBI objects of these exchanges, outside of ogs_sbi_obj_type_e as the one of src/pcf/mbs-sbi.h is */
#define PCF_IPTV_SBI_OBJ_TYPE ((ogs_sbi_obj_type_e)(OGS_SBI_OBJ_TOP + 2))

/* The number of times that the configurations of one session are fetched again before the PCF gives up until the next subscription */
#define PCF_IPTV_REFRESH_TRIES  5

void pcf_iptv_sbi_init(void);
void pcf_iptv_sbi_final(void);

/* The subscription failed while an association was established (pcf_iptv_subs_failed() was called): the PCF asks again after a wait */
void pcf_iptv_sbi_subs_failed(void);

/* The subscription is active (pcf_iptv_subs_done() was called): no new attempt is made, and the sessions that no subscription covered are fetched again */
void pcf_iptv_sbi_subs_done(void);

/* The events of the exchanges (pcf-sm.c): the NRF found no UDR, the UDR answered, the answer did not come in time, or a wait is over */
void pcf_iptv_ex_handle_discovered(ogs_sbi_xact_t *xact, bool found);
void pcf_iptv_ex_handle_response(ogs_sbi_xact_t *xact, ogs_sbi_message_t *recvmsg);
void pcf_iptv_ex_handle_timeout(ogs_sbi_xact_t *xact);
void pcf_iptv_ex_handle_retry(ogs_pool_id_t ex_id);

#ifdef __cplusplus
}
#endif

#endif /* PCF_IPTV_SBI_H */
