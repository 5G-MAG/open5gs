/*
 * Copyright (C) 2019 by Sukchan Lee <acetcom@gmail.com>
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

#ifndef OGS_PFCP_H
#define OGS_PFCP_H

#include "pfcp/pfcp-config.h"

#include "gtp/ogs-gtp.h"

#define OGS_PFCP_UDP_PORT               8805

/* [Implementation-defined] Jaime (UPV): the PDRs that a PFCP session may have, for which no limit is given.
 * TS 29.244 V19.6.0 table 7.5.2.1-1: “Several IEs with the same IE type may be present to represent multiple PDRs.” Each PCC rule of IPTV takes two. */
#define OGS_MAX_NUM_OF_PDR              32
/* the PDRs that there are for each PFCP session, in the pool that they all share */
#define OGS_POOL_NUM_OF_PDR             16
#define OGS_MAX_NUM_OF_FAR              16
#define OGS_MAX_NUM_OF_URR              16
#define OGS_MAX_NUM_OF_QER              16
#define OGS_MAX_NUM_OF_BAR              1

#define OGS_PFCP_INSIDE

#include "pfcp/message.h"
#include "pfcp/types.h"
#include "pfcp/conv.h"
#include "pfcp/mbs.h"
#include "pfcp/ip-multicast.h"
#include "pfcp/context.h"
#include "pfcp/rule-match.h"
#include "pfcp/build.h"
#include "pfcp/path.h"
#include "pfcp/xact.h"
#include "pfcp/handler.h"
#include "pfcp/util.h"

#ifdef __cplusplus
extern "C" {
#endif

#undef OGS_PFCP_INSIDE

extern int __ogs_pfcp_domain;

#undef OGS_LOG_DOMAIN
#define OGS_LOG_DOMAIN __ogs_pfcp_domain

#ifdef __cplusplus
}
#endif

#endif /* OGS_PFCP_H */
