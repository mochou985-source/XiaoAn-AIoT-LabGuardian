#pragma once
#include <stddef.h>
#include <stdbool.h>

/* HTTP packet boundaries are unrelated to SSE/UTF-8 boundaries. This parser
 * retains complete lines/events and supports CRLF, comments and multiline data.
 * A bounded caller-owned buffer makes overlong or truncated events explicit. */
typedef int (*voice_sse_data_fn)(const char *data, size_t len, void *user);
typedef struct {
    char *line, *event;
    size_t capacity, line_len, event_len;
    bool have_data, done, failed;
    voice_sse_data_fn emit;
    void *user;
} voice_sse_parser_t;
void voice_sse_init(voice_sse_parser_t *p, char *line, char *event,
                    size_t capacity, voice_sse_data_fn emit, void *user);
int voice_sse_feed(voice_sse_parser_t *p, const char *bytes, size_t len);
int voice_sse_finish(voice_sse_parser_t *p);
