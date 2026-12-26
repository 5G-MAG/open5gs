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

/*
 * What the tests of the NEF share: an NEF without sockets. A request is given to its state machine as the server does,
 * and the test reads the response, what the NEF sends to other NFs and to the AF, and plays their answers.
 */

#ifndef NEF_FIXTURE_H
#define NEF_FIXTURE_H

#include "context.h"
#include "sbi-path.h"

extern int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s: %s\n", __FILE__, __LINE__, __func__, #cond); \
    } \
} while (0)

/* An HTTP message that the NEF sent */
typedef struct sent_s {
    int status;                 /* of a response */
    char *method, *uri;         /* of a request */
    char *content_type;
    char *location;
    char *content;
    size_t content_length;
    cJSON *json;
    ogs_pool_id_t id;           /* the stream of a response, the transaction of a request */
} sent_t;

/* extra_config: lines added to the "nef" section */
void fixture_setup(const char *extra_config);
void fixture_teardown(void);

/* Gives a request to the NEF; the response is in the stream returned, if it is already sent */
ogs_pool_id_t give_request(const char *method, const char *uri, const char *content_type, const char *content);
/* The response sent in the stream, NULL if there is none yet */
sent_t *response_of(ogs_pool_id_t stream_id);

void dispatch(nef_event_t *e);

#endif /* NEF_FIXTURE_H */
