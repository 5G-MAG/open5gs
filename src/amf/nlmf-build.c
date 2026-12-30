/*
 * The Nlmf_Location DetermineLocation request of the AMF for a UE, with the Additional ULI of a UE that is served by an MBSR
 * (TS 23.501 clause 5.35A.6, TS 29.572 clause 6.1.6.2.2). The LMF is not part of this project: nothing selects an LMF or sends
 * the request yet.
 */

#include "nlmf-build.h"

/* An NR cell identity of the OpenAPI types from the NR CGI that the NG-RAN node gave */
static OpenAPI_ncgi_t *build_ncgi(const ogs_nr_cgi_t *nr_cgi)
{
    OpenAPI_plmn_id_t *plmn_id = ogs_sbi_build_plmn_id((ogs_plmn_id_t *)&nr_cgi->plmn_id);
    char *nr_cell_id = ogs_uint36_to_0string(nr_cgi->cell_id);

    ogs_assert(plmn_id && nr_cell_id);
    return OpenAPI_ncgi_create(plmn_id, nr_cell_id, NULL);
}

ogs_sbi_request_t *amf_nlmf_location_build_determine_location(amf_ue_t *amf_ue, void *data)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;
    OpenAPI_mbsr_info_t *mbsr_info = NULL;
    OpenAPI_additional_ue_info_t *additional_ue_info = NULL;
    const char *amf_instance_id = NULL;

    (void)data;
    ogs_assert(amf_ue);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.service.name = OpenAPI_service_name_ToString(OpenAPI_service_name_nlmf_loc);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_DETERMINE_LOCATION;

    /* The AMF instance that the LMF uses to forward LCS related N1/N2 messages, the SUPI of the target UE and the serving cell.
     * Basis: 3GPP TS 29.572 V19.7.0, clause 6.1.6.2.2. */
    amf_instance_id = NF_INSTANCE_ID(ogs_sbi_self()->nf_instance);

    /* A UE that is served by a cell of an MBSR: the Additional ULI is the ULI of the IAB-UE, and the AMF may send it.
     * Basis: 3GPP TS 23.501 V19.9.0, clause 5.35A.6. */
    if (amf_self()->mbsr.additional_uli && amf_ue->additional_uli.present) {
        mbsr_info = OpenAPI_mbsr_info_create(NULL, build_ncgi(&amf_ue->nr_cgi));
        additional_ue_info = OpenAPI_additional_ue_info_create(build_ncgi(&amf_ue->additional_uli.cgi), NULL);
        ogs_assert(mbsr_info && additional_ue_info);
    }

    message.InputData = OpenAPI_input_data_create(
            amf_instance_id ? ogs_strdup(amf_instance_id) : NULL,
            amf_ue->supi ? ogs_strdup(amf_ue->supi) : NULL,
            build_ncgi(&amf_ue->nr_cgi), mbsr_info, additional_ue_info,
            ogs_msprintf("%x", AMF_NLMF_LOC_FEATURE_MBSR));
    ogs_assert(message.InputData);

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

    OpenAPI_input_data_free(message.InputData);

    return request;
}
