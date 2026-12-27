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

#include "mbs-features.h"
#include "mbs-subsc.h"

bool smf_mbs_features_parse(const char *text, uint64_t *features)
{
    size_t len, i;
    uint64_t value = 0;

    ogs_assert(text);
    ogs_assert(features);

    len = strlen(text);
    for (i = 0; i < len; i++) {
        if (!isxdigit((unsigned char)text[i]))
            return false;
    }

    /* the last 16 characters hold the features 1 to 64; the ones before them are features this MB-SMF does not know */
    for (i = len > 16 ? len - 16 : 0; i < len; i++) {
        char c = text[i];
        int digit = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : c - 'A' + 10;

        value = (value << 4) | (uint64_t)digit;
    }
    *features = value;
    return true;
}

uint64_t smf_mbs_features_negotiate(uint64_t requested)
{
    /* The features supported by both the consumer and the MB-SMF are supported for the session.
     * Basis: 3GPP TS 29.500 V19.7.1, clause 6.6.2. */
    return requested & SMF_MBS_FEATURES_SUPPORTED;
}

char *smf_mbs_features_to_string(uint64_t features)
{
    char text[17];

    if (!features)
        return NULL;
    snprintf(text, sizeof(text), "%llx", (unsigned long long)features);
    return ogs_strdup(text);
}

OpenAPI_create_rsp_data_t *smf_mbs_sess_build_create_rsp_data(smf_mbs_sess_t *mbs_sess,
        OpenAPI_ext_mbs_session_t *ext_mbs_session)
{
    OpenAPI_mbs_session_event_report_list_t *event_list = NULL;
    smf_mbs_subsc_t *subsc = NULL;

    ogs_assert(mbs_sess);

    /* The subscription of the Create request is the only one of the session when the response is made. */
    ogs_list_for_each(&smf_self()->smf_mbs_subsc_list, subsc) {
        if (subsc->mbs_sess_id == mbs_sess->id) {
            event_list = smf_mbs_subsc_build_create_event_reports(subsc, mbs_sess);
            break;
        }
    }

    /* The response gives the features that were negotiated, none when the consumer indicated none.
     * Basis: 3GPP TS 29.500 V19.7.1, clause 6.6.2. */
    return OpenAPI_create_rsp_data_create(ext_mbs_session, event_list,
            smf_mbs_features_to_string(mbs_sess->supported_features));
}
