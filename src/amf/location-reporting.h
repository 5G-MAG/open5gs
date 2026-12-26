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

#ifndef AMF_LOCATION_REPORTING_H
#define AMF_LOCATION_REPORTING_H

#include "namf-evts.h"

#ifdef __cplusplus
extern "C" {
#endif

/* NG-RAN location reporting of one UE (TS 38.413 V19.4.0 clause 8.12), asked from the node it is connected to */

typedef enum {
    AMF_AOI_PRESENCE_NONE = 0,          /* not reported by the NG-RAN node */
    AMF_AOI_PRESENCE_IN,
    AMF_AOI_PRESENCE_OUT,
    AMF_AOI_PRESENCE_UNKNOWN,
} amf_aoi_presence_e;

typedef struct amf_location_reporting_s {
    bool        cell;                   /* a report at each change of serving cell */
    bool        direct;                 /* one report, not received yet */
    bool        failed;                 /* the NG-RAN node refused */
    int         last;                   /* last reference ID given */
#define AMF_MAX_NUM_OF_AOI NGAP_maxnoofAoI
    struct {
        uint32_t            aoi_id;     /* 0: free */
        amf_aoi_presence_e  presence;
    } aoi[AMF_MAX_NUM_OF_AOI];          /* Location Reporting Reference ID: the index plus one */
} amf_location_reporting_t;

/* Brings what the NG-RAN node reports in line with what is needed: the changes of the serving cell or, without them,
 * the presence in \p aoi. */
void amf_location_reporting_update(amf_ue_t *amf_ue, bool cell, const amf_aoi_t **aoi, int num_of_aoi);
/* Asks for one report of the current location; false if it cannot be asked */
bool amf_location_reporting_direct(amf_ue_t *amf_ue);
/* The presence in the area, as the NG-RAN node last reported it */
amf_aoi_presence_e amf_location_reporting_presence(amf_ue_t *amf_ue, uint32_t aoi_id);

/* The presence of a LOCATION REPORT, and a LOCATION REPORTING FAILURE INDICATION */
void amf_location_reporting_received(ran_ue_t *ran_ue, NGAP_UEPresenceInAreaOfInterestList_t *list);
void amf_location_reporting_failed(ran_ue_t *ran_ue);

#ifdef __cplusplus
}
#endif

#endif /* AMF_LOCATION_REPORTING_H */
