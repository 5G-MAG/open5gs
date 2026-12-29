/*
 * The NW-TT of the UPF: see nw-tt.h.
 */

#include <net/if.h>

#include "context.h"
#include "nw-tt.h"
#include "ptp.h"

/* TS 24.539 V19.3.0: clause 9.5A message identities, clause 9.5B operation codes and parameter names, clause 9.15 PTP instance parameters */
#define MANAGE_COMMAND          0x01
#define MANAGE_COMPLETE         0x02
#define OP_GET_CAPABILITIES     0x01
#define OP_READ                 0x02
#define OP_SET                  0x03
#define OP_SUBSCRIBE            0x04
#define OP_UNSUBSCRIBE          0x05
#define OP_SELECTIVE_READ       0x06
#define OP_SELECTIVE_SUBSCRIBE  0x07
#define OP_SELECTIVE_UNSUBSCRIBE 0x08
#define OP_DELETE_ENTRY         0x09
#define PARAM_SUPPORTED_TRANSPORT_TYPES     0x0075
#define PARAM_PTP_INSTANCE_SPECIFICATION    0x007c
#define PTP_PARAM_TRANSPORT_TYPE            0x0002
#define IEI_CAPABILITY          0x70
#define IEI_STATUS              0x71
#define IEI_UPDATE_RESULT       0x72
/* the User plane node management service cause of clauses 9.5D and 9.5E */
#define CAUSE_NOT_SUPPORTED     0x01
#define CAUSE_INVALID_VALUE     0x02
#define CAUSE_PROTOCOL_ERROR    0x6f
/* the transport types, as clauses 9.5B and 9.15 encode them */
#define TRANSPORT_IPV4          0
#define TRANSPORT_IPV6          1
#define TRANSPORT_ETHERNET      2
#define NUM_TRANSPORT_TYPES     3

#define MAX_INSTANCES           8
#define MAX_VALUE               255     /* the length of a parameter value in the update result is one octet */
#define BUFFER                  512

typedef struct ptp_instance_s {
    uint16_t    id;
    bool        has_transport;
    uint8_t     transport;
} ptp_instance_t;

static struct {
    bool            enabled;
    bool            supported[NUM_TRANSPORT_TYPES];
    int             num_of_instance;
    ptp_instance_t  instance[MAX_INSTANCES];
} nwtt;

bool upf_nwtt_enabled(void)
{
    return nwtt.enabled;
}

void upf_nwtt_final(void)
{
    memset(&nwtt, 0, sizeof(nwtt));
    upf_ptp_config_reset();
}

/*
 * upf.nw_tt.ptp.transport_types: the transport types of the PTP instances that the NW-TT supports, of ipv4 (UDP over IPv4), ipv6 (UDP
 * over IPv6) and ethernet; absent: the three that TS 23.501 clause K.2.2.6 lists.
 * upf.nw_tt.ptp.interface: the device of the PTP port of the NW-TT, where the PTP instances run (src/upf/ptp.c); domain: the domain number
 * of the PTP instances (default 0); delay_req_interval_ms: the interval of the Delay_Req messages (default 1000).
 */
int upf_nwtt_parse_config(ogs_yaml_iter_t *iter)
{
    ogs_yaml_iter_t nw_iter;
    bool listed = false;

    upf_nwtt_final();

    ogs_yaml_iter_recurse(iter, &nw_iter);
    while (ogs_yaml_iter_next(&nw_iter)) {
        const char *key = ogs_yaml_iter_key(&nw_iter);

        ogs_assert(key);
        if (!strcmp(key, "ptp")) {
            ogs_yaml_iter_t ptp_iter;

            if (ogs_yaml_iter_type(&nw_iter) != YAML_MAPPING_NODE)
                continue;
            ogs_yaml_iter_recurse(&nw_iter, &ptp_iter);
            while (ogs_yaml_iter_next(&ptp_iter)) {
                const char *k = ogs_yaml_iter_key(&ptp_iter);

                ogs_assert(k);
                if (!strcmp(k, "transport_types")) {
                    ogs_yaml_iter_t item;

                    ogs_yaml_iter_recurse(&ptp_iter, &item);
                    do {
                        const char *v;

                        if (ogs_yaml_iter_type(&item) == YAML_SEQUENCE_NODE) {
                            if (!ogs_yaml_iter_next(&item))
                                break;
                        }
                        v = ogs_yaml_iter_value(&item);
                        if (v && !strcmp(v, "udp_ipv4"))
                            nwtt.supported[TRANSPORT_IPV4] = true;
                        else if (v && !strcmp(v, "udp_ipv6"))
                            nwtt.supported[TRANSPORT_IPV6] = true;
                        else if (v && !strcmp(v, "ethernet"))
                            nwtt.supported[TRANSPORT_ETHERNET] = true;
                        else {
                            ogs_error("Invalid upf.nw_tt.ptp.transport_types in '%s': udp_ipv4, udp_ipv6 or ethernet", ogs_app()->file);
                            return OGS_ERROR;
                        }
                        listed = true;
                    } while (ogs_yaml_iter_type(&item) == YAML_SEQUENCE_NODE);
                } else if (!strcmp(k, "interface")) {
                    const char *v = ogs_yaml_iter_value(&ptp_iter);

                    if (!v || !*v || strlen(v) >= IFNAMSIZ) {
                        ogs_error("Invalid upf.nw_tt.ptp.interface in '%s': a device name", ogs_app()->file);
                        return OGS_ERROR;
                    }
                    upf_ptp_config(v, -1, 0);
                } else if (!strcmp(k, "domain")) {
                    const char *v = ogs_yaml_iter_value(&ptp_iter);
                    int domain = v ? atoi(v) : -1;

                    if (!v || domain < 0 || domain > 255) {
                        ogs_error("Invalid upf.nw_tt.ptp.domain in '%s': 0 to 255", ogs_app()->file);
                        return OGS_ERROR;
                    }
                    upf_ptp_config(NULL, domain, 0);
                } else if (!strcmp(k, "delay_req_interval_ms")) {
                    const char *v = ogs_yaml_iter_value(&ptp_iter);
                    int ms = v ? atoi(v) : 0;

                    if (ms < 10 || ms > 60000) {
                        ogs_error("Invalid upf.nw_tt.ptp.delay_req_interval_ms in '%s': 10 to 60000", ogs_app()->file);
                        return OGS_ERROR;
                    }
                    upf_ptp_config(NULL, -1, ms);
                } else {
                    ogs_warn("unknown key `upf.nw_tt.ptp.%s`", k);
                }
            }
        } else {
            ogs_warn("unknown key `upf.nw_tt.%s`", key);
        }
    }
    if (!listed)
        memset(nwtt.supported, 1, sizeof(nwtt.supported));

    /* a UPF with the NW-TT function says that it supports TSC.
     * Basis: 3GPP TS 29.244 V19.6.0, clause 5.26.3.1. */
    nwtt.enabled = true;
    ogs_pfcp_self()->up_function_features.tscu = 1;
    return OGS_OK;
}

/* ---- the answer ---------------------------------------------------------------------------------------------------------- */

/* The parameters of one of the IEs of the answer: the ones that went well, and the causes of the ones that did not */
typedef struct result_s {
    int         count;
    uint8_t     values[BUFFER];
    size_t      values_len;
    uint8_t     errors[64];
    size_t      errors_len;
} result_t;

static uint16_t be16(const uint8_t *p)
{
    return (p[0] << 8) | p[1];
}

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = v >> 8;
    p[1] = v & 0xff;
}

static void result_error(result_t *r, uint16_t name, uint8_t cause)
{
    if (r->errors_len + 3 > sizeof(r->errors))
        return;
    put16(r->errors + r->errors_len, name);
    r->errors[r->errors_len + 2] = cause;
    r->errors_len += 3;
}

/* A parameter that was read: the length is two octets (clause 9.5D), the one of an update is one octet (clause 9.5E) */
static void result_value(result_t *r, uint16_t name, const uint8_t *value, size_t len, bool long_length)
{
    size_t head = long_length ? 4 : 3;

    if (r->values_len + head + len > sizeof(r->values)) {
        result_error(r, name, CAUSE_PROTOCOL_ERROR);
        return;
    }
    put16(r->values + r->values_len, name);
    if (long_length)
        put16(r->values + r->values_len + 2, len);
    else
        r->values[r->values_len + 2] = len;
    memcpy(r->values + r->values_len + head, value, len);
    r->values_len += head + len;
    r->count++;
}

static size_t put_ie(uint8_t *out, size_t out_size, uint8_t iei, const result_t *r)
{
    size_t len = 1 + r->values_len + r->errors_len;

    if (3 + len > out_size)
        return 0;
    out[0] = iei;
    put16(out + 1, len);
    out[3] = r->count;
    memcpy(out + 4, r->values, r->values_len);
    memcpy(out + 4 + r->values_len, r->errors, r->errors_len);
    return 3 + len;
}

/* ---- the parameters ------------------------------------------------------------------------------------------------------ */

/* The value of the PTP instance specification: the PTP instances as the PTP instance list of clause 9.15 has them */
static size_t ptp_instances_value(uint8_t *out, size_t out_size)
{
    size_t off = 0;
    int i;

    for (i = 0; i < nwtt.num_of_instance; i++) {
        const ptp_instance_t *inst = &nwtt.instance[i];
        size_t len = 2 + (inst->has_transport ? 4 : 0);

        if (off + 2 + len > out_size)
            break;
        put16(out + off, len);
        put16(out + off + 2, inst->id);
        off += 4;
        if (inst->has_transport) {
            put16(out + off, PTP_PARAM_TRANSPORT_TYPE);
            out[off + 2] = 1;
            out[off + 3] = inst->transport;
            off += 4;
        }
    }
    return off;
}

static size_t supported_transport_types_value(uint8_t *out)
{
    size_t n = 0;
    int i;

    for (i = 0; i < NUM_TRANSPORT_TYPES; i++)
        if (nwtt.supported[i])
            out[n++] = i;
    return n;
}

/*
 * The PTP instance specification that the TSN AF sets: for each PTP instance, the transport type it is configured to use. The
 * transport type has to be one that the NW-TT supports, and these are among the three of the clause; the PTP instance is not
 * changed when the value is not one of them. The other parameters of a PTP instance are not held by the UPF: they are refused.
 * Returns 0 when all of it was applied, else the cause, and nothing was changed.
 * Basis: 3GPP TS 23.501 V19.9.0, clause K.2.2.6.
 */
static int ptp_instances_set(const uint8_t *value, size_t len)
{
    ptp_instance_t staged[MAX_INSTANCES];
    int num = 0, cause = 0, i, j;
    size_t off = 0;

    while (off < len && !cause) {
        size_t ilen, end;
        ptp_instance_t *inst;

        if (off + 4 > len || num >= MAX_INSTANCES)
            return CAUSE_INVALID_VALUE;
        ilen = be16(value + off);
        if (ilen < 2 || off + 2 + ilen > len)
            return CAUSE_INVALID_VALUE;
        inst = &staged[num++];
        memset(inst, 0, sizeof(*inst));
        inst->id = be16(value + off + 2);
        end = off + 2 + ilen;
        off += 4;
        while (off < end) {
            uint16_t name;
            size_t plen;

            if (off + 3 > end)
                return CAUSE_INVALID_VALUE;
            name = be16(value + off);
            plen = value[off + 2];
            off += 3;
            if (off + plen > end)
                return CAUSE_INVALID_VALUE;
            if (name == PTP_PARAM_TRANSPORT_TYPE) {
                if (plen != 1 || value[off] >= NUM_TRANSPORT_TYPES || !nwtt.supported[value[off]])
                    return CAUSE_INVALID_VALUE;
                inst->has_transport = true;
                inst->transport = value[off];
            } else {
                cause = CAUSE_NOT_SUPPORTED;
            }
            off += plen;
        }
    }
    if (cause)
        return cause;

    for (i = 0; i < num; i++) {
        for (j = 0; j < nwtt.num_of_instance; j++)
            if (nwtt.instance[j].id == staged[i].id)
                break;
        if (j == nwtt.num_of_instance) {
            if (nwtt.num_of_instance >= MAX_INSTANCES)
                return CAUSE_INVALID_VALUE;
            nwtt.instance[nwtt.num_of_instance++] = staged[i];
        } else if (staged[i].has_transport) {
            nwtt.instance[j].has_transport = true;
            nwtt.instance[j].transport = staged[i].transport;
        }
        /* the PTP instance runs with the transport type it is configured with */
        if (staged[i].has_transport)
            upf_ptp_instance(staged[i].id, staged[i].transport);
    }
    return 0;
}

/* ---- the command --------------------------------------------------------------------------------------------------------- */

/*
 * The operations of the MANAGE USER PLANE NODE COMMAND, in order: what is read goes to the User plane node status IE, what is set to
 * the update result IE, and the capabilities to the capability IE.
 * Basis: 3GPP TS 24.539 V19.3.0, clause 6.3.1.3.
 */
int upf_nwtt_handle_umic(const uint8_t *in, size_t len, uint8_t *out, size_t out_size)
{
    result_t *status = NULL, *update = NULL;
    uint8_t buf[BUFFER];
    bool want_capabilities = false;
    size_t off, end, n, answer = 0;

    if (!nwtt.enabled || len < 3 || in[0] != MANAGE_COMMAND || out_size < 1)
        return 0;
    end = 3 + be16(in + 1);
    if (end > len)
        return 0;

    status = ogs_calloc(1, sizeof(*status));
    update = ogs_calloc(1, sizeof(*update));
    ogs_assert(status && update);

    off = 3;
    while (off < end) {
        uint8_t op = in[off++];
        uint16_t name = 0;
        const uint8_t *value = NULL;
        size_t vlen = 0;

        if (op != OP_GET_CAPABILITIES) {
            if (off + 2 > end)
                break;
            name = be16(in + off);
            off += 2;
            if (op == OP_SET || op == OP_SELECTIVE_READ || op == OP_SELECTIVE_SUBSCRIBE || op == OP_SELECTIVE_UNSUBSCRIBE ||
                    op == OP_DELETE_ENTRY) {
                if (off + 2 > end)
                    break;
                vlen = be16(in + off);
                off += 2;
                if (off + vlen > end)
                    break;
                value = in + off;
                off += vlen;
            }
        }

        switch (op) {
        case OP_GET_CAPABILITIES:
            want_capabilities = true;
            break;
        case OP_READ:
            if (name == PARAM_SUPPORTED_TRANSPORT_TYPES) {
                n = supported_transport_types_value(buf);
                result_value(status, name, buf, n, true);
            } else if (name == PARAM_PTP_INSTANCE_SPECIFICATION) {
                n = ptp_instances_value(buf, sizeof(buf));
                result_value(status, name, buf, n, true);
            } else {
                result_error(status, name, CAUSE_NOT_SUPPORTED);
            }
            break;
        case OP_SET:
            if (name == PARAM_PTP_INSTANCE_SPECIFICATION) {
                int cause = vlen > MAX_VALUE ? CAUSE_INVALID_VALUE : ptp_instances_set(value, vlen);

                if (cause)
                    result_error(update, name, cause);
                else
                    result_value(update, name, value, vlen, false);
            } else {
                result_error(update, name, CAUSE_NOT_SUPPORTED);
            }
            break;
        case OP_SELECTIVE_READ:
            result_error(status, name, CAUSE_PROTOCOL_ERROR);
            break;
        case OP_DELETE_ENTRY:
            result_error(update, name, CAUSE_PROTOCOL_ERROR);
            break;
        default:
            /* the subscriptions: no parameter of the NW-TT changes but by a command of the TSN AF, so no notification is ever due */
            break;
        }
    }

    out[0] = MANAGE_COMPLETE;
    answer = 1;
    if (want_capabilities && answer + 3 + 2 * 2 <= out_size) {
        out[answer] = IEI_CAPABILITY;
        put16(out + answer + 1, 4);
        put16(out + answer + 3, PARAM_SUPPORTED_TRANSPORT_TYPES);
        put16(out + answer + 5, PARAM_PTP_INSTANCE_SPECIFICATION);
        answer += 7;
    }
    if (status->count || status->errors_len)
        answer += put_ie(out + answer, out_size - answer, IEI_STATUS, status);
    if (update->count || update->errors_len)
        answer += put_ie(out + answer, out_size - answer, IEI_UPDATE_RESULT, update);

    ogs_free(status);
    ogs_free(update);
    return answer;
}

void upf_nwtt_handle_container(upf_sess_t *sess, const ogs_pfcp_tlv_tsc_management_information_ie_within_pfcp_session_modification_request_t *tsc)
{
    const ogs_pfcp_tlv_user_plane_node_management_information_container_t *umic;

    ogs_assert(sess);
    ogs_assert(tsc);

    sess->umic_response_len = 0;
    umic = &tsc->user_plane_node_management_information_container;
    if (!tsc->presence || !umic->presence || !umic->data)
        return;

    /* the User Plane Node Management Information Container of the SMF is the command of the TSN AF for the NW-TT, and its answer goes back.
     * Basis: 3GPP TS 29.244 V19.6.0, clause 5.26.3.1. */
    sess->umic_response_len = upf_nwtt_handle_umic(umic->data, umic->len, sess->umic_response, sizeof(sess->umic_response));
}
