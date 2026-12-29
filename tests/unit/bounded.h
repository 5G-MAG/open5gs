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

/* What the tests share of the requests that must not take the memory or the time of the process */

#ifndef BOUNDED_H
#define BOUNDED_H

#include "ogs-core.h"

#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

/* The most memory that this process has taken, in kB */
static inline long peak(void)
{
    struct rusage usage;

    ogs_assert(!getrusage(RUSAGE_SELF, &usage));
    return usage.ru_maxrss;
}

/*
 * Whether the test, which returns true if it passes, ends in a child process with 20 seconds of CPU and takes less than 256 MB. The limit of 2 GB is
 * only for what does not end: who is refused the memory may go on as if nothing had happened.
 */
static inline bool is_bounded(bool (*test)(void))
{
    static const struct rlimit memory = { 2UL << 30, 2UL << 30 }, cpu = { 20, 20 }, core = { 0, 0 };
    int status = 0;
    pid_t child;

    fflush(NULL);
    child = fork();
    if (!child) {
        long before = peak();

        setrlimit(RLIMIT_AS, &memory);
        setrlimit(RLIMIT_CPU, &cpu);
        setrlimit(RLIMIT_CORE, &core);
        _exit(test() && peak() - before < 256 * 1024 ? 0 : 1);
    }
    return child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status);
}

/* An object with this number of levels: {"n":{"n":...{}}}; in a static buffer */
static inline const char *nested(int depth)
{
    static char text[8 * 1024];
    char *p = text;
    int i;

    ogs_assert(depth * 6 + 1 < (int)sizeof(text));
    for (i = 1; i < depth; i++)
        p += sprintf(p, "{\"n\":");
    p += sprintf(p, "{}");
    for (i = 1; i < depth; i++)
        *p++ = '}';
    *p = 0;
    return text;
}

/* A JSON Patch that copies a value into itself so many times: each time it is twice as large. To be freed. */
static inline char *copies_into_itself(const char *path, int num)
{
    char *patch = ogs_strdup("["), *next;
    int i;

    for (i = 0; i < num; i++) {
        next = ogs_msprintf("%s%s{\"op\":\"copy\",\"from\":\"%s\",\"path\":\"%s/x%d\"}", patch, i ? "," : "", path, path, i);
        ogs_assert(next);
        ogs_free(patch);
        patch = next;
    }
    next = ogs_msprintf("%s]", patch);
    ogs_assert(next);
    ogs_free(patch);
    return next;
}

#endif /* BOUNDED_H */
