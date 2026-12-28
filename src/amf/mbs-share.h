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

#ifndef AMF_MBS_SHARE_H
#define AMF_MBS_SHARE_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The broadcast MBS session contexts that the AMFs of an AMF set share, so that another one goes on with those of an AMF that fails
 * (TS 23.527 V19.5.0 clause 8.3.2.4).
 *
 * [Implementation-defined] Jaime (UPV): no clause says how they share them. It is a directory that all of them see
 * (amf.mbs.shared_contexts), with a file for each context: <mbsContextRef>.<NF Instance ID of its AMF>. An AMF takes a
 * context by giving the file its name, which only one of them can do.
 */

/* Whether the directory can be used */
bool amf_mbs_share_is_usable(const char *directory);
/* The contexts that this AMF had before it started are lost */
void amf_mbs_share_start(void);

/* Writes the context, unless another AMF has taken it. json is taken. */
void amf_mbs_share_write(amf_mbs_context_t *mbs_context, cJSON *json);
/* The context has ended */
void amf_mbs_share_remove(amf_mbs_context_t *mbs_context);
/* Another AMF has taken the context */
bool amf_mbs_share_is_lost(const amf_mbs_context_t *mbs_context);

/* Calls take for each context of the AMF owner; it may take it */
void amf_mbs_share_for_each_of(const char *owner, void (*take)(const char *owner, const char *mbs_context_ref, const cJSON *json));
/* The context is that of owner, or of any AMF if it is NULL. Returns false if there is none any more. */
bool amf_mbs_share_take(amf_mbs_context_t *mbs_context, const char *owner);

#ifdef __cplusplus
}
#endif

#endif /* AMF_MBS_SHARE_H */
