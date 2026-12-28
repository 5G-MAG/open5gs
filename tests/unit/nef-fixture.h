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
    bool is_seen;
    int status;                 /* of a response */
    char *method, *uri;         /* of a request */
    char *user_agent;
    char *content_type;
    char *location;
    char *content;
    size_t content_length;
    cJSON *json;
    char *routing_binding;
    char *challenge;            /* WWW-Authenticate */
    char *target;               /* the NF instance that must receive a request */
    cJSON *factors;             /* the other parameters to discover it */
    bool is_http1;              /* a request that does not start with HTTP/2 */
    ogs_pool_id_t id;           /* the stream of a response, the transaction of a request */
} sent_t;

/*
 * In the JSON of these functions the quotation marks may be apostrophes.
 */

/* extra_config: lines added to the "nef" section */
void fixture_setup(const char *extra_config);
void fixture_teardown(void);

/* Gives a request to the NEF; the response is in the stream returned, if it is already sent */
ogs_pool_id_t give_request(const char *method, const char *uri, const char *content_type, const char *content);
/* The same in the server of the northbound APIs, for a URI without the part of the server */
ogs_pool_id_t af_sends(const char *method, const char *path, const char *content);
/* The header Accept of its requests, if it is not NULL */
extern const char *af_accept;
/* Its Authorization */
extern const char *af_authorization;
/* The response sent in the stream, NULL if there is none yet */
sent_t *response_of(ogs_pool_id_t stream_id);

/* The AF closes the connection before the response */
void lose_stream(ogs_pool_id_t stream_id);

/* The next request that the NEF sent to another NF, or to the AF; NULL if there are no more */
sent_t *next_request(void);
/* The same, only if its URI has this part */
sent_t *next_request_to(const char *part);
sent_t *next_notification(void);
int num_of_unseen(void);

/* The other NF, whose instance is nf_instance_id, answers */
void answer(sent_t *request, int status, const char *json, const char *location);
void answer_from(sent_t *request, const char *nf_instance_id, int status, const char *json, const char *location);
/* The next answer has this 3gpp-Sbi-Binding */
void bind_next_answer(const char *binding);
/* The other NF does not answer in time */
void answer_nothing(sent_t *request);
/* The AF answers a notification */
void af_answers(sent_t *notification, int status, const char *location);

/* Lets the timers of the next msec expire */
void run_timers(int msec);
/* The same, with their events still in the queue of the NEF */
void expire_timers(int msec);
/* A date and time so many milliseconds from now, in a static buffer */
const char *time_in(int msec);

/* Whether the value at a JSON Pointer of the body is this JSON; NULL: there is no value */
bool has(const sent_t *sent, const char *pointer, const char *json);
const char *string_at(const sent_t *sent, const char *pointer);
/* A copy of the format in a static buffer, one of eight */
const char *fmt(const char *format, ...) OGS_GNUC_PRINTF(1, 2);

void dispatch(nef_event_t *e);

#endif /* NEF_FIXTURE_H */
