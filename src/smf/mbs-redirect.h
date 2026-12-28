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

#ifndef SMF_MBS_REDIRECT_H
#define SMF_MBS_REDIRECT_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The redirection of the Nmbsmf requests about a TMGI that this MB-SMF does not have to the MB-SMF of its MB-SMF set whose
 * range of TMGIs has it (`smf.mbsRedirect`). A function that returns true has answered the request. */

/* `smf.mbsRedirect`. Returns false, and logs why, when it is not valid. */
bool smf_mbs_redirect_parse_config(ogs_yaml_iter_t *iter);
/* Whether the TMGI ranges of the entries and that of this MB-SMF are different, once the configuration is read */
bool smf_mbs_redirect_config_is_valid(void);
void smf_mbs_redirect_final(void);

/* A request with these TMGIs, one of which at least is not known */
bool smf_mbs_redirect_tmgis(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, OpenAPI_list_t *tmgi_list);
/* A request about an MBS session that is not known, or whose TMGI is not */
bool smf_mbs_redirect_session_id(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message,
        const OpenAPI_mbs_session_id_t *mbs_session_id);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_REDIRECT_H */
