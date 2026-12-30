/*
 * Registration with AMF re-allocation, the side of the Initial AMF: the RegistrationContextContainer and the
 * N1MessageNotification (TS 29.518 clauses 6.1.6.2.20 and 6.1.6.2.16).
 */

#include "namf-reroute.h"
#include "namf-build.h"

OpenAPI_registration_context_container_t *amf_namf_comm_build_registration_context_container(
        ran_ue_t *ran_ue, OpenAPI_ue_context_t *ue_context)
{
    OpenAPI_registration_context_container_t *container = NULL;
    OpenAPI_global_ran_node_id_t *ran_node_id = NULL;
    OpenAPI_user_location_t *user_location = NULL;
    OpenAPI_nr_location_t *nr_location = NULL;
    amf_gnb_t *gnb = NULL;
    char buf[OGS_ADDRSTRLEN];
    char *ipv4 = NULL, *ipv6 = NULL;

    ogs_assert(ran_ue);

    if (!ue_context)
        return NULL;
    gnb = amf_gnb_find_by_id(ran_ue->gnb_id);
    if (!gnb)
        return NULL;
    ran_node_id = amf_namf_build_gnb_ran_id(gnb);
    if (!ran_node_id)
        return NULL;

    user_location = ogs_calloc(1, sizeof(*user_location));
    ogs_assert(user_location);
    nr_location = ogs_sbi_build_nr_location(&ran_ue->saved.nr_tai, &ran_ue->saved.nr_cgi);
    ogs_assert(nr_location);
    user_location->nr_location = nr_location;

    /* The N2 address of the NG-RAN node, as the family of its association says */
    if (gnb->sctp.addr) {
        if (gnb->sctp.addr->ogs_sa_family == AF_INET)
            ipv4 = ogs_strdup(OGS_ADDR(gnb->sctp.addr, buf));
        else if (gnb->sctp.addr->ogs_sa_family == AF_INET6)
            ipv6 = ogs_strdup(OGS_ADDR(gnb->sctp.addr, buf));
    }

    container = ogs_calloc(1, sizeof(*container));
    ogs_assert(container);
    container->ue_context = ue_context;
    container->an_type = OpenAPI_access_type_3GPP_ACCESS;
    container->an_n2_ap_id = (int)ran_ue->ran_ue_ngap_id;
    container->ran_node_id = ran_node_id;
    container->initial_amf_name = ogs_strdup(amf_self()->amf_name);
    container->user_location = user_location;
    container->an_n2_ipv4_addr = ipv4;
    container->an_n2_ipv6_addr = ipv6;
    if (ran_ue->amf_ue_ngap_id != INVALID_UE_NGAP_ID) {
        container->is_initial_amf_n2_ap_id = true;
        container->initial_amf_n2_ap_id = (int)ran_ue->amf_ue_ngap_id;
    }

    /* The 5G-AN is an MBSR: mbsrNodeInd is true and iabNodeInd is absent. The Initial AMF does not keep the IAB Node
     * Indication of an IAB node that is not an MBSR, so iabNodeInd is not sent.
     * Basis: 3GPP TS 29.518 V19.8.0, clause 6.1.6.2.20. */
    if (ran_ue->mobile_iab_node) {
        container->is_mbsr_node_ind = true;
        container->mbsr_node_ind = true;
    }

    return container;
}

OpenAPI_n1_message_notification_t *amf_namf_comm_build_n1_message_notification(
        ran_ue_t *ran_ue, OpenAPI_ue_context_t *ue_context, const char *n1_content_id)
{
    OpenAPI_registration_context_container_t *container = NULL;
    OpenAPI_n1_message_container_t *n1_container = NULL;
    OpenAPI_ref_to_binary_data_t *content = NULL;

    ogs_assert(n1_content_id);

    container = amf_namf_comm_build_registration_context_container(ran_ue, ue_context);
    if (!container)
        return NULL;

    content = OpenAPI_ref_to_binary_data_create(ogs_strdup(n1_content_id));
    ogs_assert(content);
    n1_container = OpenAPI_n1_message_container_create(OpenAPI_n1_message_class_5GMM, content, NULL, NULL);
    ogs_assert(n1_container);

    /* n1NotifySubscriptionId is absent when the Initial AMF forwards the NAS message to the target AMF.
     * Basis: 3GPP TS 29.518 V19.8.0, clause 6.1.6.2.16. */
    return OpenAPI_n1_message_notification_create(NULL, n1_container, NULL, container, NULL, NULL,
            false, 0, NULL, NULL, NULL, NULL, 0);
}
