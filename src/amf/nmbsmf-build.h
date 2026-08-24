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

#ifndef AMF_NMBSMF_BUILD_H
#define AMF_NMBSMF_BUILD_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * TS 29.532 V18.6.0, Nmbsmf_MBSSession ContextUpdate (POST /mbs-sessions/contexts/update), realizing
 * TS 23.247 cl.7.2.1.4 step 3 ("the AMF ... invokes Nmbsmf_MBSSession_ContextUpdate request"). \p context
 * is the amf_mbs_multicast_gnb_context_t this call is for (its own tmgi/has_area_session_id/
 * area_session_id fields are read directly); \p data is unused (matches ogs_sbi_build_f).
 */
ogs_sbi_request_t *amf_nmbsmf_mbs_session_build_context_update(void *context, void *data);

#ifdef __cplusplus
}
#endif

#endif /* AMF_NMBSMF_BUILD_H */
