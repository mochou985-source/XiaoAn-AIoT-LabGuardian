#pragma once
#include <stddef.h>
typedef int (*voice_sentence_cb_t)(const char *sentence, void *user);
typedef struct { char pending[241]; size_t length; } voice_sentence_t;
int voice_sentence_push(voice_sentence_t *s, const char *delta, voice_sentence_cb_t emit, void *user);
int voice_sentence_finish(voice_sentence_t *s, voice_sentence_cb_t emit, void *user);
