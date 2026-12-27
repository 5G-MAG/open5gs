/*
 * The CN-TL of the UPF: see tsn-tl.h.
 */

#include "context.h"
#include "tsn-tl.h"

static struct {
    int num_of_interface;
    ogs_pfcp_tl_interface_t interface[OGS_PFCP_TL_MAX_INTERFACE];
    bool vlan_tag_capable;
    bool has_buffer_capability;
    uint16_t buffer_capability;
} config;

bool upf_tsn_enabled(void)
{
    return config.num_of_interface > 0;
}

void upf_tsn_final(void)
{
    memset(&config, 0, sizeof(config));
}

static int parse_mac(const char *text, uint8_t *mac)
{
    unsigned int b[6];
    int i;

    if (!text || sscanf(text, "%x:%x:%x:%x:%x:%x", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) != 6)
        return OGS_ERROR;
    for (i = 0; i < 6; i++)
        mac[i] = b[i];
    return OGS_OK;
}

/*
 * upf.tsn: interface (a list of mac and name: the ES interfaces of the CN-TL), vlan_tag_capable (the interfaces tag and untag frames with a C-TAG
 * of the network; default false) and buffer_ms (the buffer capability of a Talker; absent: not given).
 */
int upf_tsn_parse_config(ogs_yaml_iter_t *iter)
{
    ogs_yaml_iter_t tsn_iter;

    upf_tsn_final();

    ogs_yaml_iter_recurse(iter, &tsn_iter);
    while (ogs_yaml_iter_next(&tsn_iter)) {
        const char *key = ogs_yaml_iter_key(&tsn_iter);

        ogs_assert(key);
        if (!strcmp(key, "interface")) {
            ogs_yaml_iter_t array, item;

            ogs_yaml_iter_recurse(&tsn_iter, &array);
            do {
                const char *mac = NULL, *name = NULL;

                OGS_YAML_ARRAY_NEXT(&array, &item);
                while (ogs_yaml_iter_next(&item)) {
                    const char *k = ogs_yaml_iter_key(&item);

                    ogs_assert(k);
                    if (!strcmp(k, "mac"))
                        mac = ogs_yaml_iter_value(&item);
                    else if (!strcmp(k, "name"))
                        name = ogs_yaml_iter_value(&item);
                    else
                        ogs_warn("unknown key `upf.tsn.interface.%s`", k);
                }
                if (config.num_of_interface >= OGS_PFCP_TL_MAX_INTERFACE ||
                        parse_mac(mac, config.interface[config.num_of_interface].mac) != OGS_OK ||
                        (name && strlen(name) > OGS_PFCP_TL_MAX_NAME)) {
                    ogs_error("Invalid upf.tsn.interface in '%s'", ogs_app()->file);
                    return OGS_ERROR;
                }
                if (name)
                    ogs_cpystrn(config.interface[config.num_of_interface].name, name, sizeof(config.interface[0].name));
                config.num_of_interface++;
            } while (ogs_yaml_iter_type(&array) == YAML_SEQUENCE_NODE);
        } else if (!strcmp(key, "vlan_tag_capable")) {
            config.vlan_tag_capable = ogs_yaml_iter_bool(&tsn_iter);
        } else if (!strcmp(key, "buffer_ms")) {
            const char *v = ogs_yaml_iter_value(&tsn_iter);

            config.has_buffer_capability = true;
            config.buffer_capability = v ? atoi(v) : 0;
        } else {
            ogs_warn("unknown key `upf.tsn.%s`", key);
        }
    }

    /* a UPF with the CN-TL function says so.
     * Basis: 3GPP TS 29.244 V19.6.0, clause 5.26A.1. */
    if (config.num_of_interface > 0)
        ogs_pfcp_self()->up_function_features.cn_tl = 1;

    return OGS_OK;
}

static bool is_interface_of_cn_tl(const uint8_t *mac)
{
    int i;

    for (i = 0; i < config.num_of_interface; i++)
        if (memcmp(config.interface[i].mac, mac, 6) == 0)
            return true;
    return false;
}

static ogs_pfcp_tl_stream_t *find_stream(upf_sess_t *sess, const uint8_t *mac, uint16_t unique_id)
{
    int i;

    for (i = 0; i < UPF_TSN_MAX_STREAM; i++)
        if (sess->tn_stream_used[i] && sess->tn_stream[i].unique_id == unique_id &&
                memcmp(sess->tn_stream[i].stream_mac, mac, 6) == 0)
            return &sess->tn_stream[i];
    return NULL;
}

static void remove_stream(upf_sess_t *sess, ogs_pfcp_tl_stream_t *stream)
{
    sess->tn_stream_used[stream - sess->tn_stream] = false;
}

static uint8_t add_stream(upf_sess_t *sess, const ogs_pfcp_tl_stream_t *stream)
{
    int i;

    /* the interface that transfers the stream has to be one of the CN-TL */
    if (!is_interface_of_cn_tl(stream->interface_mac))
        return OGS_PFCP_TL_CAUSE_INTERFACE_UNAVAILABLE;

    for (i = 0; i < UPF_TSN_MAX_STREAM; i++) {
        if (!sess->tn_stream_used[i]) {
            sess->tn_stream[i] = *stream;
            sess->tn_stream_used[i] = true;
            return OGS_PFCP_TL_CAUSE_ACCEPTED;
        }
    }
    return 69;      /* No resources available */
}

void upf_tsn_handle_container(upf_sess_t *sess, const ogs_pfcp_tlv_tl_container_t *container)
{
    ogs_pfcp_tl_message_t request, response;
    ogs_pfcp_tl_stream_t *old = NULL;
    int i, len;

    ogs_assert(sess);
    ogs_assert(container);

    sess->tl_response_len = 0;
    if (!container->presence || !container->data)
        return;

    /* a UPF without the CN-TL function does not answer */
    if (!upf_tsn_enabled()) {
        ogs_warn("A TL-Container for a UPF that is no CN-TL");
        return;
    }
    if (ogs_pfcp_tl_decode(&request, container->data, container->len) != OGS_OK) {
        ogs_error("The TL-Container is not a message of the protocol of TS 29.585");
        return;
    }

    memset(&response, 0, sizeof(response));
    response.sequence = request.sequence;      /* the response has the sequence number of the request (clause 7.1.2.2) */

    switch (request.type) {
    case OGS_PFCP_TL_GET_REQUEST:
        /* the interface IDs and the capabilities that the SMF/CUC asked for.
         * Basis: 3GPP TS 29.585 V19.0.0, clause 5.2.1.3. */
        response.type = OGS_PFCP_TL_GET_RESPONSE;
        response.cause = OGS_PFCP_TL_CAUSE_ACCEPTED;
        if (request.requested & OGS_PFCP_TL_REQUEST_ITF_ID) {
            response.num_of_interface = config.num_of_interface;
            for (i = 0; i < config.num_of_interface; i++)
                response.interface[i] = config.interface[i];
        }
        if (request.requested & OGS_PFCP_TL_REQUEST_ITF_CAP) {
            response.has_capabilities = true;
            response.vlan_tag_capable = config.vlan_tag_capable;
            response.has_buffer_capability = config.has_buffer_capability;
            response.buffer_capability = config.buffer_capability;
        }
        break;
    case OGS_PFCP_TL_SET_REQUEST:
        /* the stream to delete goes, the one to add is stored; a Delete followed by an Add changes a stream.
         * Basis: 3GPP TS 29.585 V19.0.0, clause 5.2.2.3. */
        response.type = OGS_PFCP_TL_SET_RESPONSE;
        response.cause = OGS_PFCP_TL_CAUSE_ACCEPTED;
        if (request.has_delete) {
            old = find_stream(sess, request.delete_stream_mac, request.delete_unique_id);
            if (old)
                remove_stream(sess, old);
        }
        if (request.has_add) {
            old = find_stream(sess, request.add.stream_mac, request.add.unique_id);
            if (old)
                remove_stream(sess, old);
            response.cause = add_stream(sess, &request.add);
        }
        break;
    default:
        ogs_error("TL-Container message type %d is not one for the CN-TL", request.type);
        return;
    }

    len = ogs_pfcp_tl_encode(&response, sess->tl_response, sizeof(sess->tl_response));
    sess->tl_response_len = len > 0 ? len : 0;
}
