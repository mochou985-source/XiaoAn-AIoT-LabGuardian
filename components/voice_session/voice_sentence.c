#include "voice_sentence.h"
#include <string.h>

int voice_sentence_finish(voice_sentence_t *s, voice_sentence_cb_t emit, void *user)
{
    if (!s || !emit) return -1;
    if (!s->length) return 0;
    s->pending[s->length] = 0;
    int ret = emit(s->pending, user);
    s->length = 0; s->pending[0] = 0;
    return ret;
}

int voice_sentence_push(voice_sentence_t *s, const char *delta, voice_sentence_cb_t emit, void *user)
{
    if (!s || !delta || !emit) return -1;
    size_t left = strlen(delta);
    for (const unsigned char *p = (const unsigned char *)delta; left;) {
        size_t n = *p < 0x80 ? 1 : (*p & 0xe0) == 0xc0 ? 2 :
                   (*p & 0xf0) == 0xe0 ? 3 : (*p & 0xf8) == 0xf0 ? 4 : 0;
        if (!n || n > left) return -1;
        for (size_t i = 1; i < n; ++i) if ((p[i] & 0xc0) != 0x80) return -1;
        if (s->length + n > sizeof(s->pending) - 1)
            if (voice_sentence_finish(s, emit, user)) return -1;
        memcpy(s->pending + s->length, p, n);
        s->length += n;
        s->pending[s->length] = 0;
        /* Do not split decimal points (3.3V), minus signs or punctuation
         * inside a UTF-8 codepoint. Short first sentences reach TTS promptly. */
        int terminal = (n == 1 && (*p == '\n' || *p == '?' || *p == '!')) ||
            (n == 3 && (!memcmp(p, "。", 3) || !memcmp(p, "！", 3) ||
                        !memcmp(p, "？", 3) || !memcmp(p, "；", 3)));
        if (terminal && s->length >= 9)
            if (voice_sentence_finish(s, emit, user)) return -1;
        p += n; left -= n;
    }
    return 0;
}
