/*
 * SMF Pause of Charging of a PDU session at the SMF that anchors it: see charging-pause.h.
 */

#include "context.h"
#include "pfcp-path.h"
#include "charging-pause.h"

void smf_charging_pause_mark_urrs(smf_sess_t *sess)
{
    smf_bearer_t *qos_flow = NULL;

    ogs_assert(sess);

    /* the URR of a QoS flow is the one the charging reads (the Gy and the CHF charging) */
    if (!sess->pfcp_node || !sess->pfcp_node->up_function_features.nspoc)
        return;

    ogs_list_for_each(&sess->bearer_list, qos_flow)
        if (qos_flow->urr)
            qos_flow->urr->meas_info.aspoc = 1;
}

/* The pause needs the UP function to know the ASPOC URRs and the flags: NSPOC. Basis: 3GPP TS 29.244 V19.6.0, clause 5.30. */
static bool pause_is_possible(smf_sess_t *sess)
{
    return !sess->epc && !HOME_ROUTED_ROAMING_IN_VSMF(sess) && sess->pfcp_node &&
        sess->pfcp_node->up_function_features.nspoc && sess->upf_n4_seid;
}

bool smf_charging_pause_start(smf_sess_t *sess)
{
    ogs_assert(sess);

    /* the pause is by the operator's policy (smf.pauseOfCharging), once, and only for a UP function that can stop the measurement.
     * Basis: 3GPP TS 23.502 V19.9.0, clause 4.4.4. */
    if (!smf_self()->pause_of_charging || sess->charging_paused || !pause_is_possible(sess))
        return false;

    sess->charging_paused = true;
    return OGS_OK == smf_5gc_pfcp_send_charging_pause_request(sess);
}

bool smf_charging_pause_stop(smf_sess_t *sess)
{
    ogs_assert(sess);

    if (!sess->charging_paused)
        return false;

    sess->charging_paused = false;
    if (!pause_is_possible(sess))
        return false;
    return OGS_OK == smf_5gc_pfcp_send_charging_pause_request(sess);
}
