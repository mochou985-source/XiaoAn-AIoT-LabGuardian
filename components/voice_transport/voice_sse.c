#include "voice_sse.h"
#include <string.h>

void voice_sse_init(voice_sse_parser_t *p, char *line, char *event,
                    size_t capacity, voice_sse_data_fn emit, void *user)
{
    memset(p, 0, sizeof(*p));
    p->line = line; p->event = event; p->capacity = capacity;
    p->emit = emit; p->user = user;
}

static int dispatch(voice_sse_parser_t *p)
{
    if (!p->have_data) return 0;
    if (p->event_len && p->event[p->event_len - 1] == '\n') p->event_len--;
    p->event[p->event_len] = 0;
    if (p->event_len == 6 && !memcmp(p->event, "[DONE]", 6)) {
        p->done = true;
    } else if (p->emit && p->emit(p->event, p->event_len, p->user)) {
        p->failed = true;
        return -1;
    }
    p->event_len = 0; p->have_data = false;
    return 0;
}

static int finish_line(voice_sse_parser_t *p)
{
    size_t n = p->line_len;
    if (n && p->line[n - 1] == '\r') n--;
    p->line[n] = 0;
    p->line_len = 0;
    if (!n) return dispatch(p);
    if (n >= 5 && !memcmp(p->line, "data:", 5)) {
        size_t start = n > 5 && p->line[5] == ' ' ? 6 : 5;
        size_t part = n - start;
        if (p->event_len + part + 2 > p->capacity) return -1;
        memcpy(p->event + p->event_len, p->line + start, part);
        p->event_len += part;
        p->event[p->event_len++] = '\n';
        p->have_data = true;
    }
    return 0;
}

int voice_sse_feed(voice_sse_parser_t *p, const char *bytes, size_t len)
{
    if (!p || !bytes || p->failed) return -1;
    for (size_t i = 0; i < len && !p->done; ++i) {
        if (bytes[i] == '\n') {
            if (finish_line(p)) { p->failed = true; return -1; }
        } else {
            if (p->line_len + 1 >= p->capacity) { p->failed = true; return -1; }
            p->line[p->line_len++] = bytes[i];
        }
    }
    return 0;
}

int voice_sse_finish(voice_sse_parser_t *p)
{
    /* Do not invent an event boundary after a dropped connection. */
    return p && !p->failed && p->line_len == 0 && !p->have_data ? 0 : -1;
}
