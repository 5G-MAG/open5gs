/*
 * Copyright (C) 2019-2025 by Sukchan Lee <acetcom@gmail.com>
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

#ifndef PCF_NUDR_HANDLER_H
#define PCF_NUDR_HANDLER_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

bool pcf_nudr_dr_handle_query_am_data(
    pcf_ue_am_t *pcf_ue_am,
    ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);

bool pcf_nudr_dr_handle_query_sm_data(
    pcf_sess_t *sess, ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);

/* The answer of the UDR to a query of the IPTV Configurations while the SM policy association is established */
bool pcf_nudr_dr_handle_query_iptv_config(
    pcf_sess_t *sess, ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);

/* The answer of the UDR to the subscription to the changes of the IPTV configurations */
bool pcf_nudr_dr_handle_subscribe_iptv_config(
    pcf_sess_t *sess, ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);

/* The decision that tells the SMF of the rules of a session after they changed: those that are new or changed, and the removal of those that went
 * (\p old has the rules that the session had) */
void pcf_nudr_dr_send_iptv_change(pcf_sess_t *sess, const pcf_iptv_rules_t *old);

/* The notification of the UDR that IPTV configurations changed (TS 29.519 V19.9.0 clause 6.3.4): answers 204 and tells the SMF of each
 * PDU session whose Multicast Access Control rules changed */
bool pcf_nudr_dr_handle_application_data_notify(
    ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);

#ifdef __cplusplus
}
#endif

#endif /* PCF_NUDR_HANDLER_H */
