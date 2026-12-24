/*
 * Copyright (C) 2026 by 5G-MAG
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
 * GNU Affero General Public License for more details.
 *
 * You should have received a copy of the GNU Affero General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#ifndef SMF_MBS_FEATURES_H
#define SMF_MBS_FEATURES_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The optional features of the Nmbsmf_MBSSession API and their negotiation with the NF service consumer.
 * Basis: 3GPP TS 29.532 V19.3.0, clause 6.2.8; 3GPP TS 29.500 V19.7.1, clause 6.6.2.
 */

/* the bit of a feature in the bitmask: feature number n is bit n - 1 (feature 1 is the last hexadecimal character) */
#define SMF_MBS_FEATURE_MOCNS   0x1     /* feature 1 */
#define SMF_MBS_FEATURE_REDCAP  0x2     /* feature 2 */

/* the features this MB-SMF supports (what it registers at the NRF and what it negotiates) */
#define SMF_MBS_FEATURES_SUPPORTED (SMF_MBS_FEATURE_MOCNS | SMF_MBS_FEATURE_REDCAP)

/* The bitmask of a SupportedFeatures string (TS 29.571: hexadecimal characters, any length; the features beyond the 64th are
 * not known and are left out). Returns false for a string that has another character. */
bool smf_mbs_features_parse(const char *text, uint64_t *features);

/* The features that both the consumer (\p requested) and this MB-SMF support */
uint64_t smf_mbs_features_negotiate(uint64_t requested);

/* The SupportedFeatures string of \p features (to be freed with ogs_free()); NULL for none */
char *smf_mbs_features_to_string(uint64_t features);

/* The CreateRspData of the MBS session \p mbs_sess: \p ext_mbs_session is the representation of the session (taken over), the
 * negotiated features of the Create request and the event reports of the events of its subscription for which the information
 * exists. To be freed with OpenAPI_create_rsp_data_free(). */
OpenAPI_create_rsp_data_t *smf_mbs_sess_build_create_rsp_data(smf_mbs_sess_t *mbs_sess,
        OpenAPI_ext_mbs_session_t *ext_mbs_session);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_FEATURES_H */
