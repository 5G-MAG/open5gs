/*
 * Copyright (C) 2019,2020 by Sukchan Lee <acetcom@gmail.com>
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

#ifndef AMF_NMBSMF_HANDLER_H
#define AMF_NMBSMF_HANDLER_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * TS 23.247 cl.7.2.1.4 steps 6/7: the MB-SMF's own Nmbsmf_MBSSession_ContextUpdate response, completing
 * the Distribution Setup this AMF is holding open for \p mc_ctx's own gNB, or the Distribution Release of a
 * leaving node (cl.7.2.2.4 steps 5 to 7). Called with \p mc_ctx already
 * resolved and its transaction already removed by the caller (amf-sm.c), the same convention this file's
 * sibling amf_ue/amf_sess response handlers already use.
 */
void amf_nmbsmf_mbs_session_handle_context_update(
        amf_mbs_multicast_gnb_context_t *mc_ctx, ogs_sbi_message_t *message);

#ifdef __cplusplus
}
#endif

#endif /* AMF_NMBSMF_HANDLER_H */
