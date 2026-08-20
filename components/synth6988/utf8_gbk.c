/* ================================================================
 * utf8_gbk.c — UTF-8 → UTF-16LE → SYN6988 Unicode 模式播报
 * ----------------------------------------------------------------
 * SYN6988 支持 ENC=0x03 (Unicode UTF-16LE) 模式，无需 GBK 转换。
 * 只需将 UTF-8 解码为 Unicode 码点，再编码为 UTF-16LE 发送。
 *
 * 串行化：所有播报请求入 FreeRTOS 队列，专用 task 按顺序发送，
 * 等待估算时长后再发下一条，避免多条告警互相打断。
 * ================================================================ */

#include "utf8_gbk.h"
#include "synth6988.h"

#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include <stdint.h>
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"

static const char *TAG = "UTF8GBK";

#define UART_NUM        UART_NUM_1
#define SPEAK_QUEUE_LEN 2     /* 只保留当前播报和一条后续，避免回答积压成“叭叭叭” */
#define GAP_MS          70    /* 句间留出最小尾音，优先保证下一轮响应 */
#define MAX_TEXT        640   /* 单个已规范化播报分句的 UTF-8 最大字节数 */
#define RAW_CHUNK_MAX_BYTES 160 /* 约53个汉字；长句无标点时的安全切分上限 */
#define MAX_REQUEST_BYTES 240 /* 对话回复最多约80个汉字，超过时只保留前两句 */
#define MAX_REQUEST_CHUNKS 2
#define UTF16_BUF_SIZE  ((MAX_TEXT + 48) * 2) /* Include inline SYN control tags. */
#define DUPLICATE_WINDOW_MS 6000 /* 巡检等重复状态不反复打断实验 */
#define QUEUE_SEND_WAIT_MS  180
#define FORCE_SEND_WAIT_MS  500
#define SPEAK_TASK_STACK_BYTES 8192

/* SYN6988 不能加载可训练音色，但可使用官方控制标记：男声、中等偏快语速、
 * 中性语调、数字按数值读。专业缩写在下方改为明确中文，避免逐字母拖慢。 */
/* [s*] 是 0~10 级语速；s5 为官方示例的中档。s3 会让整句播报偏慢，
 * s8 以上又会降低实验术语的可懂度，因此统一使用 s5。不要加入 [c5]：
 * 该标记并非本模块支持的控制标记，旧版本会把它误读出来。 */
/* v7 keeps spoken guidance audible on the small speaker without the former
 * close-range v9 harshness.  Critical alerts still repeat through the normal
 * alarm path; volume is intentionally consistent instead of being surprising. */
#define SYN6988_ASSISTANT_PRESET "[m1][s5][t5][v7][n2][h0]"
#define SYN6988_PRESET_RESERVE   48

/* Queue one complete request, not one sentence.  The text lives in PSRAM and
 * the worker performs natural sentence splitting while it owns the request. */
typedef struct { char *text; } speak_item_t;

static QueueHandle_t s_speak_q    = NULL;
static SemaphoreHandle_t s_enqueue_mutex = NULL;
static volatile bool s_speak_ready = false;
static volatile bool s_speaking = false;
static volatile uint32_t s_pending_speeches = 0;
static portMUX_TYPE s_speak_state_mux = portMUX_INITIALIZER_UNLOCKED;
static uint32_t      s_last_request_hash = 0;
static size_t        s_last_request_len = 0;
static TickType_t    s_last_request_tick = 0;
static bool          s_last_request_valid = false;

static void speak_pending_add(void)
{
    portENTER_CRITICAL(&s_speak_state_mux);
    s_pending_speeches++;
    portEXIT_CRITICAL(&s_speak_state_mux);
}

static void speak_pending_done(void)
{
    portENTER_CRITICAL(&s_speak_state_mux);
    if (s_pending_speeches > 0) s_pending_speeches--;
    portEXIT_CRITICAL(&s_speak_state_mux);
}

/* UTF-8 解码：返回下一 Unicode 码点，*p 前进；返回 0 表示结束/错误 */
static uint32_t utf8_next(const char **p)
{
    const uint8_t *s = (const uint8_t *)*p;
    if (*s == 0) return 0;

    uint32_t cp;
    int len;

    if ((*s & 0x80) == 0) {
        cp = *s; len = 1;
    } else if ((*s & 0xE0) == 0xC0) {
        cp = (*s & 0x1F) << 6;
        cp |= (s[1] & 0x3F);
        len = 2;
    } else if ((*s & 0xF0) == 0xE0) {
        cp = (*s & 0x0F) << 12;
        cp |= (s[1] & 0x3F) << 6;
        cp |= (s[2] & 0x3F);
        len = 3;
    } else if ((*s & 0xF8) == 0xF0) {
        cp = (*s & 0x07) << 18;
        cp |= (s[1] & 0x3F) << 12;
        cp |= (s[2] & 0x3F) << 6;
        cp |= (s[3] & 0x3F);
        len = 4;
    } else {
        cp = *s; len = 1;
    }
    *p += len;
    return cp;
}

/* UTF-8 → UTF-16LE 字节流，返回字节数 */
static size_t utf8_to_utf16le(const char *utf8, uint8_t *utf16, size_t max_len)
{
    const char *p = utf8;
    size_t out = 0;

    while (*p && out + 2 <= max_len) {
        uint32_t cp = utf8_next(&p);
        if (cp == 0) break;

        if (cp < 0x10000) {
            utf16[out++] = (uint8_t)(cp & 0xFF);
            utf16[out++] = (uint8_t)((cp >> 8) & 0xFF);
        } else if (cp <= 0x10FFFF && out + 4 <= max_len) {
            cp -= 0x10000;
            uint16_t hi = 0xD800 | ((cp >> 10) & 0x3FF);
            uint16_t lo = 0xDC00 | (cp & 0x3FF);
            utf16[out++] = (uint8_t)(hi & 0xFF);
            utf16[out++] = (uint8_t)((hi >> 8) & 0xFF);
            utf16[out++] = (uint8_t)(lo & 0xFF);
            utf16[out++] = (uint8_t)((lo >> 8) & 0xFF);
        }
    }
    return out;
}

static void speak_request_text(const char *text,
                               uint8_t *utf16, size_t utf16_size);

/* 串行播报任务：每个队列项是一整次请求。worker 内部按自然标点分句，
 * 从而长回复不会因为句子数量超过 FreeRTOS 队列长度而丢失尾部。 */
static void speak_task(void *arg)
{
    speak_item_t item;
    uint8_t utf16[UTF16_BUF_SIZE];
    for (;;) {
        if (xQueueReceive(s_speak_q, &item, portMAX_DELAY) != pdTRUE) continue;
        if (!item.text || !item.text[0]) {
            heap_caps_free(item.text);
            speak_pending_done();
            continue;
        }

        s_speaking = true;
        speak_request_text(item.text, utf16, sizeof(utf16));
        s_speaking = false;
        heap_caps_free(item.text);
        speak_pending_done();
    }
}

esp_err_t synth6988_speak_utf8_init(void)
{
    if (s_speak_ready) return ESP_OK;
    s_speak_q = xQueueCreate(SPEAK_QUEUE_LEN, sizeof(speak_item_t));
    if (!s_speak_q) return ESP_ERR_NO_MEM;
    s_enqueue_mutex = xSemaphoreCreateMutex();
    if (!s_enqueue_mutex) {
        vQueueDelete(s_speak_q);
        s_speak_q = NULL;
        return ESP_ERR_NO_MEM;
    }
    /* A complete reply is split and pronunciation-normalized inside this
     * worker.  Its local UTF-16, source and normalized-text work buffers plus
     * UART/logging call depth exceed the previous 4 KiB task stack. */
    if (xTaskCreate(speak_task, "synth_speak", SPEAK_TASK_STACK_BYTES,
                    NULL, 3, NULL) != pdPASS) {
        vSemaphoreDelete(s_enqueue_mutex);
        s_enqueue_mutex = NULL;
        vQueueDelete(s_speak_q);
        s_speak_q = NULL;
        return ESP_ERR_NO_MEM;
    }
    /* Publish readiness only after the consumer exists.  This prevents an
     * early producer from placing a PSRAM pointer into a queue that would be
     * destroyed if task creation failed. */
    s_speak_ready = true;
    return ESP_OK;
}

/* ── 多音字发音修正表 ──────────────────────────────────────────────
 * SYN6988 官方手册支持在目标汉字后追加 [=pinyin+tone]，例如
 * “行[=xing2]”。控制标记只进入播报帧，不会出现在 UI 文本中，因而
 * 比用同音字替换更准确，也不会把串口日志和屏幕语义改成错别字。
 *
 * 这里只收录实验中高频、读音明确的固定词组；不对孤立汉字做全局
 * 替换，以免同一个多音字在另一种语境中被强制成错误读音。 */
typedef struct { const char *from; const char *to; } pronun_fix_t;
static const pronun_fix_t s_pronun_fix[] = {
    /* Product names are spoken naturally, not letter-by-letter. */
    { "LabGuardian", "小安实验智护系统" },
    { "labguardian", "小安实验智护系统" },
    { "Lab Guardian", "小安实验智护系统" },
    { "AIoT", "人工智能物联网" },
    { "AIOT", "人工智能物联网" },
    { "NE555", "五[=wu3]五[=wu3]五[=wu3]定时器" },
    { "NE 555", "五[=wu3]五[=wu3]五[=wu3]定时器" },
    { "555 定时器", "五[=wu3]五[=wu3]五[=wu3]定时器" },
    { "555定时器", "五[=wu3]五[=wu3]五[=wu3]定时器" },
    { "555", "五[=wu3]五[=wu3]五[=wu3]" },
    { "+5V", "正5伏" },
    { "+5v", "正5伏" },
    { "5 V", "5伏" },
    { "5 v", "5伏" },
    { "5V", "5伏" },
    { "5v", "5伏" },
    { "3V3", "3.3伏" },
    { "3v3", "3.3伏" },
    { "3.3 V", "3.3伏" },
    { "3.3 v", "3.3伏" },
    { "3.3V", "3.3伏" },
    { "3.3v", "3.3伏" },
    { "12V", "12伏" },
    { "12v", "12伏" },
    { "9V", "9伏" },
    { "9v", "9伏" },
    { "1kHz", "1千赫兹" },
    { "1KHz", "1千赫兹" },
    { "1 kHz", "1千赫兹" },
    { "1 KHz", "1千赫兹" },
    { "10nF", "10纳法" },
    { "10 nF", "10纳法" },
    { "0.1uF", "0.1微法" },
    { "0.1µF", "0.1微法" },
    { "0.1 uF", "0.1微法" },
    { "0.1 µF", "0.1微法" },
    { "68kΩ", "68千欧" },
    { "68 kΩ", "68千欧" },
    { "75kΩ", "75千欧" },
    { "75 kΩ", "75千欧" },
    { "1kΩ", "1千欧" },
    { "1 kΩ", "1千欧" },
    /* 用实验语义替代缩写拼读，降低停顿和误读。 */
    { "VCC", "正电源" },
    { "vcc", "正电源" },
    { "GND", "电路地" },
    { "gnd", "电路地" },
    { "RC", "电阻电容网络" },
    { "rc", "电阻电容网络" },
    { "RA", "定时电阻甲" },
    { "RB", "定时电阻乙" },
    { "R_A", "定时电阻甲" },
    { "R_B", "定时电阻乙" },
    { "排风扇", "排风扇[=shan4]" },
    { "风扇", "风扇[=shan4]" },
    /* In spoken guidance use the unambiguous Chinese device name; this only
     * changes TTS output, while the UI and source text remain LED. */
    { "L E D", "发光二极管" },
    { "L.E.D", "发光二极管" },
    { "LED", "发光二极管" },
    { "Led", "发光二极管" },
    { "led", "发光二极管" },
    { "PWM", "脉宽调制" },
    { "pwm", "脉宽调制" },
    { "ADC", "模数转换" },
    { "adc", "模数转换" },
    { "DAC", "数模转换" },
    { "dac", "数模转换" },
    { "TTL", "时序逻辑" },
    { "ttl", "时序逻辑" },
    { "单稳态", "单[=dan1]稳态" },
    { "单稳", "单[=dan1]稳" },
    { "传感", "传[=chuan2]感" },
    { "重新", "重[=chong2]新" },
    { "重复", "重[=chong2]复" },
    { "重试", "重[=chong2]试" },
    { "重启", "重[=chong2]启" },
    { "权重", "权重[=zhong4]" },
    { "严重", "严重[=zhong4]" },
    { "处理", "处[=chu3]理" },
    { "处置", "处[=chu3]置" },
    { "处于", "处[=chu3]于" },
    { "测量", "测量[=liang2]" },
    { "测得", "测得[=de2]" },
    { "调节", "调[=tiao2]节" },
    { "调整", "调[=tiao2]整" },
    { "调用", "调[=diao4]用" },
    { "校准", "校[=jiao4]准" },
    { "校验", "校[=jiao4]验" },
    { "现场", "现场[=chang3]" },
    { "场景", "场[=chang3]景" },
    { "长按", "长[=chang2]按" },
    { "长时间", "长[=chang2]时间" },
    { "模型", "模[=mo2]型" },
    { "模拟", "模[=mo2]拟" },
    { "响应", "响应[=ying4]" },
    { "供电", "供[=gong1]电" },
    { "执行", "执行[=xing2]" },
    { "运行", "运行[=xing2]" },
    { "行为", "行[=xing2]为" },
    { "行吗", "行[=xing2]吗" },
    { "结果", "结[=jie2]果" },
    { "结论", "结[=jie2]论" },
    { "结束", "结[=jie2]束" },
    { "为什么", "为[=wei4]什么" },
    { "因为", "因[=yin1]为[=wei4]" },
    { "作为", "作为[=wei2]" },
    { "角度", "角[=jiao3]度" },
    { "角色", "角[=jue2]色" },
    { "参数", "参数[=shu4]" },
    { "数据", "数[=shu4]据" },
    { "数值", "数[=shu4]值" },
    { "数量", "数[=shu4]量[=liang4]" },
    { "质量", "质量[=liang4]" },
    { "负载", "负载[=zai4]" },
    { "下载", "下载[=zai4]" },
    { "弹出", "弹[=tan2]出" },
};

typedef struct { const char *unit; const char *spoken; } unit_fix_t;
static const unit_fix_t s_unit_fix[] = {
    { "MHz", "兆赫兹" },
    { "kHz", "千赫兹" },
    { "Hz",  "赫兹" },
    { "mV",  "毫伏" },
    { "V",   "伏" },
    { "nF",  "纳法" },
    { "uF",  "微法" },
    { "µF",  "微法" },
    { "μF",  "微法" },
    { "pF",  "皮法" },
    { "kΩ",  "千欧" },
    { "Ω",   "欧姆" },
};

static bool ascii_digit(char c)
{
    return c >= '0' && c <= '9';
}

static bool ascii_alpha(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static char ascii_lower(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

static bool match_unit_ci(const char *text, const char *unit, size_t *unit_len)
{
    size_t i = 0;
    while (unit[i]) {
        unsigned char u = (unsigned char)unit[i];
        unsigned char t = (unsigned char)text[i];
        if (u < 0x80U) {
            if (ascii_lower((char)t) != ascii_lower((char)u)) return false;
            i++;
        } else {
            if (t != u) return false;
            i++;
        }
    }
    if (unit_len) *unit_len = i;
    return true;
}

static bool append_literal(char *out, size_t *oi, size_t out_sz,
                           const char *text, size_t len)
{
    if (*oi + len >= out_sz) return false;
    memcpy(out + *oi, text, len);
    *oi += len;
    return true;
}

/* 数字+工程单位的通用朗读修正。只处理明确的实验台单位，不做全局
 * V->伏，否则会把 VLM、TVOC、VCC 这类缩写读坏。 */
static bool try_numeric_unit_fix(const char **pin, char *out,
                                 size_t *oi, size_t out_sz)
{
    const char *p = *pin;
    char sign = '\0';
    if (*p == '+' || *p == '-') {
        sign = *p++;
        while (*p == ' ') p++;
    }

    if (!ascii_digit(*p)) return false;
    const char *num_begin = p;
    bool has_digit = false;
    while (ascii_digit(*p)) {
        has_digit = true;
        p++;
    }
    if (*p == '.') {
        const char *decimal = p++;
        bool has_decimal_digit = false;
        while (ascii_digit(*p)) {
            has_decimal_digit = true;
            p++;
        }
        if (!has_decimal_digit) p = decimal;
    }
    if (!has_digit) return false;

    const char *num_end = p;
    while (*p == ' ') p++;

    for (size_t i = 0; i < sizeof(s_unit_fix) / sizeof(s_unit_fix[0]); ++i) {
        size_t unit_len = 0;
        if (!match_unit_ci(p, s_unit_fix[i].unit, &unit_len)) continue;
        if (strcmp(s_unit_fix[i].unit, "V") == 0 &&
                (ascii_alpha(p[unit_len]) || ascii_digit(p[unit_len]))) {
            continue;
        }

        size_t saved_oi = *oi;
        if (sign == '+') {
            if (!append_literal(out, oi, out_sz, "正", strlen("正"))) {
                *oi = saved_oi;
                return false;
            }
        } else if (sign == '-') {
            if (!append_literal(out, oi, out_sz, "负", strlen("负"))) {
                *oi = saved_oi;
                return false;
            }
        }
        if (!append_literal(out, oi, out_sz, num_begin,
                            (size_t)(num_end - num_begin)) ||
            !append_literal(out, oi, out_sz, s_unit_fix[i].spoken,
                            strlen(s_unit_fix[i].spoken))) {
            *oi = saved_oi;
            return false;
        }
        *pin = p + unit_len;
        return true;
    }
    return false;
}

/* Return the byte width of one UTF-8 code point without reading past input. */
static size_t utf8_char_bytes_n(const char *p, size_t remaining)
{
    if (!p || remaining == 0) return 0;

    const uint8_t lead = (uint8_t)p[0];
    if (lead < 0x80U) return 1;
    if ((lead & 0xE0U) == 0xC0U && remaining >= 2) return 2;
    if ((lead & 0xF0U) == 0xE0U && remaining >= 3) return 3;
    if ((lead & 0xF8U) == 0xF0U && remaining >= 4) return 4;
    return 1;
}

static bool utf8_token_is(const char *p, size_t char_len, const char *token)
{
    const size_t token_len = strlen(token);
    return char_len == token_len && memcmp(p, token, token_len) == 0;
}

/* Return one natural TTS sentence. Hard sentence punctuation is always a
 * boundary. For an exceptionally long sentence, prefer the latest comma or
 * colon before RAW_CHUNK_MAX_BYTES, then use a UTF-8-safe byte boundary. */
static size_t find_sentence_chunk_len(const char *text, size_t text_len)
{
    if (!text || text_len == 0) return 0;

    const size_t limit = text_len < RAW_CHUNK_MAX_BYTES ?
                         text_len : RAW_CHUNK_MAX_BYTES;
    size_t pos = 0;
    size_t safe_boundary = 0;
    size_t soft_boundary = 0;

    while (pos < text_len) {
        const size_t char_len = utf8_char_bytes_n(text + pos, text_len - pos);
        if (char_len == 0 || pos + char_len > limit) break;

        const char c = text[pos];
        size_t next = pos + char_len;
        bool hard = false;
        bool soft = false;

        if (char_len == 1) {
            if (c == '\r') {
                if (next < text_len && text[next] == '\n' && next + 1 <= limit) {
                    next++;
                }
                hard = true;
            } else if (c == '\n' || c == '!' || c == '?' || c == ';') {
                hard = true;
            } else if (c == '.') {
                /* Keep decimal numbers such as 3.3 in one sentence. */
                const bool decimal = pos > 0 && next < text_len &&
                                     ascii_digit(text[pos - 1]) &&
                                     ascii_digit(text[next]);
                hard = !decimal;
            } else if (c == ',' || c == ':') {
                soft = true;
            }
        } else {
            hard = utf8_token_is(text + pos, char_len, "。") ||
                   utf8_token_is(text + pos, char_len, "！") ||
                   utf8_token_is(text + pos, char_len, "？") ||
                   utf8_token_is(text + pos, char_len, "；");
            soft = utf8_token_is(text + pos, char_len, "，") ||
                   utf8_token_is(text + pos, char_len, "：") ||
                   utf8_token_is(text + pos, char_len, "、");
        }

        safe_boundary = next;
        if (soft) soft_boundary = next;
        if (hard) return next;

        pos = next;
        if (pos >= limit && pos < text_len) break;
    }

    if (safe_boundary == text_len) return text_len;
    if (soft_boundary > 0) return soft_boundary;
    return safe_boundary;
}

/* SYN6988 是单通道离线播报器，不适合把一整段大模型文本排队读完。
 * 保留前两句和完整 UTF-8 字符，既维持答案重点，也让下一次唤醒能及时响应。 */
static size_t make_brief_request(const char *text, char *out, size_t out_sz)
{
    if (!text || !out || out_sz < 2) return 0;

    const char *cursor = text;
    size_t remaining = strlen(text);
    size_t oi = 0;
    size_t chunk_count = 0;
    bool truncated = false;

    while (remaining > 0 && chunk_count < MAX_REQUEST_CHUNKS) {
        while (remaining > 0 && (*cursor == ' ' || *cursor == '\t' ||
                                 *cursor == '\r' || *cursor == '\n')) {
            cursor++;
            remaining--;
        }
        if (remaining == 0) break;

        const size_t chunk_len = find_sentence_chunk_len(cursor, remaining);
        if (chunk_len == 0) break;

        size_t pos = 0;
        while (pos < chunk_len) {
            const size_t char_len = utf8_char_bytes_n(cursor + pos, chunk_len - pos);
            if (char_len == 0 || oi + char_len >= out_sz) {
                truncated = true;
                break;
            }
            memcpy(out + oi, cursor + pos, char_len);
            oi += char_len;
            pos += char_len;
        }
        cursor += chunk_len;
        remaining -= chunk_len;
        chunk_count++;
        if (truncated) break;
    }

    out[oi] = '\0';
    if (remaining > 0 || truncated) {
        ESP_LOGI(TAG, "TTS reply shortened to %zu bytes / %zu chunks", oi, chunk_count);
    }
    return oi;
}

static uint32_t request_hash(const char *text)
{
    uint32_t hash = 2166136261U; /* FNV-1a */
    while (*text) {
        hash ^= (uint8_t)*text++;
        hash *= 16777619U;
    }
    return hash;
}

/* Apply pronunciation replacements. false means the output would truncate. */
static bool apply_pronun_fix(const char *in, char *out, size_t out_sz)
{
    if (!in || !out || out_sz == 0) return false;
    size_t oi = 0;
    while (*in && oi + 1 < out_sz) {
        if (try_numeric_unit_fix(&in, out, &oi, out_sz)) {
            continue;
        }
        bool matched = false;
        for (size_t k = 0; k < sizeof(s_pronun_fix) / sizeof(s_pronun_fix[0]); k++) {
            size_t flen = strlen(s_pronun_fix[k].from);
            if (strncmp(in, s_pronun_fix[k].from, flen) == 0) {
                size_t tlen = strlen(s_pronun_fix[k].to);
                if (oi + tlen < out_sz) {
                    memcpy(out + oi, s_pronun_fix[k].to, tlen);
                    oi += tlen;
                } else if (oi + flen < out_sz) {
                    /* The pronunciation tag expands the text.  If a rare
                     * long reply reaches the queue limit, preserve the
                     * original Chinese word rather than silently dropping it. */
                    memcpy(out + oi, in, flen);
                    oi += flen;
                } else {
                    out[oi] = '\0';
                    return false;
                }
                in += flen;
                matched = true;
                break;
            }
        }
        if (!matched) {
            const size_t remaining = strlen(in);
            const size_t char_len = utf8_char_bytes_n(in, remaining);
            if (char_len == 0 || oi + char_len >= out_sz) {
                out[oi] = '\0';
                return false;
            }
            memcpy(out + oi, in, char_len);
            oi += char_len;
            in += char_len;
        }
    }
    out[oi] = '\0';
    return *in == '\0';
}

static void speak_fixed_text(const char *fixed,
                             uint8_t *utf16, size_t utf16_size)
{
    if (!fixed || !fixed[0] || !utf16 || utf16_size < 2) return;

    char styled[MAX_TEXT + SYN6988_PRESET_RESERVE];
    const int style_len = snprintf(styled, sizeof(styled), "%s%s",
                                   SYN6988_ASSISTANT_PRESET, fixed);
    const char *to_speak = (style_len > 0 && (size_t)style_len < sizeof(styled)) ?
                           styled : fixed;
    const size_t utf16_len = utf8_to_utf16le(to_speak, utf16, utf16_size);
    if (utf16_len == 0) {
        ESP_LOGW(TAG, "TTS sentence produced no UTF-16 payload: %.80s", fixed);
        return;
    }

    uint8_t frame[5];
    const int dl = (int)(utf16_len + 2);
    frame[0] = 0xFD;
    frame[1] = (dl >> 8) & 0xFF;
    frame[2] = dl & 0xFF;
    frame[3] = 0x01;  /* CMD: 合成播放 */
    frame[4] = 0x03;  /* ENC: Unicode */

    uart_flush_input(UART_NUM);
    uart_write_bytes(UART_NUM, (const char *)frame, sizeof(frame));
    uart_write_bytes(UART_NUM, (const char *)utf16, utf16_len);
    uart_wait_tx_done(UART_NUM, pdMS_TO_TICKS(1000));

    ESP_LOGI(TAG, "Speak UTF-8 (%zu UTF16 bytes): \"%s\"", utf16_len, fixed);

    /* 有状态返回时 wait_done 会提前结束；无状态线时按字符数估时。 */
    uint32_t est_ms = 300 + (uint32_t)(utf16_len / 2) * 160;
    if (est_ms > 9000) est_ms = 9000;
    synth6988_wait_done(est_ms);
    vTaskDelay(pdMS_TO_TICKS(GAP_MS));
}

static size_t utf8_safe_midpoint(const char *text, size_t text_len)
{
    const size_t target = text_len / 2;
    size_t pos = 0;
    size_t before_target = 0;

    while (pos < text_len) {
        const size_t char_len = utf8_char_bytes_n(text + pos, text_len - pos);
        if (char_len == 0) break;
        const size_t next = pos + char_len;
        if (next > target) break;
        before_target = next;
        pos = next;
    }
    if (before_target > 0 && before_target < text_len) return before_target;

    const size_t first_len = utf8_char_bytes_n(text, text_len);
    return first_len < text_len ? first_len : 0;
}

typedef struct {
    const char *text;
    size_t len;
} normalize_range_t;

#define NORMALIZE_RANGE_STACK 16

/* Normalize one raw sentence without recursion.  In the rare case where many
 * pronunciation tags expand beyond MAX_TEXT, a tiny explicit range stack
 * splits the source at UTF-8 boundaries while preserving left-to-right order. */
static void speak_raw_chunk(const char *raw, size_t raw_len,
                            uint8_t *utf16, size_t utf16_size)
{
    if (!raw || raw_len == 0) return;
    if (raw_len > RAW_CHUNK_MAX_BYTES) {
        ESP_LOGE(TAG, "Internal TTS chunk overflow: %zu bytes", raw_len);
        return;
    }

    normalize_range_t ranges[NORMALIZE_RANGE_STACK];
    size_t range_count = 1;
    ranges[0].text = raw;
    ranges[0].len = raw_len;

    char source[RAW_CHUNK_MAX_BYTES + 1];
    char fixed[MAX_TEXT];

    while (range_count > 0) {
        const normalize_range_t range = ranges[--range_count];
        memcpy(source, range.text, range.len);
        source[range.len] = '\0';

        if (apply_pronun_fix(source, fixed, sizeof(fixed))) {
            speak_fixed_text(fixed, utf16, utf16_size);
            continue;
        }

        const size_t split = utf8_safe_midpoint(range.text, range.len);
        if (split == 0 || range_count + 2 > NORMALIZE_RANGE_STACK) {
            /* Never discard source text merely because a pronunciation tag
             * expands too far.  Raw UTF-8 is always shorter than MAX_TEXT. */
            ESP_LOGW(TAG, "Pronunciation normalization overflow; speaking raw text: %.80s",
                     source);
            speak_fixed_text(source, utf16, utf16_size);
            continue;
        }

        ESP_LOGW(TAG, "Pronunciation normalization overflow; splitting %zu-byte sentence",
                 range.len);
        /* LIFO: push right first so the left half is played first. */
        ranges[range_count++] = (normalize_range_t) {
            .text = range.text + split,
            .len = range.len - split,
        };
        ranges[range_count++] = (normalize_range_t) {
            .text = range.text,
            .len = split,
        };
    }
}

static void speak_request_text(const char *text,
                               uint8_t *utf16, size_t utf16_size)
{
    const char *cursor = text;
    size_t remaining = strlen(text);

    while (remaining > 0) {
        while (remaining > 0 &&
               (*cursor == ' ' || *cursor == '\t' ||
                *cursor == '\r' || *cursor == '\n')) {
            cursor++;
            remaining--;
        }
        if (remaining == 0) break;

        const size_t chunk_len = find_sentence_chunk_len(cursor, remaining);
        if (chunk_len == 0) {
            ESP_LOGE(TAG, "Unable to find UTF-8-safe TTS sentence boundary");
            break;
        }

        speak_raw_chunk(cursor, chunk_len, utf16, utf16_size);
        cursor += chunk_len;
        remaining -= chunk_len;
    }
}

/* force=true bypasses the short duplicate window. Normal requests are only
 * deduplicated when the exact same complete request is repeated immediately;
 * the same answer remains speakable again later in the conversation. */
static void speak_enqueue(const char *utf8_text, bool force)
{
    if (!utf8_text || !utf8_text[0] || !s_speak_ready ||
            !s_speak_q || !s_enqueue_mutex) return;

    const uint32_t mutex_wait_ms = force ? 1500U : 1000U;
    if (xSemaphoreTake(s_enqueue_mutex, pdMS_TO_TICKS(mutex_wait_ms)) != pdTRUE) {
        ESP_LOGW(TAG, "TTS enqueue busy; request not queued: %.80s", utf8_text);
        return;
    }

    char brief_text[MAX_REQUEST_BYTES + 1];
    const size_t request_len = make_brief_request(utf8_text, brief_text, sizeof(brief_text));
    if (request_len == 0) {
        xSemaphoreGive(s_enqueue_mutex);
        return;
    }

    const uint32_t hash = request_hash(brief_text);
    const TickType_t now = xTaskGetTickCount();
    if (!force && s_last_request_valid &&
        hash == s_last_request_hash && request_len == s_last_request_len &&
        (TickType_t)(now - s_last_request_tick) < pdMS_TO_TICKS(DUPLICATE_WINDOW_MS)) {
        xSemaphoreGive(s_enqueue_mutex);
        return;
    }

    char *request_text = heap_caps_malloc(request_len + 1,
                                           MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!request_text) {
        ESP_LOGE(TAG, "TTS PSRAM allocation failed (%zu bytes): %.80s",
                 request_len + 1, utf8_text);
        xSemaphoreGive(s_enqueue_mutex);
        return;
    }
    memcpy(request_text, brief_text, request_len + 1);

    speak_item_t item = { .text = request_text };
    speak_pending_add();
    const TickType_t queue_wait = pdMS_TO_TICKS(force ?
                                                FORCE_SEND_WAIT_MS :
                                                QUEUE_SEND_WAIT_MS);
    if (xQueueSend(s_speak_q, &item, queue_wait) != pdTRUE) {
        speak_pending_done();
        heap_caps_free(request_text);
        ESP_LOGW(TAG, "TTS %s request queue full after wait; request not queued: %.80s",
                 force ? "forced" : "normal", utf8_text);
        xSemaphoreGive(s_enqueue_mutex);
        return;
    }

    s_last_request_hash = hash;
    s_last_request_len = request_len;
    s_last_request_tick = xTaskGetTickCount();
    s_last_request_valid = true;

    xSemaphoreGive(s_enqueue_mutex);
}

void synth6988_speak_utf8(const char *utf8_text)       { speak_enqueue(utf8_text, false); }
void synth6988_speak_utf8_force(const char *utf8_text) { speak_enqueue(utf8_text, true);  }

bool synth6988_is_busy(void)
{
    uint32_t pending;
    portENTER_CRITICAL(&s_speak_state_mux);
    pending = s_pending_speeches;
    portEXIT_CRITICAL(&s_speak_state_mux);
    return s_speaking || pending > 0;
}
