/*
 * The Get and Set messages of the TL-Container (TS 29.585 V19.0.0): see tl-container.h.
 */

#include "ogs-pfcp.h"

/* The IE types (clause 8.2.1) */
#define TL_IE_CAUSE                 1
#define TL_IE_REQUESTED_ES          2
#define TL_IE_INTERFACE_ID          3
#define TL_IE_INTERFACE_CAP         4
#define TL_IE_ADD_STREAM            5
#define TL_IE_OTHER_PARAMETERS      6
#define TL_IE_DELETE_STREAM         7
#define TL_IE_DATA_FRAME_SPEC       8
#define TL_IE_TIME_AWARE_OFFSET     9
#define TL_IE_TN_STREAM_ID          10
#define TL_IE_DST_MAC               12
#define TL_IE_SRC_MAC               13
#define TL_IE_VLAN_TAG              14
#define TL_IE_IPV4_TUPLE            15
#define TL_IE_INTERFACE_CONFIG      17

#define TL_HEADER_LEN               8       /* clause 7.1.2.2: the version, the message type, the sequence number and three spare octets */

typedef struct tl_writer_s {
    uint8_t *buf;
    size_t size;
    size_t pos;
    bool failed;
} tl_writer_t;

static void put(tl_writer_t *w, const void *data, size_t len)
{
    if (w->failed || w->pos + len > w->size) {
        w->failed = true;
        return;
    }
    memcpy(w->buf + w->pos, data, len);
    w->pos += len;
}

static void put_u8(tl_writer_t *w, uint8_t v)
{
    put(w, &v, 1);
}

static void put_u16(tl_writer_t *w, uint16_t v)
{
    uint8_t b[2] = { v >> 8, v & 0xff };
    put(w, b, 2);
}

static void put_u32(tl_writer_t *w, uint32_t v)
{
    uint8_t b[4] = { v >> 24, v >> 16, v >> 8, v };
    put(w, b, 4);
}

/* The start of an IE: its type and a length that end_ie() fills in; the position of the length is the result */
static size_t begin_ie(tl_writer_t *w, uint16_t type)
{
    size_t at;

    put_u16(w, type);
    at = w->pos;
    put_u16(w, 0);
    return at;
}

static void end_ie(tl_writer_t *w, size_t at)
{
    uint16_t len;

    if (w->failed)
        return;
    len = w->pos - at - 2;
    w->buf[at] = len >> 8;
    w->buf[at + 1] = len & 0xff;
}

static void put_mac_ie(tl_writer_t *w, uint16_t type, const uint8_t *mac)
{
    size_t at = begin_ie(w, type);
    put(w, mac, 6);
    end_ie(w, at);
}

static void put_vlan_ie(tl_writer_t *w, const ogs_pfcp_tl_vlan_t *vlan)
{
    size_t at = begin_ie(w, TL_IE_VLAN_TAG);

    /* octet 5: the PCP in bits 8 to 6, the DEI in bit 5 (ignored by the receiver) and the VLAN ID from bit 4 to octet 6 bit 1 (clause 8.2.10) */
    put_u8(w, (vlan->pcp << 5) | ((vlan->vid >> 8) & 0x0f));
    put_u8(w, vlan->vid & 0xff);
    end_ie(w, at);
}

static void put_stream_id_ie(tl_writer_t *w, const uint8_t *mac, uint16_t unique_id)
{
    size_t at = begin_ie(w, TL_IE_TN_STREAM_ID);

    put(w, mac, 6);
    put_u16(w, unique_id);
    end_ie(w, at);
}

static void put_stream(tl_writer_t *w, const ogs_pfcp_tl_stream_t *s)
{
    size_t add = begin_ie(w, TL_IE_ADD_STREAM), at;

    put_stream_id_ie(w, s->stream_mac, s->unique_id);

    if (s->has_dst_ipv4) {
        size_t spec = begin_ie(w, TL_IE_DATA_FRAME_SPEC);

        at = begin_ie(w, TL_IE_IPV4_TUPLE);
        put_u8(w, 0x02);            /* DIPA: the destination IPv4 address is present */
        put(w, &s->dst_ipv4, 4);
        end_ie(w, at);
        end_ie(w, spec);
    }

    at = begin_ie(w, TL_IE_INTERFACE_ID);
    put(w, s->interface_mac, 6);
    put_u8(w, strlen(s->interface_name));
    put(w, s->interface_name, strlen(s->interface_name));
    end_ie(w, at);

    if (s->has_config) {
        size_t config = begin_ie(w, TL_IE_INTERFACE_CONFIG);

        if (s->config.has_src_mac)
            put_mac_ie(w, TL_IE_SRC_MAC, s->config.src_mac);
        if (s->config.has_dst_mac)
            put_mac_ie(w, TL_IE_DST_MAC, s->config.dst_mac);
        if (s->config.vlan.present)
            put_vlan_ie(w, &s->config.vlan);
        if (s->config.has_time_aware_offset) {
            at = begin_ie(w, TL_IE_TIME_AWARE_OFFSET);
            put_u32(w, s->config.time_aware_offset);
            end_ie(w, at);
        }
        end_ie(w, config);
    }

    if (s->has_other) {
        at = begin_ie(w, TL_IE_OTHER_PARAMETERS);
        put_u8(w, (s->has_interval ? 0x01 : 0) | (s->has_max_frame_size ? 0x02 : 0));
        if (s->has_interval) {
            put_u32(w, s->interval_numerator);
            put_u32(w, s->interval_denominator);
        }
        if (s->has_max_frame_size)
            put_u16(w, s->max_frame_size);
        end_ie(w, at);
    }

    end_ie(w, add);
}

int ogs_pfcp_tl_encode(const ogs_pfcp_tl_message_t *m, uint8_t *buf, size_t size)
{
    tl_writer_t w = { buf, size, 0, false };
    size_t at;
    int i;

    ogs_assert(m);
    ogs_assert(buf);

    /* the header: the version 1 in bits 8 to 6, the type, the sequence number of three octets, spare (clause 7.1.2.2) */
    put_u8(&w, 1 << 5);
    put_u8(&w, m->type);
    put_u8(&w, m->sequence >> 16);
    put_u16(&w, m->sequence & 0xffff);
    put_u8(&w, 0);
    put_u16(&w, 0);

    switch (m->type) {
    case OGS_PFCP_TL_GET_REQUEST:
        at = begin_ie(&w, TL_IE_REQUESTED_ES);
        put_u8(&w, m->requested & 0x03);
        end_ie(&w, at);
        break;
    case OGS_PFCP_TL_GET_RESPONSE:
        at = begin_ie(&w, TL_IE_CAUSE);
        put_u8(&w, m->cause);
        end_ie(&w, at);
        for (i = 0; i < m->num_of_interface; i++) {
            at = begin_ie(&w, TL_IE_INTERFACE_ID);
            put(&w, m->interface[i].mac, 6);
            put_u8(&w, strlen(m->interface[i].name));
            put(&w, m->interface[i].name, strlen(m->interface[i].name));
            end_ie(&w, at);
        }
        if (m->has_capabilities) {
            at = begin_ie(&w, TL_IE_INTERFACE_CAP);
            put_u8(&w, (m->vlan_tag_capable ? 0x01 : 0) | (m->has_buffer_capability ? 0x02 : 0));
            if (m->has_buffer_capability)
                put_u16(&w, m->buffer_capability);
            end_ie(&w, at);
        }
        break;
    case OGS_PFCP_TL_SET_REQUEST:
        if (m->has_delete) {
            at = begin_ie(&w, TL_IE_DELETE_STREAM);
            put_stream_id_ie(&w, m->delete_stream_mac, m->delete_unique_id);
            end_ie(&w, at);
        }
        if (m->has_add)
            put_stream(&w, &m->add);
        break;
    case OGS_PFCP_TL_SET_RESPONSE:
        at = begin_ie(&w, TL_IE_CAUSE);
        put_u8(&w, m->cause);
        end_ie(&w, at);
        break;
    default:
        return -1;
    }

    return w.failed ? -1 : (int)w.pos;
}

/* ---- decoding ---------------------------------------------------------------------------------------------------------------- */

typedef struct tl_ie_s {
    uint16_t type;
    const uint8_t *value;
    size_t len;
} tl_ie_t;

/* The next IE of buf[*pos..len): its type, length and value; false at the end or when the IE does not fit */
static bool next_ie(const uint8_t *buf, size_t len, size_t *pos, tl_ie_t *ie)
{
    if (*pos + 4 > len)
        return false;
    ie->type = (buf[*pos] << 8) | buf[*pos + 1];
    ie->len = (buf[*pos + 2] << 8) | buf[*pos + 3];
    if (*pos + 4 + ie->len > len)
        return false;
    ie->value = buf + *pos + 4;
    *pos += 4 + ie->len;
    return true;
}

static int get_mac_ie(const tl_ie_t *ie, uint8_t *mac)
{
    if (ie->len < 6)
        return OGS_ERROR;
    memcpy(mac, ie->value, 6);
    return OGS_OK;
}

static int get_vlan_ie(const tl_ie_t *ie, ogs_pfcp_tl_vlan_t *vlan)
{
    if (ie->len < 2)
        return OGS_ERROR;
    vlan->present = true;
    vlan->pcp = ie->value[0] >> 5;
    vlan->vid = ((ie->value[0] & 0x0f) << 8) | ie->value[1];
    return OGS_OK;
}

static int get_interface(const tl_ie_t *ie, ogs_pfcp_tl_interface_t *itf)
{
    size_t name_len;

    if (ie->len < 7)
        return OGS_ERROR;
    name_len = ie->value[6];
    if (7 + name_len > ie->len || name_len > OGS_PFCP_TL_MAX_NAME)
        return OGS_ERROR;
    memcpy(itf->mac, ie->value, 6);
    memcpy(itf->name, ie->value + 7, name_len);
    itf->name[name_len] = '\0';
    return OGS_OK;
}

static int get_stream_id(const tl_ie_t *ie, uint8_t *mac, uint16_t *unique_id)
{
    if (ie->len < 8)
        return OGS_ERROR;
    memcpy(mac, ie->value, 6);
    *unique_id = (ie->value[6] << 8) | ie->value[7];
    return OGS_OK;
}

static int get_stream(const uint8_t *buf, size_t len, ogs_pfcp_tl_stream_t *s)
{
    size_t pos = 0;
    tl_ie_t ie;

    memset(s, 0, sizeof(*s));
    while (next_ie(buf, len, &pos, &ie)) {
        switch (ie.type) {
        case TL_IE_TN_STREAM_ID:
            if (get_stream_id(&ie, s->stream_mac, &s->unique_id) != OGS_OK)
                return OGS_ERROR;
            break;
        case TL_IE_DATA_FRAME_SPEC: {
            size_t p = 0;
            tl_ie_t sub;

            while (next_ie(ie.value, ie.len, &p, &sub)) {
                if (sub.type == TL_IE_IPV4_TUPLE && sub.len >= 5 && (sub.value[0] & 0x02)) {
                    /* SIPA, DIPA: the source address, if present, comes first */
                    size_t off = 1 + ((sub.value[0] & 0x01) ? 4 : 0);

                    if (sub.len < off + 4)
                        return OGS_ERROR;
                    s->has_dst_ipv4 = true;
                    memcpy(&s->dst_ipv4, sub.value + off, 4);
                }
            }
            break;
        }
        case TL_IE_INTERFACE_ID: {
            ogs_pfcp_tl_interface_t itf;

            if (get_interface(&ie, &itf) != OGS_OK)
                return OGS_ERROR;
            memcpy(s->interface_mac, itf.mac, 6);
            memcpy(s->interface_name, itf.name, sizeof(s->interface_name));
            break;
        }
        case TL_IE_INTERFACE_CONFIG: {
            size_t p = 0;
            tl_ie_t sub;

            s->has_config = true;
            while (next_ie(ie.value, ie.len, &p, &sub)) {
                switch (sub.type) {
                case TL_IE_SRC_MAC:
                    s->config.has_src_mac = true;
                    if (get_mac_ie(&sub, s->config.src_mac) != OGS_OK)
                        return OGS_ERROR;
                    break;
                case TL_IE_DST_MAC:
                    s->config.has_dst_mac = true;
                    if (get_mac_ie(&sub, s->config.dst_mac) != OGS_OK)
                        return OGS_ERROR;
                    break;
                case TL_IE_VLAN_TAG:
                    if (get_vlan_ie(&sub, &s->config.vlan) != OGS_OK)
                        return OGS_ERROR;
                    break;
                case TL_IE_TIME_AWARE_OFFSET:
                    if (sub.len < 4)
                        return OGS_ERROR;
                    s->config.has_time_aware_offset = true;
                    s->config.time_aware_offset = ((uint32_t)sub.value[0] << 24) | (sub.value[1] << 16) | (sub.value[2] << 8) | sub.value[3];
                    break;
                default:
                    break;
                }
            }
            break;
        }
        case TL_IE_OTHER_PARAMETERS: {
            size_t off = 1;

            if (ie.len < 1)
                return OGS_ERROR;
            s->has_other = true;
            if (ie.value[0] & 0x01) {
                if (ie.len < off + 8)
                    return OGS_ERROR;
                s->has_interval = true;
                s->interval_numerator = ((uint32_t)ie.value[off] << 24) | (ie.value[off + 1] << 16) | (ie.value[off + 2] << 8) | ie.value[off + 3];
                s->interval_denominator = ((uint32_t)ie.value[off + 4] << 24) | (ie.value[off + 5] << 16) | (ie.value[off + 6] << 8) | ie.value[off + 7];
                off += 8;
            }
            if (ie.value[0] & 0x02) {
                if (ie.len < off + 2)
                    return OGS_ERROR;
                s->has_max_frame_size = true;
                s->max_frame_size = (ie.value[off] << 8) | ie.value[off + 1];
            }
            break;
        }
        default:
            break;
        }
    }
    return OGS_OK;
}

int ogs_pfcp_tl_decode(ogs_pfcp_tl_message_t *m, const uint8_t *buf, size_t len)
{
    size_t pos = TL_HEADER_LEN;
    tl_ie_t ie;

    ogs_assert(m);
    ogs_assert(buf);

    memset(m, 0, sizeof(*m));
    if (len < TL_HEADER_LEN || (buf[0] >> 5) != 1)
        return OGS_ERROR;
    m->type = buf[1];
    m->sequence = ((uint32_t)buf[2] << 16) | (buf[3] << 8) | buf[4];

    while (pos < len) {
        if (!next_ie(buf, len, &pos, &ie))
            return OGS_ERROR;
        switch (ie.type) {
        case TL_IE_CAUSE:
            if (ie.len < 1)
                return OGS_ERROR;
            m->cause = ie.value[0];
            break;
        case TL_IE_REQUESTED_ES:
            if (ie.len < 1)
                return OGS_ERROR;
            m->requested = ie.value[0] & 0x03;
            break;
        case TL_IE_INTERFACE_ID:
            if (m->num_of_interface < OGS_PFCP_TL_MAX_INTERFACE &&
                    get_interface(&ie, &m->interface[m->num_of_interface]) == OGS_OK)
                m->num_of_interface++;
            else
                return OGS_ERROR;
            break;
        case TL_IE_INTERFACE_CAP:
            if (ie.len < 1)
                return OGS_ERROR;
            m->has_capabilities = true;
            m->vlan_tag_capable = ie.value[0] & 0x01;
            if (ie.value[0] & 0x02) {
                if (ie.len < 3)
                    return OGS_ERROR;
                m->has_buffer_capability = true;
                m->buffer_capability = (ie.value[1] << 8) | ie.value[2];
            }
            break;
        case TL_IE_DELETE_STREAM: {
            size_t p = 0;
            tl_ie_t sub;

            while (next_ie(ie.value, ie.len, &p, &sub))
                if (sub.type == TL_IE_TN_STREAM_ID) {
                    if (get_stream_id(&sub, m->delete_stream_mac, &m->delete_unique_id) != OGS_OK)
                        return OGS_ERROR;
                    m->has_delete = true;
                }
            break;
        }
        case TL_IE_ADD_STREAM:
            m->has_add = true;
            if (get_stream(ie.value, ie.len, &m->add) != OGS_OK)
                return OGS_ERROR;
            break;
        default:
            break;
        }
    }
    return OGS_OK;
}
