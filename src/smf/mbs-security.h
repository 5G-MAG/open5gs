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

#ifndef SMF_MBS_SECURITY_H
#define SMF_MBS_SECURITY_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The multicast session security context: TS 23.247 V19.3.0 clause 6.13: "MBSF distributes the multicast session security
 * context to the MB-SMF via the Nmbsmf_MBSSession_Create Request or Nmbsmf_MBSSession_Update Request message." It is never
 * written to a log. */

/* Whether the keys of \p context have the lengths of TS 29.571 V19.8.0 clause 5.9.4.13. *fault says what is wrong. */
bool smf_mbs_security_context_is_valid(const OpenAPI_mbs_security_context_t *context, const char **fault);

/* The MBS session of \p mbs_sess, with all the parts it has here, takes a copy of \p context, NULL for no protection. When it
 * is another one, the SMFs that asked for it are told. Returns whether it is another one. */
bool smf_mbs_sess_set_security_context(smf_mbs_sess_t *mbs_sess, OpenAPI_mbs_security_context_t *context);

/* A new part of a location dependent MBS session that came without security context takes that of the other parts */
void smf_mbs_sess_share_security_context(smf_mbs_sess_t *mbs_sess);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_SECURITY_H */
