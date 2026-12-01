/*
 * Copyright (C) 2019-2024 by Sukchan Lee <acetcom@gmail.com>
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

#include "ogs-gtp.h"

ogs_pkbuf_t *ogs_gtp2_build_echo_request(
        uint8_t type, uint8_t recovery, uint8_t features)
{
    ogs_gtp2_message_t gtp_message;
    ogs_gtp2_echo_request_t *req = NULL;

    req = &gtp_message.echo_request;
    memset(&gtp_message, 0, sizeof(ogs_gtp2_message_t));

    req->recovery.presence = 1;
    req->recovery.u8 = recovery;

    req->sending_node_features.presence = 1;
    req->sending_node_features.u8 = features;

    gtp_message.h.type = type;
    return ogs_gtp2_build_msg(&gtp_message);
}

ogs_pkbuf_t *ogs_gtp2_build_echo_response(
        uint8_t type, uint8_t recovery, uint8_t features)
{
    ogs_gtp2_message_t gtp_message;
    ogs_gtp2_echo_response_t *rsp = NULL;

    rsp = &gtp_message.echo_response;
    memset(&gtp_message, 0, sizeof(ogs_gtp2_message_t));

    rsp->recovery.presence = 1;
    rsp->recovery.u8 = recovery;

    rsp->sending_node_features.presence = 1;
    rsp->sending_node_features.u8 = features;

    gtp_message.h.type = type;
    return ogs_gtp2_build_msg(&gtp_message);
}

ogs_pkbuf_t *ogs_gtp1_build_error_indication(
        uint32_t teid, ogs_sockaddr_t *addr)
{
    ogs_pkbuf_t *pkbuf = NULL;
    unsigned char *p = NULL;
    int family;

    ogs_assert(addr);

    pkbuf = ogs_pkbuf_alloc(
            NULL, 100 /* enough for Error Indiciation; use smaller buffer */);
    if (!pkbuf) {
        ogs_error("ogs_pkbuf_alloc() failed");
        return NULL;
    }
    ogs_pkbuf_reserve(pkbuf,
            OGS_GTPV1U_HEADER_LEN + /* 8 bytes */
            4 + /* Seq Number(2) + N PDU Number(1) + Ext Header Type(1) */
            4 + /* If 5GC, QFI Extension Header(4) */
            4); /* UDP Port Extension Header(4) */

    /*
     * 8.3 Tunnel Endpoint Identifier Data I
     *
     * Octet 1 : Type = 16 (Decimal)
     * Octet 2-5 : Tunnel Endpoint Identitifer Data I
     */
    ogs_pkbuf_put_u8(pkbuf, 16);
    ogs_pkbuf_put_u32(pkbuf, teid);

    /*
     * 8.4 GTP-U Peer Address
     *
     * Octet 1 : Type = 133 (Decimal)
     * Octet 2-3 : Length
     * Octet 4-n : IPv4 or IPv6 Address
     */
    ogs_pkbuf_put_u8(pkbuf, 133);

    family = addr->ogs_sa_family;
    switch(family) {
    case AF_INET:
        ogs_pkbuf_put_u16(pkbuf, OGS_IPV4_LEN);
        p = ogs_pkbuf_put(pkbuf, OGS_IPV4_LEN);
        memcpy(p, &addr->sin.sin_addr, OGS_IPV4_LEN);
        break;
    case AF_INET6:
        ogs_pkbuf_put_u16(pkbuf, OGS_IPV6_LEN);
        p = ogs_pkbuf_put(pkbuf, OGS_IPV6_LEN);
        memcpy(p, &addr->sin6.sin6_addr, OGS_IPV6_LEN);
        break;
    default:
        ogs_fatal("Unknown family(%d)", family);
        ogs_abort();
        return NULL;
    }

    return pkbuf;
}

static void add_pdu_set_information(const ogs_gtp2_header_desc_t *header_desc, ogs_pkbuf_t *pkbuf);
static void add_dl_qos_monitoring(const ogs_gtp2_header_desc_t *header_desc, ogs_pkbuf_t *pkbuf);

void ogs_gtp2_encapsulate_header(
        ogs_gtp2_header_desc_t *header_desc, ogs_pkbuf_t *pkbuf)
{
    int i;

    ogs_gtp2_header_t gtp_hdesc;
    ogs_gtp2_extension_header_t ext_hdesc;

    ogs_assert(header_desc);

    memset(&gtp_hdesc, 0, sizeof(gtp_hdesc));
    memset(&ext_hdesc, 0, sizeof(ext_hdesc));

    gtp_hdesc.flags = header_desc->flags;
    gtp_hdesc.type = header_desc->type;

    i = 0;

    if (header_desc->qos_flow_identifier) {
        ext_hdesc.array[i].type =
            OGS_GTP2_EXTENSION_HEADER_TYPE_PDU_SESSION_CONTAINER;
        ext_hdesc.array[i].len = 1;
        ext_hdesc.array[i].pdu_type = header_desc->pdu_type;
        ext_hdesc.array[i].qos_flow_identifier =
            header_desc->qos_flow_identifier;
        i++;
    }

    if (header_desc->udp.presence == true) {
        ext_hdesc.array[i].type = OGS_GTP2_EXTENSION_HEADER_TYPE_UDP_PORT;
        ext_hdesc.array[i].len = 1;
        ext_hdesc.array[i].udp_port = htobe16(header_desc->udp.port);
        i++;
    }

    if (header_desc->pdcp_number_presence == true) {
        ext_hdesc.array[i].type = OGS_GTP2_EXTENSION_HEADER_TYPE_PDCP_NUMBER;
        ext_hdesc.array[i].len = 1;
        ext_hdesc.array[i].pdcp_number = htobe16(header_desc->pdcp_number);
        i++;
    }

    ogs_gtp2_fill_header(&gtp_hdesc, &ext_hdesc, pkbuf);

    /* a downlink payload packet that carries a QoS monitoring probe: the PDU Session Container grows by the time stamp */
    if (header_desc->qm.qmp && header_desc->qos_flow_identifier && !header_desc->pdu_set.presence &&
            header_desc->pdu_type == OGS_GTP2_EXTENSION_HEADER_PDU_TYPE_DL_PDU_SESSION_INFORMATION &&
            !header_desc->udp.presence && !header_desc->pdcp_number_presence)
        add_dl_qos_monitoring(header_desc, pkbuf);

    /* the header goes after the PDU Session Container, which must be the last one so far: not with the UDP Port or PDCP Number headers */
    if (header_desc->pdu_set.presence && header_desc->qos_flow_identifier &&
            !header_desc->udp.presence && !header_desc->pdcp_number_presence)
        add_pdu_set_information(header_desc, pkbuf);
}

/*
 * The DL PDU SESSION INFORMATION frame with the QMP field and the DL Sending Time Stamp (TS 38.415 V19.1.0 clause 5.5.2.1, TS 29.281
 * V19.2.0 clause 5.2.2.7) in the PDU Session Container that fill_header has made: the frame is two octets and the time stamp (ten),
 * the extension header twelve octets in all (length 3).
 */
static void add_dl_qos_monitoring(const ogs_gtp2_header_desc_t *header_desc, ogs_pkbuf_t *pkbuf)
{
    const int hlen = OGS_GTPV1U_HEADER_LEN + OGS_GTPV1U_EXTENSION_HEADER_LEN; /* the GTP-U header and its optional fields: the container follows */
    const int old_len = 4, new_len = 12;
    uint8_t *p;
    uint16_t length;
    int k;

    ogs_assert(pkbuf->len >= hlen + old_len);
    p = pkbuf->data;
    ogs_assert(p[hlen - 1] == OGS_GTP2_EXTENSION_HEADER_TYPE_PDU_SESSION_CONTAINER);
    ogs_pkbuf_push(pkbuf, new_len - old_len);
    p = pkbuf->data;
    memmove(p, p + (new_len - old_len), hlen);
    p[hlen] = new_len / 4;
    p[hlen + 1] = (OGS_GTP2_EXTENSION_HEADER_PDU_TYPE_DL_PDU_SESSION_INFORMATION << 4) | 0x08; /* the QMP field */
    p[hlen + 2] = header_desc->qos_flow_identifier & 0x3f;
    for (k = 0; k < 8; k++)
        p[hlen + 3 + k] = (header_desc->qm.dl_sending_ts >> (56 - 8 * k)) & 0xff;
    p[hlen + new_len - 1] = OGS_GTP2_EXTENSION_HEADER_TYPE_NO_MORE_EXTENSION_HEADERS;
    length = (p[2] << 8) | p[3];
    length += new_len - old_len;
    p[2] = length >> 8;
    p[3] = length & 0xff;
}

/*
 * The PDU Set Information Container extension header after the PDU Session Container that fill_header has made (TS 29.281 V19.2.0 clause 5.2.2.8,
 * TS 38.415 V19.1.0 clause 6.5.2.1): the length in units of four octets, the frame padded to n*4-2 octets, the next extension header type 0.
 */
static void add_pdu_set_information(const ogs_gtp2_header_desc_t *header_desc, ogs_pkbuf_t *pkbuf)
{
    const int hlen = OGS_GTPV1U_HEADER_LEN + OGS_GTPV1U_EXTENSION_HEADER_LEN + 4; /* the GTP-U header, its optional fields and the PDU Session Container */
    int content = header_desc->pdu_set.pssize_presence ? 8 : 5;
    int units = (content + 2 + 3) / 4;
    int ext_len = units * 4;
    uint8_t *p;
    uint16_t length;

    ogs_assert(pkbuf->len >= hlen);
    p = pkbuf->data;
    ogs_assert(p[OGS_GTPV1U_HEADER_LEN + OGS_GTPV1U_EXTENSION_HEADER_LEN - 1] ==
            OGS_GTP2_EXTENSION_HEADER_TYPE_PDU_SESSION_CONTAINER);
    ogs_pkbuf_push(pkbuf, ext_len);
    p = pkbuf->data;
    memmove(p, p + ext_len, hlen);
    /* the PDU Session Container announces the new header, which has no successor */
    p[hlen - 1] = OGS_GTP2_EXTENSION_HEADER_TYPE_PDU_SET_INFORMATION_CONTAINER;
    memset(p + hlen, 0, ext_len);
    p[hlen] = units;
    p[hlen + 1] = (header_desc->pdu_set.end_of_data_burst ? 0x08 : 0) | (header_desc->pdu_set.end_pdu ? 0x04 : 0) |
        (header_desc->pdu_set.pssize_presence ? 0x02 : 0);
    p[hlen + 2] = ((header_desc->qos_flow_identifier & 0x3f) << 2) | ((header_desc->pdu_set.pssn >> 8) & 0x03);
    p[hlen + 3] = header_desc->pdu_set.pssn & 0xff;
    p[hlen + 4] = header_desc->pdu_set.psi & 0x0f;
    p[hlen + 5] = header_desc->pdu_set.psn;
    if (header_desc->pdu_set.pssize_presence) {
        p[hlen + 6] = (header_desc->pdu_set.pssize >> 16) & 0xff;
        p[hlen + 7] = (header_desc->pdu_set.pssize >> 8) & 0xff;
        p[hlen + 8] = header_desc->pdu_set.pssize & 0xff;
    }
    /* the length field of the GTP-U header counts what follows its first eight octets */
    length = (p[2] << 8) | p[3];
    length += ext_len;
    p[2] = length >> 8;
    p[3] = length & 0xff;
}

void ogs_gtp2_fill_header(
        ogs_gtp2_header_t *gtp_hdesc, ogs_gtp2_extension_header_t *ext_hdesc,
        ogs_pkbuf_t *pkbuf)
{
    ogs_gtp2_header_t *gtp_h = NULL;
    uint8_t flags;
    uint8_t gtp_hlen = 0;
    int i;

    ogs_assert(gtp_hdesc);
    ogs_assert(ext_hdesc);
    ogs_assert(pkbuf);

    /* Processing GTP Flags */
    flags = gtp_hdesc->flags;
    flags |= OGS_GTPU_FLAGS_V | OGS_GTPU_FLAGS_PT;
    if (ext_hdesc->array[0].type && ext_hdesc->array[0].len)
        flags |= OGS_GTPU_FLAGS_E;

    /* Define GTP Header Size */
    if (flags & OGS_GTPU_FLAGS_E) {

        gtp_hlen = OGS_GTPV1U_HEADER_LEN+OGS_GTPV1U_EXTENSION_HEADER_LEN;

        i = 0;
        while (i < OGS_GTP2_NUM_OF_EXTENSION_HEADER &&
                ext_hdesc->array[i].len) {
            gtp_hlen += (ext_hdesc->array[i].len*4);
            i++;
        }

    } else if (flags & (OGS_GTPU_FLAGS_S|OGS_GTPU_FLAGS_PN))
        gtp_hlen = OGS_GTPV1U_HEADER_LEN+OGS_GTPV1U_EXTENSION_HEADER_LEN;
    else
        gtp_hlen = OGS_GTPV1U_HEADER_LEN;

    ogs_pkbuf_push(pkbuf, gtp_hlen);

    /* Fill GTP Header */
    gtp_h = (ogs_gtp2_header_t *)pkbuf->data;
    ogs_assert(gtp_h);
    memset(gtp_h, 0, gtp_hlen);

    gtp_h->flags = flags;
    gtp_h->type = gtp_hdesc->type;

    if (gtp_h->type == OGS_GTPU_MSGTYPE_ECHO_REQ ||
        gtp_h->type == OGS_GTPU_MSGTYPE_ECHO_RSP ||
        gtp_h->type == OGS_GTPU_MSGTYPE_ERR_IND) {
        /*
         * TS29.281 5.1 General format in GTP-U header
         *
         * - The Echo Request/Response and Supported Extension Headers
         *   notification messages, where the Tunnel Endpoint Identifier
         *   shall be set to all zeroes.
         * - The Error Indication message where the Tunnel Endpoint Identifier
         *   shall be set to all zeros.
         */
    }

    /*
     * TS29.281 5.1 General format in GTP-U header
     *
     * Length: This field indicates the length in octets of the payload,
     * i.e. the rest of the packet following the mandatory part of
     * the GTP header (that is the first 8 octets). The Sequence Number,
     * the N-PDU Number or any Extension headers shall be considered
     * to be part of the payload, i.e. included in the length count.
     */
    gtp_h->length = htobe16(pkbuf->len - OGS_GTPV1U_HEADER_LEN);

    /* Fill Extention Header */
    if (gtp_h->flags & OGS_GTPU_FLAGS_E) {
        uint8_t *ext_h = (uint8_t *)(pkbuf->data +
                    OGS_GTPV1U_HEADER_LEN + OGS_GTPV1U_EXTENSION_HEADER_LEN);
        ogs_assert(ext_h);

        /* Copy Header Type */
        *(ext_h-1) = ext_hdesc->array[0].type;

        i = 0;
        while (i < OGS_GTP2_NUM_OF_EXTENSION_HEADER &&
                ext_hdesc->array[i].len &&
                (ext_h - pkbuf->data) < gtp_hlen) {
            int len = ext_hdesc->array[i].len*4;

            /* Copy Header Content */
            memcpy(ext_h, &ext_hdesc->array[i].len, len-1);

            /* Check if Next Header is Available */
            if ((i + 1) < OGS_GTP2_NUM_OF_EXTENSION_HEADER &&
                    ext_hdesc->array[i+1].len)
                ext_h[len-1] = ext_hdesc->array[i+1].type;
            else
                ext_h[len-1] =
                    OGS_GTP2_EXTENSION_HEADER_TYPE_NO_MORE_EXTENSION_HEADERS;

            ext_h += len;
            i++;
        }
    }
}
