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

#ifndef NEF_MBS_TMGI_H
#define NEF_MBS_TMGI_H

#include "txn.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The TMGIs that the NEF got for the AFs: Nnef_MBSTMGI, and the sessions whose creation asks for one. */

typedef struct nef_tmgi_s {
    ogs_lnode_t lnode;
    ogs_pool_id_t id;

    cJSON *tmgi;
    char *af_id;
    char *mb_smf_id;            /* that gave it; NULL if it is not known */
    char *notification_uri;     /* NULL if the AF gave none */
    ogs_time_t expiration_time;
    ogs_timer_t *t_expiry;
} nef_tmgi_t;

void nef_tmgi_init(void);
void nef_tmgi_final(void);

/* NULL if the NEF does not know it, or without a TMGI */
nef_tmgi_t *nef_tmgi_find(const cJSON *tmgi);
/* The TMGI is new, or it has another expiration time */
void nef_tmgi_store(const cJSON *tmgi, const char *af_id,
        const char *mb_smf_id, const char *notification_uri,
        const char *expiration_time);
void nef_tmgi_forget(const cJSON *tmgi);

bool nef_tmgi_is_equal(const cJSON *a, const cJSON *b);

#ifdef __cplusplus
}
#endif

#endif /* NEF_MBS_TMGI_H */
