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

#include <dirent.h>
#include <unistd.h>

#include "mbs-share.h"

static const char *self_id(void);
static char *path_of(const char *mbs_context_ref, const char *owner);
static bool is_file_name(const char *text);
static bool next_file(DIR *directory, char **mbs_context_ref, char **owner);
static cJSON *read_file(const char *path);

bool amf_mbs_share_is_usable(const char *directory)
{
    DIR *opened = opendir(directory);

    if (!opened)
        return false;
    closedir(opened);
    return access(directory, W_OK | X_OK) == 0;
}

void amf_mbs_share_start(void)
{
    DIR *directory = amf_self()->mbs_shared_contexts ? opendir(amf_self()->mbs_shared_contexts) : NULL;
    char *ref = NULL, *owner = NULL;

    if (!directory)
        return;
    while (next_file(directory, &ref, &owner)) {
        if (strcmp(owner, self_id()) == 0) {
            char *path = path_of(ref, owner);

            unlink(path);
            ogs_free(path);
        }
        ogs_free(ref);
        ogs_free(owner);
    }
    closedir(directory);
}

/* The others see the whole file, or the earlier one */
void amf_mbs_share_write(amf_mbs_context_t *mbs_context, cJSON *json)
{
    char *path = NULL, *new_path = NULL, *text = NULL;
    FILE *file = NULL;
    bool written = false;

    ogs_assert(mbs_context);
    ogs_assert(json);
    ogs_assert(amf_self()->mbs_shared_contexts);

    if (!amf_mbs_share_is_lost(mbs_context)) {
        path = path_of(mbs_context->mbs_context_ref, self_id());
        new_path = ogs_msprintf("%s.new", path);
        ogs_assert(new_path);
        text = cJSON_PrintUnformatted(json);
        ogs_assert(text);

        file = fopen(new_path, "w");
        if (file) {
            written = fputs(text, file) >= 0;
            written = fclose(file) == 0 && written;
        }
        if (written && rename(new_path, path) == 0) {
            mbs_context->shared = true;
        } else {
            ogs_error("MBS Broadcast [%s]: the context cannot be shared in %s", mbs_context->mbs_context_ref, path);
            unlink(new_path);
        }
        cJSON_free(text);
        ogs_free(new_path);
        ogs_free(path);
    }
    cJSON_Delete(json);
}

void amf_mbs_share_remove(amf_mbs_context_t *mbs_context)
{
    char *path = NULL;

    ogs_assert(mbs_context);

    if (!mbs_context->shared || !amf_self()->mbs_shared_contexts)
        return;
    path = path_of(mbs_context->mbs_context_ref, self_id());
    unlink(path);
    ogs_free(path);
    mbs_context->shared = false;
}

bool amf_mbs_share_is_lost(const amf_mbs_context_t *mbs_context)
{
    char *path = NULL;
    bool lost;

    ogs_assert(mbs_context);

    if (!mbs_context->shared || !amf_self()->mbs_shared_contexts)
        return false;
    path = path_of(mbs_context->mbs_context_ref, self_id());
    lost = access(path, F_OK) != 0 && errno == ENOENT;
    ogs_free(path);
    return lost;
}

void amf_mbs_share_for_each_of(const char *owner, void (*take)(const char *owner, const char *mbs_context_ref, const cJSON *json))
{
    DIR *directory = amf_self()->mbs_shared_contexts ? opendir(amf_self()->mbs_shared_contexts) : NULL;
    char *ref = NULL, *its_owner = NULL;

    ogs_assert(owner);
    ogs_assert(take);

    if (!directory)
        return;
    while (next_file(directory, &ref, &its_owner)) {
        if (strcmp(its_owner, owner) == 0) {
            char *path = path_of(ref, its_owner);
            cJSON *json = read_file(path);

            if (json)
                take(owner, ref, json);
            cJSON_Delete(json);
            ogs_free(path);
        }
        ogs_free(ref);
        ogs_free(its_owner);
    }
    closedir(directory);
}

bool amf_mbs_share_take(amf_mbs_context_t *mbs_context, const char *owner)
{
    DIR *directory = NULL;
    char *ref = NULL, *its_owner = NULL;

    ogs_assert(mbs_context);

    if (mbs_context->shared)
        return true;
    if (!amf_self()->mbs_shared_contexts || !(directory = opendir(amf_self()->mbs_shared_contexts)))
        return false;
    while (next_file(directory, &ref, &its_owner)) {
        if (!mbs_context->shared && strcmp(ref, mbs_context->mbs_context_ref) == 0 &&
                (!owner || strcmp(its_owner, owner) == 0)) {
            char *from = path_of(ref, its_owner), *to = path_of(ref, self_id());

            mbs_context->shared = rename(from, to) == 0;
            ogs_free(from);
            ogs_free(to);
        }
        ogs_free(ref);
        ogs_free(its_owner);
    }
    closedir(directory);
    return mbs_context->shared;
}

static const char *self_id(void)
{
    ogs_assert(ogs_sbi_self()->nf_instance);
    ogs_assert(ogs_sbi_self()->nf_instance->id);
    return ogs_sbi_self()->nf_instance->id;
}

static char *path_of(const char *mbs_context_ref, const char *owner)
{
    char *path = NULL;

    ogs_assert(is_file_name(mbs_context_ref));
    path = ogs_msprintf("%s/%s.%s", amf_self()->mbs_shared_contexts, mbs_context_ref, owner);
    ogs_assert(path);
    return path;
}

static bool is_file_name(const char *text)
{
    return *text && !text[strspn(text, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-")];
}

/* The next context, with its AMF; both to be freed. Any other file is left alone. */
static bool next_file(DIR *directory, char **mbs_context_ref, char **owner)
{
    struct dirent *entry = NULL;

    while ((entry = readdir(directory))) {
        const char *dot = strchr(entry->d_name, '.');

        if (!dot || dot == entry->d_name || !is_file_name(dot + 1))
            continue;
        *mbs_context_ref = ogs_strndup(entry->d_name, dot - entry->d_name);
        ogs_assert(*mbs_context_ref);
        if (is_file_name(*mbs_context_ref)) {
            *owner = ogs_strdup(dot + 1);
            ogs_assert(*owner);
            return true;
        }
        ogs_free(*mbs_context_ref);
    }
    return false;
}

static cJSON *read_file(const char *path)
{
    FILE *file = fopen(path, "r");
    char *text = NULL;
    cJSON *json = NULL;
    long size;

    if (!file)
        return NULL;     /* another AMF has just taken it */
    if (fseek(file, 0, SEEK_END) == 0 && (size = ftell(file)) > 0) {
        text = ogs_malloc(size);
        ogs_assert(text);
        rewind(file);
        if (fread(text, 1, size, file) == (size_t)size)
            json = cJSON_ParseWithLength(text, size);
        ogs_free(text);
    }
    fclose(file);
    if (!json)
        ogs_error("%s is not a broadcast MBS session context", path);
    return json;
}
