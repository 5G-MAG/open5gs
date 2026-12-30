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
#include "gsm-build.h"
#include "mbs-ctxcons.h"
#include "mbs-join.h"
#include "mbs-nas.h"
#include "mbs-security.h"
#include "namf-build.h"
#include "sbi-path.h"

/* Overwrites a key string before it is freed, in a way the compiler does not drop */
static void wipe(char *text)
{
    volatile char *p = text;

    if (!text)
        return;
    while (*p)
        *p++ = 0;
}

/* The characters of a JSON string: the bytes that do not continue a UTF-8 sequence */
static size_t json_string_length(const char *text)
{
    size_t n = 0;

    for (; *text; text++) {
        if (((unsigned char)*text & 0xC0) != 0x80)
            n++;
    }
    return n;
}

/* Whether the Base64 text encodes exactly \p length bytes */
static bool base64_length_is(const char *text, int length)
{
    return text && ogs_base64_decoded_size(text) == length;
}

bool smf_mbs_security_context_check(const OpenAPI_mbs_security_context_t *context, const char **detail)
{
    OpenAPI_lnode_t *node, *other;
    int count = 0;

    ogs_assert(detail);
    *detail = NULL;

    if (!context || !context->key_list || !context->key_list->count) {
        *detail = "[mbsSecurityContext/keyList] has no entry";
        return false;
    }

    OpenAPI_list_for_each(context->key_list, node) {
        OpenAPI_map_t *entry = node->data;
        OpenAPI_mbs_key_info_t *info = entry ? entry->value : NULL;

        if (!entry || !entry->key || !info) {
            *detail = "an entry of [mbsSecurityContext/keyList] is not a key information";
            return false;
        }
        if (json_string_length(entry->key) > SMF_MBS_SECURITY_KEY_NAME_MAX) {
            *detail = "a key of [mbsSecurityContext/keyList] has more than 32 characters";
            return false;
        }
        for (other = node->next; other; other = other->next) {
            OpenAPI_map_t *later = other->data;

            if (later && later->key && strcmp(later->key, entry->key) == 0) {
                *detail = "a key of [mbsSecurityContext/keyList] is not unique";
                return false;
            }
        }
        if (!base64_length_is(info->key_domain_id, SMF_MBS_SECURITY_KEY_DOMAIN_ID_LEN)) {
            *detail = "[keyDomainId] is not the Base64 of 3 bytes";
            return false;
        }
        if (!base64_length_is(info->msk_id, SMF_MBS_SECURITY_MSK_ID_LEN)) {
            *detail = "[mskID] is not the Base64 of 4 bytes";
            return false;
        }
        if (!base64_length_is(info->msk, SMF_MBS_SECURITY_MSK_LEN)) {
            *detail = "[msk] is missing or is not the Base64 of 16 bytes";
            return false;
        }
        /* TS 29.571 V19.8.0 table 5.9.4.13-1: mskLifetime is a DateTime */
        if (info->msk_lifetime && !smf_is_date_time(info->msk_lifetime)) {
            *detail = "[mskLifetime] is not a date-time";
            return false;
        }
        if (info->mtk_id && !base64_length_is(info->mtk_id, SMF_MBS_SECURITY_MTK_ID_LEN)) {
            *detail = "[mtkID] is not the Base64 of 2 bytes";
            return false;
        }
        if (info->mtk && !base64_length_is(info->mtk, SMF_MBS_SECURITY_MTK_LEN)) {
            *detail = "[mtk] is not the Base64 of 16 bytes";
            return false;
        }
        count++;
    }

    return count > 0;
}

static char *dup_or_null(const char *text)
{
    return text ? ogs_strdup(text) : NULL;
}

OpenAPI_mbs_security_context_t *smf_mbs_security_context_copy(const OpenAPI_mbs_security_context_t *context)
{
    OpenAPI_list_t *list;
    OpenAPI_lnode_t *node;

    if (!context || !context->key_list)
        return NULL;

    list = OpenAPI_list_create();
    ogs_assert(list);
    OpenAPI_list_for_each(context->key_list, node) {
        OpenAPI_map_t *entry = node->data;
        OpenAPI_mbs_key_info_t *info = entry ? entry->value : NULL;

        if (!entry || !entry->key || !info)
            continue;
        OpenAPI_list_add(list, OpenAPI_map_create(ogs_strdup(entry->key),
                OpenAPI_mbs_key_info_create(dup_or_null(info->key_domain_id), dup_or_null(info->msk_id),
                    dup_or_null(info->msk), dup_or_null(info->msk_lifetime), dup_or_null(info->mtk_id),
                    dup_or_null(info->mtk))));
    }

    return OpenAPI_mbs_security_context_create(list);
}

void smf_mbs_security_context_free(OpenAPI_mbs_security_context_t *context)
{
    OpenAPI_lnode_t *node;

    if (!context)
        return;
    if (context->key_list) {
        OpenAPI_list_for_each(context->key_list, node) {
            OpenAPI_map_t *entry = node->data;
            OpenAPI_mbs_key_info_t *info = entry ? entry->value : NULL;

            if (info) {
                wipe(info->msk);
                wipe(info->mtk);
            }
        }
    }
    OpenAPI_mbs_security_context_free(context);
}

/* Whether the key information of \p list holds the key domain ID, the MSK ID and the MSK of \p info */
static bool keys_in(const OpenAPI_list_t *list, const OpenAPI_mbs_key_info_t *info)
{
    OpenAPI_lnode_t *node;

    if (!list)
        return false;
    OpenAPI_list_for_each(list, node) {
        OpenAPI_map_t *entry = node->data;
        OpenAPI_mbs_key_info_t *other = entry ? entry->value : NULL;

        if (other && other->key_domain_id && info->key_domain_id && other->msk_id && info->msk_id &&
                strcmp(other->key_domain_id, info->key_domain_id) == 0 && strcmp(other->msk_id, info->msk_id) == 0 &&
                ((!other->msk && !info->msk) || (other->msk && info->msk && strcmp(other->msk, info->msk) == 0)))
            return true;
    }
    return false;
}

static bool all_keys_in(const OpenAPI_mbs_security_context_t *from, const OpenAPI_mbs_security_context_t *in)
{
    OpenAPI_lnode_t *node;

    if (!from || !from->key_list)
        return true;
    OpenAPI_list_for_each(from->key_list, node) {
        OpenAPI_map_t *entry = node->data;

        if (entry && entry->value && !keys_in(in ? in->key_list : NULL, entry->value))
            return false;
    }
    return true;
}

bool smf_mbs_security_msk_differs(const OpenAPI_mbs_security_context_t *a, const OpenAPI_mbs_security_context_t *b)
{
    return !all_keys_in(a, b) || !all_keys_in(b, a);
}

void smf_mbs_sess_set_security_context(smf_mbs_sess_t *mbs_sess, OpenAPI_mbs_security_context_t *context)
{
    ogs_assert(mbs_sess);

    if (mbs_sess->security_context && mbs_sess->security_context != context)
        smf_mbs_security_context_free(mbs_sess->security_context);
    mbs_sess->security_context = context;

    /* the Received MBS containers built from now on carry the keys of the joins they accept */
    if (context)
        smf_mbs_nas_set_container_hook(smf_mbs_security_attach_containers);
}

bool smf_mbs_sess_take_security_context(smf_mbs_sess_t *mbs_sess, OpenAPI_ext_mbs_session_t *ext_session, bool is_multicast)
{
    ogs_assert(mbs_sess);
    ogs_assert(ext_session);

    /* Only a multicast MBS session has a security context: the MBSF gives it in the Create request and a broadcast session has none.
     * Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.2.1. */
    if (is_multicast && ext_session->mbs_security_context)
        smf_mbs_sess_set_security_context(mbs_sess, smf_mbs_security_context_copy(ext_session->mbs_security_context));

    return mbs_sess->security_context != NULL;
}

uint8_t *smf_mbs_security_build_nas_container(const OpenAPI_mbs_security_context_t *context, uint16_t *length)
{
    OpenAPI_lnode_t *node;
    uint8_t *buffer, *p;
    int count = 0;

    ogs_assert(length);
    *length = 0;

    if (!context || !context->key_list)
        return NULL;

    /* the number of MBS security keys sets is one octet */
    OpenAPI_list_for_each(context->key_list, node) {
        OpenAPI_map_t *entry = node->data;
        OpenAPI_mbs_key_info_t *info = entry ? entry->value : NULL;

        if (info && base64_length_is(info->key_domain_id, SMF_MBS_SECURITY_KEY_DOMAIN_ID_LEN) &&
                base64_length_is(info->msk_id, SMF_MBS_SECURITY_MSK_ID_LEN) &&
                base64_length_is(info->msk, SMF_MBS_SECURITY_MSK_LEN) && count < 255)
            count++;
    }
    if (!count)
        return NULL;

    buffer = ogs_malloc(1 + count * SMF_MBS_SECURITY_NAS_KEYS_SET_LEN);
    ogs_assert(buffer);
    p = buffer;
    *p++ = (uint8_t)count;

    OpenAPI_list_for_each(context->key_list, node) {
        OpenAPI_map_t *entry = node->data;
        OpenAPI_mbs_key_info_t *info = entry ? entry->value : NULL;

        if (!info || !base64_length_is(info->key_domain_id, SMF_MBS_SECURITY_KEY_DOMAIN_ID_LEN) ||
                !base64_length_is(info->msk_id, SMF_MBS_SECURITY_MSK_ID_LEN) ||
                !base64_length_is(info->msk, SMF_MBS_SECURITY_MSK_LEN))
            continue;
        if (p - buffer >= 1 + count * SMF_MBS_SECURITY_NAS_KEYS_SET_LEN)
            break;
        /* MTKI 0: the MTK is not given to the UE, because the encryption of the MTK with the MSK for this IE is not defined in a clause
         * this MB-SMF can follow. The octet carries nothing else.
         * Basis: 3GPP TS 24.501 V19.9.0, clause 9.11.4.31. */
        *p++ = 0;
        ogs_base64_decode_to_buffer(p, SMF_MBS_SECURITY_KEY_DOMAIN_ID_LEN, info->key_domain_id);
        p += SMF_MBS_SECURITY_KEY_DOMAIN_ID_LEN;
        ogs_base64_decode_to_buffer(p, SMF_MBS_SECURITY_MSK_ID_LEN, info->msk_id);
        p += SMF_MBS_SECURITY_MSK_ID_LEN;
        ogs_base64_decode_to_buffer(p, SMF_MBS_SECURITY_MSK_LEN, info->msk);
        p += SMF_MBS_SECURITY_MSK_LEN;
    }

    *length = (uint16_t)(p - buffer);
    return buffer;
}

void smf_mbs_security_attach_containers(ogs_list_t *list)
{
    smf_mbs_nas_session_info_t *info = NULL;

    ogs_assert(list);

    ogs_list_for_each(list, info) {
        smf_mbs_sess_t *mbs_sess;
        const OpenAPI_mbs_security_context_t *context = NULL;

        if (!info->recognized || info->operation != SMF_MBS_NAS_OPERATION_JOIN)
            continue;
        /* the keys of the session now, not those an earlier container of the entry held (the join may have been refused since) */
        if (info->security_container) {
            memset(info->security_container, 0, info->security_container_len);
            ogs_free(info->security_container);
            info->security_container = NULL;
            info->security_container_len = 0;
        }
        if (!info->mbs_sess_found || info->rejection_cause)
            continue;
        mbs_sess = smf_mbs_sess_find_by_tmgi(&info->tmgi);
        if (mbs_sess) {
            context = mbs_sess->security_context;
        } else {
            /* the session of another MB-SMF: the keys are those it reported to the SMF */
            smf_mbs_ctx_cons_t *cons = smf_mbs_ctx_cons_find_by_tmgi(&info->tmgi);

            context = smf_mbs_ctx_cons_is_ready(cons) ? cons->security_context : NULL;
        }
        if (!context)
            continue;
        /* A UE that is accepted into a multicast MBS session that has security protection receives the keys.
         * Basis: 3GPP TS 24.501 V19.9.0, clause 6.3.2.2. */
        info->security_container = smf_mbs_security_build_nas_container(context, &info->security_container_len);
    }
}

ogs_pkbuf_t *smf_mbs_security_build_update_command_for(smf_sess_t *sess, const ogs_tmgi_t *tmgi,
        const OpenAPI_mbs_security_context_t *security_context)
{
    smf_mbs_nas_session_info_t info;
    ogs_list_t list;
    ogs_pkbuf_t *pkbuf;
    uint8_t pti;

    ogs_assert(sess);

    if (!tmgi || !security_context)
        return NULL;

    memset(&info, 0, sizeof(info));
    info.recognized = true;
    info.operation = SMF_MBS_NAS_OPERATION_SECURITY_UPDATE;
    info.mbs_sess_found = true;
    info.tmgi = *tmgi;
    info.security_container = smf_mbs_security_build_nas_container(security_context, &info.security_container_len);
    if (!info.security_container)
        return NULL;

    ogs_list_init(&list);
    ogs_list_add(&list, &info.lnode);

    /* a command the network starts: no PDU SESSION MODIFICATION REQUEST gave a PTI */
    pti = sess->pti;
    sess->pti = OGS_NAS_PROCEDURE_TRANSACTION_IDENTITY_UNASSIGNED;
    pkbuf = gsm_build_pdu_session_modification_command_mbs(sess, &list);
    sess->pti = pti;

    memset(info.security_container, 0, info.security_container_len);
    ogs_free(info.security_container);

    return pkbuf;
}

ogs_pkbuf_t *smf_mbs_security_build_update_command(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(sess);
    ogs_assert(mbs_sess);

    return smf_mbs_security_build_update_command_for(sess, mbs_sess->tmgi, mbs_sess->security_context);
}

int smf_mbs_security_send_updates(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_join_t *join = NULL;
    int told = 0;

    ogs_assert(mbs_sess);

    ogs_list_for_each(&mbs_sess->joined_sess_list, join) {
        smf_sess_t *sess = smf_sess_find_by_id(join->sess_id);
        smf_n1_n2_message_transfer_param_t param;

        if (!sess)
            continue;
        memset(&param, 0, sizeof(param));
        param.state = SMF_MBS_SECURITY_UPDATE;
        param.n1smbuf = smf_mbs_security_build_update_command(sess, mbs_sess);
        if (!param.n1smbuf)
            continue;

        /* The UEs that joined the session need the new MSK, so each PDU session is sent a command of its own, without a UE request.
         * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.6. */
        smf_namf_comm_send_n1_n2_message_transfer(sess, NULL, &param);
        told++;
    }

    return told;
}
