#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Maximum UTF-8 bytes, including the terminating NUL, for one retrieved card. */
#define LAB_EXPERIMENT_CARD_MAX 2048

/* Retrieval is intentionally bounded for the P4 voice path.  Three compact
 * cards give the LLM enough cross-topic context without letting SD content
 * consume the whole request/token budget. */
#define LAB_EXPERIMENT_KB_TOP_MAX 3
#define LAB_EXPERIMENT_TOPIC_MAX  64

typedef struct {
    char topic[LAB_EXPERIMENT_TOPIC_MAX];
    char card[LAB_EXPERIMENT_CARD_MAX];
    int score;              /* weighted lexical + current-topic score */
    unsigned alias_hits;    /* number of aliases found in the utterance */
    bool from_sd;           /* true for /sdcard/LG/KB, false for fallback */
} lab_experiment_kb_result_t;

/* True when the mounted P4 card contains at least one .JL file under /LG/KB. */
bool lab_experiment_kb_sd_ready(void);

/*
 * Return up to three ranked knowledge cards.
 *
 * current_topic is optional.  Passing the topic selected in the previous
 * turn lets an underspecified follow-up such as "继续" retain the experiment
 * context, while a concrete new alias still outranks that continuity bonus.
 * results is caller-owned; max_results is clamped to
 * LAB_EXPERIMENT_KB_TOP_MAX.  The return value is the number of valid entries.
 */
size_t lab_experiment_kb_search(const char *user_text,
                                const char *current_topic,
                                lab_experiment_kb_result_t *results,
                                size_t max_results);

/* Join structured results into a prompt-ready UTF-8 context.  Only complete
 * cards are appended; no partial UTF-8/JSON record is emitted when out_size is
 * too small.  Returns the number of bytes written, excluding the final NUL. */
size_t lab_experiment_kb_join(const lab_experiment_kb_result_t *results,
                              size_t result_count,
                              char *out,
                              size_t out_size);

/*
 * Select one compact university-lab knowledge card for a recognized utterance.
 * .JL files under /sdcard/LG/KB are searched first on score ties, which allows
 * electronics, physics and chemistry cards to be extended without reflashing.
 * The built-in electronics cards remain as a safe offline fallback.
 *
 * The result is copied into caller-owned storage, so simultaneous assistant
 * requests cannot overwrite each other's retrieval result.
 *
 * Compatibility wrapper: equivalent to a Top-1 search without a current
 * topic.  Existing callers therefore keep their original API and ownership
 * rules while benefiting from the weighted ranking.
 */
bool lab_experiment_kb_select(const char *user_text,
                              char *topic_buf,
                              size_t topic_buf_size,
                              char *card_buf,
                              size_t card_buf_size);

#ifdef __cplusplus
}
#endif
