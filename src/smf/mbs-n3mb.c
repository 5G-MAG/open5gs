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

#include "context.h"
#include "mbs-n3mb.h"
#include "mbs-legs.h"
#include "mbs-subsc.h"
#include "mbs-charging.h"
#include "mbs-chf.h"
#include "n4mb-build.h"
#include "ngap-build.h"
#include "pfcp-path.h"

/* TS 29.571 V19.8.0 clauses 5.4.2 and 5.4.4.29: the NID and the gNB ID are hexadecimal, of either case */
static void to_lower_case(cJSON *item)
{
    char *p = NULL;

    if (cJSON_IsString(item))
        for (p = item->valuestring; *p; p++)
            *p = tolower((unsigned char)*p);
}

char *smf_mbs_ran_id_text(OpenAPI_global_ran_node_id_t *ran_id)
{
    cJSON *json;
    char *text;

    if (!ran_id)
        return ogs_strdup("(none)");
    json = OpenAPI_global_ran_node_id_convertToJSON(ran_id);
    if (!json)
        return ogs_strdup("(none)");
    /* the texts are compared: AMFs may write the same node in one way or the other */
    to_lower_case(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(json, "gNbId"), "gNBValue"));
    to_lower_case(cJSON_GetObjectItemCaseSensitive(json, "nid"));
    text = cJSON_PrintUnformatted(json);
    cJSON_Delete(json);
    /* cJSON allocates with its own allocator, which is ogs's */
    return text;
}

static bool tunnel_of(NGAP_UPTransportLayerInformation_t *info, bool *has_tunnel, ogs_ip_t *addr, uint32_t *teid)
{
    NGAP_GTPTunnel_t *gtp;

    if (!info || info->present != NGAP_UPTransportLayerInformation_PR_gTPTunnel || !info->choice.gTPTunnel)
        return true;    /* no tunnel offered */

    gtp = info->choice.gTPTunnel;
    memset(addr, 0, sizeof(*addr));
    if (ogs_asn_BIT_STRING_to_ip(&gtp->transportLayerAddress, addr) != OGS_OK) {
        ogs_error("MBS Session Setup or Modification Response Transfer: the transport layer address cannot be read");
        return false;
    }
    if (gtp->gTP_TEID.size != 4) {
        ogs_error("MBS Session Setup or Modification Response Transfer: the GTP-TEID has %d octets",
                (int)gtp->gTP_TEID.size);
        return false;
    }
    ogs_asn_OCTET_STRING_to_uint32(&gtp->gTP_TEID, teid);
    *has_tunnel = true;
    return true;
}

/* The shared NG-U unicast tunnel of an MBS Session TNL Information NG-RAN (TS 38.413 clause 9.3.2.17); for a location
 * dependent session the item of the Area Session ID. *has_tunnel stays false when it carries none. */
static bool tunnel_of_tnl_info(NGAP_MBS_SessionTNLInfoNGRAN_t *tnl, bool has_area_session_id,
        uint16_t area_session_id, bool *has_tunnel, ogs_ip_t *addr, uint32_t *teid)
{
    bool ok = true;
    int i;

    if (tnl && tnl->present == NGAP_MBS_SessionTNLInfoNGRAN_PR_locationindependent) {
        ok = tunnel_of(tnl->choice.locationindependent, has_tunnel, addr, teid);
    } else if (tnl && tnl->present == NGAP_MBS_SessionTNLInfoNGRAN_PR_locationdependent &&
            tnl->choice.locationdependent && has_area_session_id) {
        /* one item for each Area Session ID: the item of this session's part */
        for (i = 0; i < tnl->choice.locationdependent->list.count; i++) {
            NGAP_MBS_SessionTNLInfoNGRANItem_t *item = tnl->choice.locationdependent->list.array[i];

            if (item && item->mBS_AreaSessionID == area_session_id) {
                ok = tunnel_of(item->sharedNGU_UnicastTNLInformation, has_tunnel, addr, teid);
                break;
            }
        }
    }
    return ok;
}

static bool decode_response_transfer(ogs_pkbuf_t *pkbuf, NGAP_MBSSessionSetupOrModResponseTransfer_t *transfer)
{
    memset(transfer, 0, sizeof(*transfer));
    if (ogs_asn_decode(&asn_DEF_NGAP_MBSSessionSetupOrModResponseTransfer, transfer, sizeof(*transfer), pkbuf) !=
            OGS_OK) {
        ogs_error("MBS Session Setup or Modification Response Transfer: cannot decode");
        return false;
    }
    return true;
}

bool smf_mbs_n3mb_parse_response_transfer(ogs_pkbuf_t *pkbuf, bool has_area_session_id, uint16_t area_session_id,
        bool *has_tunnel, ogs_ip_t *addr, uint32_t *teid)
{
    NGAP_MBSSessionSetupOrModResponseTransfer_t transfer;
    bool ok = true;

    ogs_assert(pkbuf);
    ogs_assert(has_tunnel);
    ogs_assert(addr);
    ogs_assert(teid);

    *has_tunnel = false;
    if (!decode_response_transfer(pkbuf, &transfer))
        return false;

    ok = tunnel_of_tnl_info(transfer.mBS_SessionTNLInfoNGRAN, has_area_session_id, area_session_id, has_tunnel, addr,
            teid);

    ogs_asn_free(&asn_DEF_NGAP_MBSSessionSetupOrModResponseTransfer, &transfer);
    return ok;
}

bool smf_mbs_n3mb_parse_release_response_transfer(ogs_pkbuf_t *pkbuf, bool has_area_session_id,
        uint16_t area_session_id, bool *has_tunnel, ogs_ip_t *addr, uint32_t *teid)
{
    NGAP_MBSSessionReleaseResponseTransfer_t transfer;
    bool ok = true;

    ogs_assert(pkbuf);
    ogs_assert(has_tunnel);
    ogs_assert(addr);
    ogs_assert(teid);

    *has_tunnel = false;
    memset(&transfer, 0, sizeof(transfer));
    if (ogs_asn_decode(&asn_DEF_NGAP_MBSSessionReleaseResponseTransfer, &transfer, sizeof(transfer), pkbuf) !=
            OGS_OK) {
        ogs_error("MBS Session Release Response Transfer: cannot decode");
        return false;
    }

    /* "MBS Session TNL Information NG-RAN | O" (TS 38.413 V18.8.0 clause 9.3.5.14) */
    if (transfer.mBS_SessionTNLInfoNGRAN)
        ok = tunnel_of_tnl_info(transfer.mBS_SessionTNLInfoNGRAN, has_area_session_id, area_session_id, has_tunnel,
                addr, teid);

    ogs_asn_free(&asn_DEF_NGAP_MBSSessionReleaseResponseTransfer, &transfer);
    return ok;
}

bool smf_mbs_n3mb_parse_distribution_request_transfer(ogs_pkbuf_t *pkbuf, bool release, bool *has_tunnel,
        ogs_ip_t *addr, uint32_t *teid)
{
    bool ok;

    ogs_assert(pkbuf);
    ogs_assert(has_tunnel);
    ogs_assert(addr);
    ogs_assert(teid);

    *has_tunnel = false;
    if (release) {
        NGAP_MBS_DistributionReleaseRequestTransfer_t transfer;

        memset(&transfer, 0, sizeof(transfer));
        if (ogs_asn_decode(&asn_DEF_NGAP_MBS_DistributionReleaseRequestTransfer, &transfer, sizeof(transfer), pkbuf) !=
                OGS_OK) {
            ogs_error("MBS Distribution Release Request Transfer: cannot decode");
            return false;
        }
        ok = tunnel_of(transfer.sharedNGU_UnicastTNLInformation, has_tunnel, addr, teid);
        ogs_asn_free(&asn_DEF_NGAP_MBS_DistributionReleaseRequestTransfer, &transfer);
    } else {
        NGAP_MBS_DistributionSetupRequestTransfer_t transfer;

        memset(&transfer, 0, sizeof(transfer));
        if (ogs_asn_decode(&asn_DEF_NGAP_MBS_DistributionSetupRequestTransfer, &transfer, sizeof(transfer), pkbuf) !=
                OGS_OK) {
            ogs_error("MBS Distribution Setup Request Transfer: cannot decode");
            return false;
        }
        ok = tunnel_of(transfer.sharedNGU_UnicastTNLInformation, has_tunnel, addr, teid);
        ogs_asn_free(&asn_DEF_NGAP_MBS_DistributionSetupRequestTransfer, &transfer);
    }
    return ok;
}

bool smf_mbs_n3mb_parse_distribution_tai_list(ogs_pkbuf_t *pkbuf, smf_mbs_node_tais_t *tais)
{
    NGAP_MBS_DistributionSetupRequestTransfer_t transfer;
    NGAP_ProtocolExtensionContainer_14713P213_t *extensions;
    int i, k;

    ogs_assert(pkbuf);
    ogs_assert(tais);

    tais->num = 0;
    memset(&transfer, 0, sizeof(transfer));
    if (ogs_asn_decode(&asn_DEF_NGAP_MBS_DistributionSetupRequestTransfer, &transfer, sizeof(transfer), pkbuf) != OGS_OK) {
        ogs_error("MBS Distribution Setup Request Transfer: cannot decode");
        return false;
    }

    extensions = (NGAP_ProtocolExtensionContainer_14713P213_t *)transfer.iE_Extensions;
    for (i = 0; extensions && i < extensions->list.count; i++) {
        NGAP_MBS_DistributionSetupRequestTransfer_ExtIEs_t *ie = extensions->list.array[i];
        NGAP_TAIMBSSupportList_t *list;

        if (!ie || ie->id != NGAP_ProtocolIE_ID_id_TAIMBSSupportList || ie->extensionValue.present !=
                NGAP_MBS_DistributionSetupRequestTransfer_ExtIEs__extensionValue_PR_TAIMBSSupportList)
            continue;
        list = ie->extensionValue.choice.TAIMBSSupportList;
        for (k = 0; list && k < list->list.count && tais->num < SMF_MBS_MAX_NODE_TAIS; k++)
            if (list->list.array[k] && list->list.array[k]->tAI)
                ogs_ngap_ASN_to_5gs_tai(list->list.array[k]->tAI, &tais->tai[tais->num++]);
    }

    ogs_asn_free(&asn_DEF_NGAP_MBS_DistributionSetupRequestTransfer, &transfer);
    return true;
}

bool smf_mbs_n3mb_parse_failure_transfer(ogs_pkbuf_t *pkbuf, int *group, long *value)
{
    NGAP_MBSSessionSetupOrModFailureTransfer_t transfer;

    ogs_assert(pkbuf);
    ogs_assert(group);
    ogs_assert(value);

    memset(&transfer, 0, sizeof(transfer));
    if (ogs_asn_decode(&asn_DEF_NGAP_MBSSessionSetupOrModFailureTransfer, &transfer, sizeof(transfer), pkbuf) !=
            OGS_OK) {
        ogs_error("MBS Session Setup or Modification Failure Transfer: cannot decode");
        return false;
    }

    if (!transfer.cause) {
        ogs_error("MBS Session Setup or Modification Failure Transfer: no Cause");
        return false;
    }
    *group = transfer.cause->present;
    switch (transfer.cause->present) {
    case NGAP_Cause_PR_radioNetwork: *value = transfer.cause->choice.radioNetwork; break;
    case NGAP_Cause_PR_transport: *value = transfer.cause->choice.transport; break;
    case NGAP_Cause_PR_nas: *value = transfer.cause->choice.nas; break;
    case NGAP_Cause_PR_protocol: *value = transfer.cause->choice.protocol; break;
    case NGAP_Cause_PR_misc: *value = transfer.cause->choice.misc; break;
    default: *value = -1; break;
    }

    ogs_asn_free(&asn_DEF_NGAP_MBSSessionSetupOrModFailureTransfer, &transfer);
    return true;
}

static bool same_endpoint(const smf_mbs_dl_tunnel_t *tunnel, const ogs_ip_t *addr, uint32_t teid)
{
    return tunnel->teid == teid && tunnel->addr.ipv4 == addr->ipv4 && tunnel->addr.ipv6 == addr->ipv6 &&
            (addr->ipv4 ? tunnel->addr.addr == addr->addr : memcmp(tunnel->addr.addr6, addr->addr6, OGS_IPV6_LEN) == 0);
}

/* The tunnel (other than \p except) that the MB-UPF knows under the MBS Unicast Parameters ID \p id */
static smf_mbs_dl_tunnel_t *tunnel_with_id(smf_mbs_sess_t *mbs_sess, uint16_t id, const smf_mbs_dl_tunnel_t *except)
{
    smf_mbs_dl_tunnel_t *tunnel = NULL;

    ogs_list_for_each(&mbs_sess->dl_tunnel_list, tunnel)
        if (tunnel != except && tunnel->unicast_params_id == id)
            return tunnel;
    return NULL;
}

/* The N3mb DL tunnel of the NG-RAN node \p ran_id, taken in; the change for the MB-UPF is recorded in
 * \p tunnel_changes when there is room. Returns 1 when the tunnel is new or another one, else 0.
 *
 * NG-RAN nodes that share a common user plane entity give the same tunnel: the MB-UPF has it once, under one MBS
 * Unicast Parameters ID, for as long as one of them uses it.
 * Basis: 3GPP TS 23.247 V19.3.0, clauses 7.3.1 and 7.3.3. */
static int set_dl_tunnel(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf, const char *ran_id, const ogs_ip_t *addr,
        uint32_t teid, smf_mbs_tunnel_changes_t *tunnel_changes)
{
    smf_mbs_dl_tunnel_t *old = smf_mbs_sess_dl_tunnel_find(mbs_sess, ran_id);
    smf_mbs_dl_tunnel_t *tunnel = NULL, *sharer = NULL;
    smf_mbs_tunnel_change_t *tc = NULL;
    uint16_t old_id = old ? old->unicast_params_id : 0;
    int old_mb_upf = old ? old->mb_upf : 0;
    /* the NG-RAN node is served by the MB-UPF of its AMF; an NG-RAN node that is known keeps the MB-UPF when the AMF says no more */
    int mb_upf = (amf && amf->has_tai) ? smf_mbs_sess_mb_upf_of_amf(mbs_sess, amf) : old_mb_upf;
    bool moved = old && old_mb_upf != mb_upf;
    bool changed = false;

    tunnel = smf_mbs_sess_dl_tunnel_set(mbs_sess, ran_id, addr, teid, &changed);
    tunnel->mb_upf = mb_upf;
    /* the tunnel the NG-RAN node had is at another MB-UPF: this one is given it as a new one */
    changed = changed || moved;
    if (changed)
        /* TS 32.279 V19.0.0 table 5.2.1.2-1: "Connection established with NG-RAN" */
        smf_mbs_chf_connection_event(mbs_sess, true, ran_id, smf_mbs_sess_has_charging_urr(mbs_sess));
    /* the AMF through which the NG-RAN node serves the session is the one a later ContextUpdate for it goes to */
    tunnel->amf_id = amf ? amf->id : 0;
    ogs_info("NG-RAN [%s] N3mb DL tunnel TEID[0x%x]%s", ran_id, teid, changed ? "" : " (unchanged)");
    if (!changed)
        return 0;

    ogs_list_for_each(&mbs_sess->dl_tunnel_list, sharer)
        if (sharer != tunnel && sharer->mb_upf == mb_upf && same_endpoint(sharer, addr, teid))
            break;
    if (sharer) {
        /* another node gave this tunnel: the MB-UPF has it already */
        tunnel->unicast_params_id = sharer->unicast_params_id;
    } else {
        /* another tunnel of a node that had one is a new one for the MB-UPF: it gets a new ID */
        if (old)
            tunnel->unicast_params_id = ++mbs_sess->next_dl_tunnel_id;
        if (tunnel_changes && tunnel_changes->count < SMF_MBS_MAX_TUNNEL_CHANGES) {
            tc = &tunnel_changes->change[tunnel_changes->count++];
            memset(tc, 0, sizeof(*tc));
            tc->has_add = true;
            tc->add_addr = tunnel->addr;
            tc->add_teid = tunnel->teid;
            tc->add_id = tunnel->unicast_params_id;
            tc->mb_upf = mb_upf;
        }
    }

    /* the tunnel the node had goes with it, when no other node uses it; from the MB-UPF that had it */
    if (old_id && old_id != tunnel->unicast_params_id && !tunnel_with_id(mbs_sess, old_id, tunnel) &&
            tunnel_changes && tunnel_changes->count < SMF_MBS_MAX_TUNNEL_CHANGES) {
        if (!tc || moved) {
            tc = &tunnel_changes->change[tunnel_changes->count++];
            memset(tc, 0, sizeof(*tc));
            tc->mb_upf = old_mb_upf;
        }
        tc->has_remove = true;
        tc->remove_id = old_id;
    }
    return 1;
}

/* The DL tunnel \p tunnel of an NG-RAN node is gone: removed from the session, and the change recorded for the MB-UPF
 * when no other NG-RAN node uses it. Returns 1.
 * Basis: 3GPP TS 23.247 V19.3.0, clause 7.3.3. */
static int remove_dl_tunnel(smf_mbs_sess_t *mbs_sess, smf_mbs_dl_tunnel_t *tunnel,
        smf_mbs_tunnel_changes_t *tunnel_changes)
{
    uint16_t id = tunnel->unicast_params_id;
    int mb_upf = tunnel->mb_upf;

    /* TS 32.279 V19.0.0 table 5.2.1.2-1: "Connection released with NG-RAN" */
    smf_mbs_chf_connection_event(mbs_sess, false, tunnel->ran_id, smf_mbs_sess_has_charging_urr(mbs_sess));
    smf_mbs_sess_dl_tunnel_remove(mbs_sess, tunnel);
    if (!tunnel_with_id(mbs_sess, id, NULL) && tunnel_changes && tunnel_changes->count < SMF_MBS_MAX_TUNNEL_CHANGES) {
        smf_mbs_tunnel_change_t *tc = &tunnel_changes->change[tunnel_changes->count++];

        memset(tc, 0, sizeof(*tc));
        tc->has_remove = true;
        tc->remove_id = id;
        tc->mb_upf = mb_upf;
    }
    return 1;
}

int smf_mbs_sess_take_shared_ngu_tunnel(smf_mbs_sess_t *mbs_sess, const char *ran_id, const ogs_ip_t *addr, uint32_t teid,
        smf_mbs_tunnel_changes_t *changes)
{
    smf_mbs_dl_tunnel_t *old = NULL, *tunnel = NULL, *sharer = NULL;
    smf_mbs_tunnel_change_t *tc = NULL;
    uint16_t old_id = 0;
    bool changed = false;
    int count = 0;

    ogs_assert(mbs_sess);
    ogs_assert(ran_id);
    ogs_assert(addr);
    ogs_assert(changes);

    /* A node that gives the tunnel it gave before keeps it, nothing is asked of the MB-UPF.
     * Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.5.1. */
    old = smf_mbs_sess_dl_tunnel_find(mbs_sess, ran_id);
    if (old && same_endpoint(old, addr, teid))
        return 0;
    if (old)
        old_id = old->unicast_params_id;

    tunnel = smf_mbs_sess_dl_tunnel_set(mbs_sess, ran_id, addr, teid, &changed);
    if (changed)
        /* TS 32.279 V19.0.0 table 5.2.1.2-1: "Connection established with NG-RAN" */
        smf_mbs_chf_connection_event(mbs_sess, true, ran_id, smf_mbs_sess_has_charging_urr(mbs_sess));

    /* Another NG-RAN node that gave the same tunnel (a shared NG-U termination) has it at the MB-UPF already.
     * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.1.4. */
    ogs_list_for_each(&mbs_sess->dl_tunnel_list, sharer)
        if (sharer != tunnel && same_endpoint(sharer, addr, teid))
            break;
    if (sharer) {
        tunnel->unicast_params_id = sharer->unicast_params_id;
    } else {
        if (old)
            tunnel->unicast_params_id = ++mbs_sess->next_dl_tunnel_id;
        if (changes->count < SMF_MBS_MAX_TUNNEL_CHANGES) {
            tc = &changes->change[changes->count++];
            tc->has_add = true;
            tc->add_addr = tunnel->addr;
            tc->add_teid = tunnel->teid;
            tc->add_id = tunnel->unicast_params_id;
            count++;
        }
    }

    /* The tunnel the node gave before goes when no other node uses it.
     * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.2.4. */
    if (old_id && old_id != tunnel->unicast_params_id && !tunnel_with_id(mbs_sess, old_id, tunnel) &&
            changes->count < SMF_MBS_MAX_TUNNEL_CHANGES) {
        if (!tc)
            tc = &changes->change[changes->count++];
        tc->has_remove = true;
        tc->remove_id = old_id;
        count++;
    }

    ogs_info("NG-RAN [%s] shared NG-U tunnel TEID[0x%x]%s", ran_id, teid, sharer ? " (shared)" : "");
    return count;
}

int smf_mbs_sess_release_shared_ngu_tunnel(smf_mbs_sess_t *mbs_sess, const char *ran_id,
        smf_mbs_tunnel_changes_t *changes)
{
    smf_mbs_dl_tunnel_t *tunnel = NULL;
    uint16_t id;
    bool in_use;

    ogs_assert(mbs_sess);
    ogs_assert(ran_id);
    ogs_assert(changes);

    tunnel = smf_mbs_sess_dl_tunnel_find(mbs_sess, ran_id);
    if (!tunnel)
        return 0;

    /* The tunnel is released at the MB-UPF only when no other NG-RAN node uses it.
     * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.2.4. */
    id = tunnel->unicast_params_id;
    /* TS 32.279 V19.0.0 table 5.2.1.2-1: "Connection released with NG-RAN" */
    smf_mbs_chf_connection_event(mbs_sess, false, tunnel->ran_id, smf_mbs_sess_has_charging_urr(mbs_sess));
    smf_mbs_sess_dl_tunnel_remove(mbs_sess, tunnel);
    in_use = tunnel_with_id(mbs_sess, id, NULL) != NULL;
    if (in_use || changes->count >= SMF_MBS_MAX_TUNNEL_CHANGES)
        return 0;

    changes->change[changes->count].has_remove = true;
    changes->change[changes->count].remove_id = id;
    changes->count++;
    return 1;
}

/* The items of the other parts of a location dependent session in the MBS Session TNL Information NG-RAN \p tnl that came in
 * an answer to one of them, whose AMF is \p amf: a node sends those of all the areas that it broadcasts (TS 23.247 V19.3.0
 * clause 7.3.4: “The NG-RAN responds for service areas it handles with the Area Session ID(s) and DL tunnel endpoint(s) for the DL
 * tunnel(s) from MB-SMF if unicast transport applies over N3mb between MB-UPF and NG-RAN.”). Each tunnel goes to the part of its
 * Area Session ID and to the MB-UPF of that part. */
static void take_tunnels_of_other_parts(smf_mbs_sess_t *mbs_sess, const smf_mbs_amf_t *amf, const char *ran_id,
        NGAP_MBS_SessionTNLInfoNGRAN_t *tnl)
{
    smf_mbs_sess_t *part = NULL;

    if (!tnl || tnl->present != NGAP_MBS_SessionTNLInfoNGRAN_PR_locationdependent)
        return;
    while ((part = smf_mbs_sess_next_part(mbs_sess, part))) {
        smf_mbs_tunnel_changes_t changes;
        smf_mbs_amf_t *its_amf = NULL;
        bool has_tunnel = false;
        ogs_ip_t addr;
        uint32_t teid = 0;

        memset(&addr, 0, sizeof(addr));
        if (!tunnel_of_tnl_info(tnl, true, part->area_session_id, &has_tunnel, &addr, &teid) || !has_tunnel)
            continue;
        ogs_list_for_each(&part->amf_list, its_amf)
            if (amf && amf->nf_instance_id && its_amf->nf_instance_id &&
                    strcmp(amf->nf_instance_id, its_amf->nf_instance_id) == 0)
                break;
        if (!its_amf)
            continue;
        memset(&changes, 0, sizeof(changes));
        if (set_dl_tunnel(part, its_amf, ran_id, &addr, teid, &changes))
            smf_mbs_sess_send_tunnel_changes(part, &changes);
    }
}

int smf_mbs_sess_take_amf_answer(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf,
        OpenAPI_operation_status_e operation_status, OpenAPI_list_t *n2_mbs_sm_info_list, ogs_sbi_message_t *recvmsg,
        smf_mbs_tunnel_changes_t *tunnel_changes)
{
    OpenAPI_lnode_t *node;
    int changes = 0;

    if (tunnel_changes)
        memset(tunnel_changes, 0, sizeof(*tunnel_changes));

    ogs_assert(mbs_sess);
    ogs_assert(recvmsg);

    /* TS 29.518 V18.14.0 table 6.5.6.2.3-1, operationStatus: "This IE shall be present and indicate the completion
     * of the MBS session start operation, if the AMF received the NG-RAN responses from all involved NG-RAN(s)." The
     * session has started when every AMF that holds a context says so (TS 23.247 V18.8.0 cl. 7.3.5: "the MB-SMF may
     * wait until it has received a Namf_MBSBroadcast_ContextCreate Response or Namf_MBSBroadcast_
     * ContextStatusNotify with the indication of the completion of the operation from each AMF ... before
     * determining that the Broadcast MBS session has been started"). */
    if (amf && operation_status == OpenAPI_operation_status_MBS_SESSION_START_COMPLETE)
        amf->start_complete = true;
    if (!mbs_sess->started && amf && operation_status == OpenAPI_operation_status_MBS_SESSION_START_COMPLETE) {
        smf_mbs_amf_t *other = NULL;
        bool all = true;

        ogs_list_for_each(&mbs_sess->amf_list, other)
            if (other->mbs_context_ref && !other->start_complete)
                all = false;
        if (all) {
            mbs_sess->started = true;
            if (ogs_strcasecmp(mbs_sess->service_type, "BROADCAST") == 0)
                smf_mbs_sess_report_broadcast_delivery_status(mbs_sess, OpenAPI_broadcast_delivery_status_STARTED);
        }
    }

    if (!n2_mbs_sm_info_list)
        return 0;

    OpenAPI_list_for_each(n2_mbs_sm_info_list, node) {
        OpenAPI_n2_mbs_sm_info_t *info = node->data;
        char *ran_id = NULL;
        ogs_pkbuf_t *pkbuf = NULL;
        smf_mbs_dl_tunnel_t *tunnel = NULL;

        if (!info)
            continue;
        ran_id = smf_mbs_ran_id_text(info->ran_id);
        if (info->ngap_data && info->ngap_data->content_id)
            pkbuf = ogs_sbi_find_part_by_content_id(recvmsg, info->ngap_data->content_id);

        switch (info->ngap_ie_type) {
        case OpenAPI_ngap_ie_type_MBS_SES_RSP: {
            bool has_tunnel = false;
            ogs_ip_t addr;
            uint32_t teid = 0;

            NGAP_MBSSessionSetupOrModResponseTransfer_t transfer;

            if (!pkbuf) {
                ogs_warn("MBS Session Setup or Modification Response Transfer of NG-RAN [%s] is not in the message",
                        ran_id);
                break;
            }
            if (mbs_sess->location_dependent && decode_response_transfer(pkbuf, &transfer)) {
                take_tunnels_of_other_parts(mbs_sess, amf, ran_id, transfer.mBS_SessionTNLInfoNGRAN);
                ogs_asn_free(&asn_DEF_NGAP_MBSSessionSetupOrModResponseTransfer, &transfer);
            }
            if (!smf_mbs_n3mb_parse_response_transfer(pkbuf, mbs_sess->location_dependent, mbs_sess->area_session_id,
                        &has_tunnel, &addr, &teid))
                break;
            if (!has_tunnel) {
                ogs_debug("NG-RAN [%s] offers no N3mb unicast tunnel", ran_id);
                break;
            }
            changes += set_dl_tunnel(mbs_sess, amf, ran_id, &addr, teid, tunnel_changes);
            break;
        }
        case OpenAPI_ngap_ie_type_MBS_SES_FAIL: {
            int group = 0;
            long value = 0;

            if (pkbuf && smf_mbs_n3mb_parse_failure_transfer(pkbuf, &group, &value))
                ogs_error("NG-RAN [%s] could not set up or modify the MBS session: cause group [%d] value [%ld]",
                        ran_id, group, value);
            else
                ogs_error("NG-RAN [%s] could not set up or modify the MBS session", ran_id);
            /* A node that holds a DL tunnel failed to modify its session (TS 38.413 V19.4.0 clause 8.17.2.3), and serves
             * it as it was: the tunnel stays until the session is released there. */
            break;
        }
        case OpenAPI_ngap_ie_type_MBS_SES_REL_RSP: {
            bool has_tunnel = false;
            ogs_ip_t addr;
            uint32_t teid = 0;
            smf_mbs_dl_tunnel_t *indicated = NULL;

            /* The NG-RAN released the session: its tunnel is gone (TS 23.247 cl. 7.3.2 step 7). TS 29.518 V18.14.0
             * clause 6.5.6.4.2.2, note of table 6.5.6.4.2.2-1: "An MBS Session Release Response Transfer IE shall
             * only be sent to the MB-SMF during a Broadcast MBS Session Release Require procedure (see clause 7.3.6
             * of TS 23.247 [55]), when unicast transport applies over N3mb, to transfer the DL F-TEID of the NG-RAN
             * node in which the MBS session has been released and towards which the delivery of MBS data shall be
             * stopped." So the tunnel the transfer names is stopped as well as the one held for that NG-RAN. */
            memset(&addr, 0, sizeof(addr));
            if (pkbuf && !smf_mbs_n3mb_parse_release_response_transfer(pkbuf, mbs_sess->location_dependent,
                        mbs_sess->area_session_id, &has_tunnel, &addr, &teid))
                ogs_warn("MBS Session Release Response Transfer of NG-RAN [%s] cannot be read", ran_id);
            if (has_tunnel) {
                ogs_list_for_each(&mbs_sess->dl_tunnel_list, tunnel) {
                    if (tunnel->teid == teid && tunnel->addr.ipv4 == addr.ipv4 && tunnel->addr.ipv6 == addr.ipv6 &&
                            (addr.ipv4 ? tunnel->addr.addr == addr.addr :
                             memcmp(tunnel->addr.addr6, addr.addr6, sizeof(addr.addr6)) == 0)) {
                        indicated = tunnel;
                        break;
                    }
                }
                if (!indicated)
                    ogs_warn("MBS Session Release Response Transfer of NG-RAN [%s] names a DL tunnel this MB-SMF "
                            "does not hold (TEID 0x%x)", ran_id, teid);
            }
            tunnel = smf_mbs_sess_dl_tunnel_find(mbs_sess, ran_id);
            if (indicated) {
                changes += remove_dl_tunnel(mbs_sess, indicated, tunnel_changes);
                if (indicated == tunnel)
                    tunnel = NULL;
            }
            if (tunnel)
                changes += remove_dl_tunnel(mbs_sess, tunnel, tunnel_changes);
            break;
        }
        case OpenAPI_ngap_ie_type_BC_TRA_REQ:
            break;      /* smf_mbs_sess_answer_transport_requests() */
        default:
            ogs_warn("N2 MBS Session Management container of type [%s] from NG-RAN [%s] is not handled",
                    OpenAPI_ngap_ie_type_ToString(info->ngap_ie_type), ran_id);
            break;
        }
        ogs_free(ran_id);
    }

    return changes;
}

/* The answer to one Broadcast Session Transport Request Transfer container (TS 38.413 clauses 8.17.5, 9.3.5.15 to
 * 9.3.5.17): the Response Transfer when the shared NG-U transport is taken in, the Failure Transfer with a Cause when
 * it cannot be. */
static bool transport_answer_add(smf_mbs_transport_answer_t *answers, int *count, int max,
        OpenAPI_global_ran_node_id_t *ran_id, ogs_pkbuf_t *transfer, bool failure)
{
    if (!transfer || *count >= max) {
        ogs_error("Broadcast Session Transport Request Transfer: no answer for a container (%s)",
                transfer ? "no room" : "cannot encode");
        if (transfer)
            ogs_pkbuf_free(transfer);
        return false;
    }
    answers[*count].ran_id = ran_id;
    answers[*count].transfer = transfer;
    answers[*count].failure = failure;
    (*count)++;
    return true;
}

int smf_mbs_sess_answer_transport_requests(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf,
        OpenAPI_list_t *n2_mbs_sm_info_list, ogs_sbi_message_t *recvmsg, smf_mbs_tunnel_changes_t *tunnel_changes, smf_mbs_transport_answer_t *answers,
        int max_answers)
{
    OpenAPI_lnode_t *node;
    int count = 0;

    ogs_assert(mbs_sess);
    ogs_assert(recvmsg);
    ogs_assert(answers);

    if (tunnel_changes)
        memset(tunnel_changes, 0, sizeof(*tunnel_changes));
    if (!n2_mbs_sm_info_list)
        return 0;

    /* TS 29.518 V18.14.0 table 6.5.6.2.4-1: "n2MbsSmInfoList | array(N2MbsSmInfo) | O | 1..10". A longer list is not
     * a notification this MB-SMF can answer container by container, and answering a part of it would leave the
     * rest of the NG-RAN nodes without the answer to their request. */
    if (n2_mbs_sm_info_list->count > SMF_MBS_MAX_TRANSPORT_ANSWERS) {
        ogs_error("n2MbsSmInfoList has [%d] containers, more than the [%d] of table 6.5.6.2.4-1",
                (int)n2_mbs_sm_info_list->count, SMF_MBS_MAX_TRANSPORT_ANSWERS);
        return -1;
    }
    {
        int requests = 0;

        OpenAPI_list_for_each(n2_mbs_sm_info_list, node) {
            OpenAPI_n2_mbs_sm_info_t *info = node->data;

            if (info && info->ngap_ie_type == OpenAPI_ngap_ie_type_BC_TRA_REQ)
                requests++;
        }
        if (requests > max_answers) {
            ogs_error("[%d] Broadcast Session Transport Request Transfer containers, room for [%d] answers",
                    requests, max_answers);
            return -1;
        }
    }

    OpenAPI_list_for_each(n2_mbs_sm_info_list, node) {
        OpenAPI_n2_mbs_sm_info_t *info = node->data;
        NGAP_BroadcastTransportRequestTransfer_t transfer;
        ogs_pkbuf_t *pkbuf = NULL;
        char *ran_id = NULL;
        bool has_tunnel = false, decoded = false;
        ogs_ip_t addr;
        uint32_t teid = 0;
        NGAP_Cause_PR group = NGAP_Cause_PR_protocol;
        long cause = NGAP_CauseProtocol_transfer_syntax_error;
        ogs_tmgi_t transfer_tmgi;

        if (!info || info->ngap_ie_type != OpenAPI_ngap_ie_type_BC_TRA_REQ)
            continue;

        ran_id = smf_mbs_ran_id_text(info->ran_id);
        memset(&transfer, 0, sizeof(transfer));
        memset(&transfer_tmgi, 0, sizeof(transfer_tmgi));
        if (info->ngap_data && info->ngap_data->content_id)
            pkbuf = ogs_sbi_find_part_by_content_id(recvmsg, info->ngap_data->content_id);

        if (!pkbuf) {
            ogs_warn("Broadcast Session Transport Request Transfer of NG-RAN [%s] is not in the message", ran_id);
        } else if (ogs_asn_decode(&asn_DEF_NGAP_BroadcastTransportRequestTransfer, &transfer, sizeof(transfer),
                    pkbuf) != OGS_OK) {
            ogs_error("Broadcast Session Transport Request Transfer of NG-RAN [%s]: cannot decode", ran_id);
        } else {
            decoded = transfer.mBS_SessionID && transfer.mBS_SessionID->tMGI.size == 6;   /* TMGI ::= OCTET STRING (SIZE(6)) */
            if (decoded)
                ogs_ngap_ASN_to_5gs_tmgi(&transfer.mBS_SessionID->tMGI, &transfer_tmgi);
            if (!decoded) {
                ogs_error("Broadcast Session Transport Request Transfer of NG-RAN [%s]: the TMGI is not 6 octets",
                        ran_id);
            } else if (!transfer_tmgi.mbs_service_id || !mbs_sess->tmgi ||
                    ogs_strcasecmp(transfer_tmgi.mbs_service_id, mbs_sess->tmgi->mbs_service_id) != 0 ||
                    memcmp(&transfer_tmgi.plmn_id, &mbs_sess->tmgi->plmn_id, sizeof(transfer_tmgi.plmn_id)) != 0) {
                /* TS 38.413 clause 9.3.1.2: "Unknown MBS Session ID | The action failed because the MBS Session ID
                 * is unknown." */
                ogs_warn("Broadcast Session Transport Request Transfer of NG-RAN [%s]: another MBS Session ID", ran_id);
                group = NGAP_Cause_PR_radioNetwork;
                cause = NGAP_CauseRadioNetwork_unknown_MBS_Session_ID;
                decoded = false;
            } else if (!tunnel_of_tnl_info(transfer.mBS_SessionTNLInfoNGRAN, mbs_sess->location_dependent,
                        mbs_sess->area_session_id, &has_tunnel, &addr, &teid)) {
                decoded = false;    /* a transport layer address or TEID that cannot be read: a syntax error */
            }
        }

        if (decoded) {
            /* TS 38.413 clause 8.17.5.2: "If the Shared NG-U Unicast TNL Information IE is included in the MBS
             * Session TNL Information NG-RAN IE within the MBS Session Transport Request Transfer IE in the
             * BROADCAST SESSION TRANSPORT REQUEST message, the MB-SMF shall use the included information as the
             * downlink termination point for the shared NG-U transport." */
            if (has_tunnel)
                set_dl_tunnel(mbs_sess, amf, ran_id, &addr, teid, tunnel_changes);
            else
                ogs_debug("NG-RAN [%s] offers no N3mb unicast tunnel in its Broadcast Session Transport Request",
                        ran_id);
            if (mbs_sess->location_dependent)
                take_tunnels_of_other_parts(mbs_sess, amf, ran_id, transfer.mBS_SessionTNLInfoNGRAN);
            transport_answer_add(answers, &count, max_answers, info->ran_id,
                    ngap_build_broadcast_transport_response_transfer(mbs_sess->tmgi, mbs_sess->mbs_session_id.nid), false);
        } else {
            transport_answer_add(answers, &count, max_answers, info->ran_id,
                    ngap_build_broadcast_transport_failure_transfer(mbs_sess->tmgi, mbs_sess->mbs_session_id.nid, group, cause), true);
        }

        if (pkbuf)
            ogs_asn_free(&asn_DEF_NGAP_BroadcastTransportRequestTransfer, &transfer);
        if (transfer_tmgi.mbs_service_id)
            ogs_free(transfer_tmgi.mbs_service_id);
        ogs_free(ran_id);
    }

    return count;
}

/* Whether another change of \p changes after the one \p index (or before it, when \p before) is for the same MB-UPF */
static bool change_for_same_mb_upf(const smf_mbs_tunnel_changes_t *changes, int index, bool before)
{
    int i;

    for (i = before ? 0 : index + 1; i < (before ? index : changes->count); i++)
        if (changes->change[i].mb_upf == changes->change[index].mb_upf)
            return true;
    return false;
}

int smf_mbs_sess_send_tunnel_changes(smf_mbs_sess_t *mbs_sess, const smf_mbs_tunnel_changes_t *changes)
{
    int i, failures = 0;

    ogs_assert(mbs_sess);
    ogs_assert(changes);

    for (i = 0; i < changes->count; i++) {
        const smf_mbs_tunnel_change_t *change = &changes->change[i];
        smf_n4mb_modification_t mod;
        smf_mbs_dl_tunnel_t *other = NULL;
        ogs_pfcp_far_t *far = NULL;
        bool unicast = false;
        int previous = smf_mbs_sess_mb_upf_switch(mbs_sess, change->mb_upf);

        /* The PFCP session of an MBS session whose restoration after an MB-UPF restart is pending is not at the MB-UPF
         * yet (TS 23.527 V19.5.0 clause 8.2.2: "the MB-SMF may start restoring the PFCP sessions of the affected MBS
         * sessions in the MB-UPF"), so the changes wait for it. Each MB-UPF has its own. */
        if (mbs_sess->restoring || mbs_sess->relocating) {
            smf_mbs_tunnel_changes_t *deferred = &mbs_sess->deferred_tunnel_changes;

            if (deferred->count >= SMF_MBS_MAX_TUNNEL_CHANGES) {
                ogs_error("mbsSessionRef[%s]: more than %d N3mb DL tunnel changes while the restoration at the MB-UPF "
                        "is pending, one of them is lost", mbs_sess->mbs_session_ref, SMF_MBS_MAX_TUNNEL_CHANGES);
                failures++;
            } else {
                deferred->change[deferred->count++] = *change;
            }
            smf_mbs_sess_mb_upf_switch(mbs_sess, previous);
            continue;
        }

        /* whether this MB-UPF has an N3mb DL tunnel left, after all the changes of the batch */
        ogs_list_for_each(&mbs_sess->dl_tunnel_list, other)
            if (other->mb_upf == change->mb_upf)
                unicast = true;

        memset(&mod, 0, sizeof(mod));
        mod.tunnel = change;

        /* A chargeable event: TS 32.279 V18.1.0 table 5.2.1.2-1 has "Connection established with NG-RAN" and "Connection
         * released with NG-RAN" among the default triggers of the MB-SMF, and table 5.2.1.2-2 for them "Close the counts
         * and start new counts with time stamps"; TS 29.244 V18.10.0 clause 5.34.2.5: the MB-SMF may request the report
         * of the ongoing volume measurement "by setting the QAURR (Query All URRs) flag ... when a chargeable event
         * requiring to close the counts and starts new counts occurs at the MB-SMF ... e.g. upon the occurrence of the
         * Connection established with NG-RAN event." One request of the batch is enough: the MB-UPF reports before it
         * applies the update. Each MB-UPF reports its own counts: the first request to it asks. */
        if (!change_for_same_mb_upf(changes, i, true) && smf_mbs_sess_has_charging_urr(mbs_sess))
            mod.query_all_urrs = true;

        /* TS 29.244 V19.6.0 cl. 5.34.2.2: “the MB-SMF shall send a PFCP Session Modification Request to change the
         * FAR by setting the Apply Action to "MBSU", together with one or more Add MBS Unicast Parameters”. The flag
         * is set with the first tunnel given and cleared with the last one taken away, at the MB-UPF that has the tunnel. */
        ogs_list_for_each(&mbs_sess->pfcp.far_list, far) {
            if (change->has_add && !(far->apply_action & OGS_PFCP_APPLY_ACTION_MBSU)) {
                /* TS 29.244 V19.6.0 clause 8.2.26: “One and only one of the DROP, FORW, BUFF, IPMA, IPMD and (FSSM
                 * and/or MBSU) flags shall be set to "1"”: the DROP of a session whose DL tunnels were not known
                 * gives way to MBSU */
                if (far->apply_action & OGS_PFCP_APPLY_ACTION_DROP)
                    far->apply_action = OGS_PFCP_APPLY_ACTION_MBSU;
                else
                    far->apply_action |= OGS_PFCP_APPLY_ACTION_MBSU;
                mod.update_apply_action = true;
            } else if (!change->has_add && !unicast && !change_for_same_mb_upf(changes, i, false) &&
                    (far->apply_action & OGS_PFCP_APPLY_ACTION_MBSU)) {
                far->apply_action &= ~OGS_PFCP_APPLY_ACTION_MBSU;
                /* TS 29.244 V18.10.0 clause 5.34.2.2: the Apply Action is "DROP", "if only unicast transport is used
                 * over N3mb or N19mb and N3mb/N19mb DL F-TEIDs are not known yet": no LL SSM was assigned to the
                 * session (the MB-UPF gave none) and the last DL tunnel is gone */
                if (!mbs_sess->ll_ssm.dest_ip_addr.ipv4 && !mbs_sess->ll_ssm.dest_ip_addr.ipv6)
                    far->apply_action = OGS_PFCP_APPLY_ACTION_DROP;
                mod.update_apply_action = true;
            }
        }

        /* The MB-UPF holds none of the DL tunnels (it deleted them at the deactivation): the tunnel change waits in the stored tunnels,
         * which the activation provisions. The report of the usage of the URRs is still asked for. Basis: 3GPP TS 29.244 V19.6.0,
         * clause 5.34.2.4. */
        if (mbs_sess->dl_fteids_deleted) {
            mod.tunnel = NULL;
            mod.update_apply_action = false;
            if (!mod.query_all_urrs)
                continue;
        }

        if (smf_5gc_pfcp_n4mb_send_session_modification_request(mbs_sess, &mod) != OGS_OK) {
            ogs_error("The MB-UPF could not be told of the N3mb DL tunnel change [%d] of mbsSessionRef[%s]", i,
                    mbs_sess->mbs_session_ref);
            failures++;
        }
        smf_mbs_sess_mb_upf_switch(mbs_sess, previous);
    }

    return failures;
}

void smf_mbs_sess_send_tunnels_to_added_flows(smf_mbs_sess_t *mbs_sess, const smf_mbs_flow_change_t *flows)
{
    smf_mbs_dl_tunnel_t *tunnel = NULL;
    int eligible = 0, skip;

    ogs_assert(mbs_sess);
    ogs_assert(flows);

    if (!flows->num_added)
        return;
    /* a session of several MB-UPFs keeps the forwarding of its flows as it was */
    if (!ogs_list_empty(&mbs_sess->leg_list))
        return;
    ogs_list_for_each(&mbs_sess->dl_tunnel_list, tunnel)
        if (smf_n4mb_tunnel_for_create_far(mbs_sess, tunnel))
            eligible++;

    /* the Create FAR of a new flow holds the first SMF_N4MB_MAX_UNICAST_PARAMS tunnels: the others follow in an Update FAR of the FARs of the
     * new flows alone, as the MB-UPF refuses an identifier that a FAR has */
    for (skip = SMF_N4MB_MAX_UNICAST_PARAMS; skip < eligible; skip += SMF_N4MB_MAX_UNICAST_PARAMS) {
        smf_n4mb_modification_t mod;

        memset(&mod, 0, sizeof(mod));
        mod.provision_dl_tunnels = true;
        mod.tunnels_skip = skip;
        mod.tunnel_flows = flows;
        if (smf_5gc_pfcp_n4mb_send_session_modification_request(mbs_sess, &mod) != OGS_OK)
            ogs_error("The MB-UPF could not be told of the N3mb DL tunnels for the new flows of mbsSessionRef[%s]",
                    mbs_sess->mbs_session_ref);
    }
}

bool smf_mbs_sess_drop_until_dl_tunnels(smf_mbs_sess_t *mbs_sess)
{
    ogs_pfcp_far_t *far = NULL;
    bool changed = false;

    ogs_assert(mbs_sess);

    if (mbs_sess->ll_ssm.dest_ip_addr.ipv4 || mbs_sess->ll_ssm.dest_ip_addr.ipv6)
        return false;

    ogs_list_for_each(&mbs_sess->pfcp.far_list, far) {
        if (far->apply_action & OGS_PFCP_APPLY_ACTION_FSSM) {
            far->apply_action = OGS_PFCP_APPLY_ACTION_DROP;
            changed = true;
        }
    }
    return changed;
}

/* TS 23.247 V19.3.0 clause 4.3: "Inactive state: Multicast MBS session is established but no MBS data is transmitted
 * to the UEs that have joined the Multicast MBS session." */
bool smf_mbs_sess_forwarding_stopped(const smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    return mbs_sess->service_type && !strcmp(mbs_sess->service_type, "MULTICAST") &&
            (mbs_sess->activity_status == OpenAPI_mbs_session_activity_status_INACTIVE || mbs_sess->no_smf_subscribed);
}

int smf_mbs_sess_send_apply_action(smf_mbs_sess_t *mbs_sess)
{
    smf_n4mb_modification_t mod;
    int rv;

    ogs_assert(mbs_sess);

    memset(&mod, 0, sizeof(mod));
    mod.update_apply_action = true;
    mod.modify_flags = OGS_PFCP_MODIFY_MBS_APPLY_ACTION;
    rv = smf_5gc_pfcp_n4mb_send_session_modification_request(mbs_sess, &mod);
    if (rv != OGS_OK)
        ogs_error("The MB-UPF could not be told of the Apply Action of the FARs of mbsSessionRef[%s]",
                mbs_sess->mbs_session_ref);
    return rv;
}
