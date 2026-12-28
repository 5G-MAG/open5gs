/*
 * The harness of the unit tests of the rows of the NEF (board 84): a NEF with its configuration, an AF stream that records what the
 * NEF answers, the producers (MBSF, MB-SMF, PCF, BSF, UDM) whose requests the NEF builds and whose answers the test gives, and the AF
 * whose notification URI the NEF posts to. Nothing leaves the process: the sending functions of the NEF are wrapped by the link.
 * The link flags of a test that uses it are those of the wraps below (see tests/unit/meson.build).
 */

#ifndef NEF_ROWS_HARNESS_H
#define NEF_ROWS_HARNESS_H

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "sbi-path.h"
#include "relay.h"

extern int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

#define CHECK_INT(expected, actual) do { \
    long e_ = (long)(expected), a_ = (long)(actual); \
    checks++; \
    if (e_ != a_) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: expected %ld got %ld\n", __FILE__, __LINE__, e_, a_); \
    } \
} while (0)

#define CHECK_STR(expected, actual) do { \
    const char *a_ = (actual); \
    checks++; \
    if (!a_ || strcmp((expected), a_) != 0) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: expected [%s] got [%s]\n", \
                __FILE__, __LINE__, (expected), a_ ? a_ : "(null)"); \
    } \
} while (0)

/* The text holds the part */
#define CHECK_HAS(text, part) do { \
    const char *t_ = (text), *p_ = (part); \
    checks++; \
    if (!t_ || !strstr(t_, p_)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: [%s] does not hold [%s]\n", __FILE__, __LINE__, t_ ? t_ : "(null)", p_); \
    } \
} while (0)

/* The text does not hold the part */
#define CHECK_LACKS(text, part) do { \
    const char *t_ = (text), *p_ = (part); \
    checks++; \
    if (t_ && strstr(t_, p_)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: [%s] holds [%s]\n", __FILE__, __LINE__, t_, p_); \
    } \
} while (0)

/* The JSON text equals the JSON text (the members in any order) */
#define CHECK_JSON(expected, actual) do { \
    const char *a_ = (actual); \
    cJSON *e_ = cJSON_Parse(expected), *x_ = a_ ? cJSON_Parse(a_) : NULL; \
    checks++; \
    if (!e_ || !x_ || !cJSON_Compare(e_, x_, 1)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: expected %s got %s\n", __FILE__, __LINE__, (expected), a_ ? a_ : "(null)"); \
    } \
    cJSON_Delete(e_); \
    cJSON_Delete(x_); \
} while (0)

/* What the NEF answered the AF on the stream last (an error through ogs_sbi_server_send_error has its title, detail and cause) */
typedef struct {
    int answers;
    int status;
    bool error;
    char *content_type;
    char *location;
    char *body;
    char *title;
    char *detail;
    char *cause;
} rows_answer_t;

/* What the NEF sent to a producer last, as the request it built for it */
typedef struct {
    int requests;
    OpenAPI_service_name_e service;
    bool for_area;
    char *area;                 /* the service area of a request that goes to the MB-SMF that serves all of it */
    uint64_t features;          /* the features of the discovery option (0: none) */
    char *target_nf;            /* the NF instance the discovery option names, or NULL */
    char *method;
    char *service_name;
    char *version;
    char *res0, *res1, *res2;
    char *content_type;
    char *body;
    char *routing_binding;
    char *query;                /* name=value of the parameters, joined by & */
    nef_res_t *res;
    void *data;
} rows_out_t;

/* What the NEF posted to the AF or sent to the MBSTF last (sent through a client of its own) */
typedef struct {
    int requests;
    char *method;
    char *uri;
    char *content_type;
    char *body;
    ogs_sbi_client_cb_f cb;
    void *data;
} rows_peer_t;

extern rows_answer_t sent;
extern rows_out_t out;
extern rows_peer_t peer;

/* The NEF is configured as the test config of the harness says (group message delivery with an object server, the external areas) */
int rows_setup(void);
void rows_teardown(void);
ogs_sbi_stream_t *rows_stream(void);

/* Forget what was recorded */
void rows_clear(void);
void rows_clear_answer(void);
void rows_clear_out(void);
void rows_clear_peer(void);

/* No AF is authorised but those that are added; the list is emptied */
void rows_af_clear(void);

/*
 * A request of the AF: \p method of \p seg0 [/ seg1 [/ seg2]] below the service \p service with \p body (NULL: none), of the media
 * type \p content_type (NULL: JSON); the handler is the entry point of the NEF that takes it.
 */
typedef void (*rows_request_f)(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request);
void rows_af_request(rows_request_f handler, const char *service, const char *method, const char *seg0, const char *seg1,
        const char *seg2, const char *body);

/* The answer of a producer to the request that the NEF made last: the response goes to \p handler together with the operation */
typedef void (*rows_response_f)(nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);
void rows_producer_answers(rows_response_f handler, nef_res_t *res, const char *method, int status, const char *location,
        const char *body);

/* The value of the 3gpp-Sbi-Binding header of the next answers of the producers (NULL: none) */
extern const char *rows_answer_binding;

/* The response of a producer to the request that the NEF made last (the one that out holds) */
void rows_producer_answers_last(rows_response_f handler, int status, const char *location, const char *body);

/* The notification of a producer to the NEF: \p resource and \p id below the callback API */
void rows_notification(rows_request_f handler, const char *resource, const char *id, const char *body);

bool rows_has(const char *text, const char *part);

/* The cJSON member \p name of the JSON \p text as a string (a pointer into a buffer that lives until the next call), or NULL */
const char *rows_json_string(const char *text, const char *name);

#endif /* NEF_ROWS_HARNESS_H */
