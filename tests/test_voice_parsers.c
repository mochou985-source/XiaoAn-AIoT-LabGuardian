#include "voice_sse.h"
#include "voice_sentence.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct { int count; char text[16][512]; } result_t;
static int receive_sse(const char *text, size_t len, void *arg)
{
    result_t *r = arg;
    assert(r->count < 16 && len < 512);
    memcpy(r->text[r->count], text, len);
    r->text[r->count++][len] = 0;
    return 0;
}
static int receive_sentence(const char *text, void *arg)
{
    return receive_sse(text, strlen(text), arg);
}
static int reject(const char *text, size_t len, void *arg)
{
    (void)text; (void)len; (void)arg; return -1;
}

int main(void)
{
    const char *source = ": keepalive\r\ndata: {\"text\":\"中文\"}\r\n\r\n"
        "event: token\ndata: line one\ndata: line two\n\ndata: [DONE]\n\n";
    for (size_t split = 1; split <= strlen(source); ++split) {
        char line[1024], event[1024]; result_t r = {0}; voice_sse_parser_t p;
        voice_sse_init(&p, line, event, sizeof(line), receive_sse, &r);
        for (size_t i = 0; i < strlen(source); i += split) {
            size_t n = strlen(source) - i; if (n > split) n = split;
            assert(voice_sse_feed(&p, source + i, n) == 0);
        }
        assert(p.done && voice_sse_finish(&p) == 0);
        assert(r.count == 2 && !strcmp(r.text[0], "{\"text\":\"中文\"}"));
        assert(!strcmp(r.text[1], "line one\nline two"));
    }
    char line[32], event[32]; voice_sse_parser_t p; result_t r = {0};
    voice_sse_init(&p,line,event,sizeof(line),receive_sse,&r);
    assert(voice_sse_feed(&p,"data: cut",9) == 0 && voice_sse_finish(&p) == -1);
    voice_sse_init(&p,line,event,sizeof(line),receive_sse,&r);
    const char *longline="data: 1234567890123456789012345678901234567890\n\n";
    assert(voice_sse_feed(&p,longline,strlen(longline)) == -1);
    voice_sse_init(&p,line,event,sizeof(line),reject,NULL);
    assert(voice_sse_feed(&p,"data: cancel\n\n",14) == -1 && p.failed);

    voice_sentence_t s = {0}; memset(&r,0,sizeof(r));
    assert(!voice_sentence_push(&s,"请先断电。测量3.",receive_sentence,&r));
    assert(r.count == 1 && !strcmp(r.text[0],"请先断电。"));
    assert(!voice_sentence_push(&s,"3V是否正确？再记录结果",receive_sentence,&r));
    assert(r.count == 2 && !strcmp(r.text[1],"测量3.3V是否正确？"));
    assert(!voice_sentence_finish(&s,receive_sentence,&r));
    assert(r.count == 3 && !strcmp(r.text[2],"再记录结果"));
    memset(&r,0,sizeof(r)); memset(&s,0,sizeof(s));
    for(int i=0;i<200;++i) assert(!voice_sentence_push(&s,"字",receive_sentence,&r));
    assert(!voice_sentence_finish(&s,receive_sentence,&r));
    assert(r.count == 3);
    size_t total=0;
    for(int i=0;i<r.count;++i) { assert(strlen(r.text[i]) % 3 == 0); total+=strlen(r.text[i]); }
    assert(total==600);
    assert(voice_sentence_push(&s,"\xe4\xb8",receive_sentence,&r)==-1);
    puts("PASS: all HTTP split boundaries, CRLF/multiline/DONE, overflow, truncated event, cancellation, UTF-8 and decimals");
    return 0;
}
