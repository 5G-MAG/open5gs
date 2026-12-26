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

#ifndef NEF_SBI_PATH_H
#define NEF_SBI_PATH_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

int nef_sbi_open(void);
void nef_sbi_close(void);

/*
 * The client for the authority of a URI, that is added if there is none; NULL
 * if the URI is not correct.
 */
ogs_sbi_client_t *nef_nf_client(const char *uri);
ogs_sbi_client_t *nef_af_client(const char *uri);

#ifdef __cplusplus
}
#endif

#endif /* NEF_SBI_PATH_H */
