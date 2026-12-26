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

#ifndef NEF_CONTEXT_H
#define NEF_CONTEXT_H

#include "ogs-sbi.h"
#include "ogs-app.h"

#include "nef-sm.h"

#ifdef __cplusplus
extern "C" {
#endif

extern int __nef_log_domain;

#undef OGS_LOG_DOMAIN
#define OGS_LOG_DOMAIN __nef_log_domain

void nef_context_init(void);
void nef_context_final(void);

int nef_context_parse_config(void);

/* init.c */
int nef_initialize(void);
void nef_terminate(void);

#ifdef __cplusplus
}
#endif

#endif /* NEF_CONTEXT_H */
