#include "guardian_monitor.h"
#include "vision_review.h"
#include "uart_sensor.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "nvs.h"
#include "cJSON.h"
#include <stdio.h>
#include <string.h>

static SemaphoreHandle_t lock;
static guardian_core_t core;
static uint32_t notified_sequence;
static uint32_t saved_flags = UINT32_MAX;
static uint32_t epoch;
static char boot_id[12];
static bool last_seq_valid;
static uint32_t last_seq, last_uptime;
static bool last_uptime_valid;
static const char *titles[4] = {"温度超过原型阈值", "烟雾原始读数超过阈值", "等效CO2读数偏高", "TVOC读数偏高"};
static const char *types[4] = {"temperature", "smoke_raw", "eco2", "tvoc"};
static void persist(void) {
    uint32_t flags=0;
    for(int i=0;i<4;i++) {
        if(core.events[i].latched) flags|=1U<<i;
        if(core.events[i].acknowledged) flags|=1U<<(i+4);
    }
    if(flags==saved_flags) return;
    nvs_handle_t h;
    if(nvs_open("guardian",NVS_READWRITE,&h)!=ESP_OK) return;
    esp_err_t e=nvs_set_u32(h,"epoch",epoch);
    if(e==ESP_OK) e=nvs_set_blob(h,"events",core.events,sizeof(core.events));
    if(e==ESP_OK) e=nvs_set_u32(h,"nextseq",core.next_sequence);
    if(e==ESP_OK) e=nvs_commit(h);
    if(e==ESP_OK) saved_flags=flags;
    nvs_close(h);
}
esp_err_t guardian_monitor_init(void) {
    if(lock) return ESP_OK;
    lock=xSemaphoreCreateMutex();
    if(!lock) return ESP_ERR_NO_MEM;
    /* Existing project thresholds, for prototype warnings only. These are not
     * certified gas/fire limits and must be calibrated for the installation. */
    guard_config_t cfg={CFG_ALARM_TEMP_HIGH_C,CFG_ALARM_SMOKE_RAW,CFG_ALARM_CO2_PPM,CFG_ALARM_TVOC_PPB,8000,10000};
    guardian_core_init(&core,&cfg);
    epoch=esp_random();
    nvs_handle_t h;
    if(nvs_open("guardian",NVS_READONLY,&h)==ESP_OK) {
        size_t size=sizeof(core.events);
        uint32_t old_epoch=0;
        if(nvs_get_u32(h,"epoch",&old_epoch)==ESP_OK && nvs_get_blob(h,"events",core.events,&size)==ESP_OK && size==sizeof(core.events)) {
            epoch=old_epoch;
            (void)nvs_get_u32(h,"nextseq",&core.next_sequence);
            for(int i=0;i<4;i++) {
                core.events[i].recovered=false;
                core.events[i].normal_since_ms=-1;
                core.events[i].created_ms=0; /* original wall time lives in gateway log */
            }
        }
        nvs_close(h);
    }
    snprintf(boot_id,sizeof(boot_id),"%08lx",(unsigned long)epoch);
    guardian_core_tick(&core,0);
    return ESP_OK;
}
void guardian_monitor_ingest(sensor_data_t *s) {
    if(!s||!lock) return;
    xSemaphoreTake(lock,portMAX_DELAY);
    bool expired=core.seen && esp_timer_get_time()/1000-core.sample.received_ms>core.config.stale_ms;
    /* The legacy protocol has no authenticated boot ID. A falling uptime is
     * only accepted as a possible reboot after the old link has expired; it
     * must never let an older packet refresh an otherwise live sequence. */
    bool restart=expired && s->source_uptime_valid && last_uptime_valid &&
        s->source_uptime_ms<last_uptime && s->source_uptime_ms<30000;
    if(s->source_sequence_valid && last_seq_valid && !restart && (int32_t)(s->source_sequence-last_seq)<=0) {
        xSemaphoreGive(lock); return; /* duplicate does not refresh data TTL */
    }
    if(restart) {
        /* Explicit source restart invalidates ongoing recovery observation. */
        for(int i=0;i<4;i++) { core.events[i].normal_since_ms=-1; core.events[i].recovered=false; }
    }
    guard_sample_t sample={.temperature=s->temperature,.humidity=s->humidity,.smoke_raw=s->smoke_raw,
        .eco2_ppm=s->co2_ppm,.tvoc_ppb=s->tvoc_ppb,.mask=s->payload_mask,
        .quality_ok=!s->source_quality_valid || !(s->source_quality_flags & ~SENSOR_QUALITY_KNOWN),
        .received_ms=esp_timer_get_time()/1000,
        .source_sequence=s->source_sequence, .source_quality_flags=s->source_quality_flags,
        .source_warmup_pct=s->source_warmup_pct, .source_sequence_valid=s->source_sequence_valid,
        .source_quality_valid=s->source_quality_valid, .source_warmup_valid=s->source_warmup_valid};
    if(guardian_core_accept(&core,&sample)) {
        last_seq_valid=s->source_sequence_valid; last_seq=s->source_sequence;
        last_uptime_valid=s->source_uptime_valid; last_uptime=s->source_uptime_ms;
    }
    xSemaphoreGive(lock);
}
bool guardian_monitor_tick(void) {
    if(!lock) return false;
    xSemaphoreTake(lock,portMAX_DELAY);
    guardian_core_tick(&core,esp_timer_get_time()/1000);
    bool unacknowledged=false;
    for(int i=0;i<4;i++) if(core.events[i].latched && !core.events[i].acknowledged) unacknowledged=true;
    bool changed=core.pending>0 && unacknowledged && core.next_sequence!=notified_sequence;
    notified_sequence=core.next_sequence;
    persist(); /* only writes on latch/ack/reset transition */
    xSemaphoreGive(lock);
    return changed;
}
void guardian_monitor_get(guardian_core_t *out) {
    if(!out) return;
    memset(out,0,sizeof(*out));
    if(!lock) return;
    xSemaphoreTake(lock,portMAX_DELAY); *out=core; xSemaphoreGive(lock);
}
void guardian_monitor_acknowledge(void) {
    if(!lock) return;
    xSemaphoreTake(lock,portMAX_DELAY); guardian_core_acknowledge(&core); persist(); xSemaphoreGive(lock);
}
void guardian_monitor_acknowledge_snapshot(const uint32_t sequences[4]) {
    if(!lock || !sequences) return;
    xSemaphoreTake(lock,portMAX_DELAY);
    for(int i=0;i<4;i++) if(core.events[i].latched && sequences[i] && core.events[i].sequence==sequences[i])
        core.events[i].acknowledged=true;
    persist(); xSemaphoreGive(lock);
}
bool guardian_monitor_reset(void) {
    if(!lock) return false;
    xSemaphoreTake(lock,portMAX_DELAY);
    guardian_core_tick(&core,esp_timer_get_time()/1000);
    bool ok=guardian_core_reset(&core); if(ok) persist();
    xSemaphoreGive(lock); return ok;
}
static void value(cJSON *root,const char *name,double n,bool valid) {
    if(valid) cJSON_AddNumberToObject(root,name,n); else cJSON_AddNullToObject(root,name);
}
char *guardian_monitor_json(const char *node_id) {
    guardian_core_t g; guardian_monitor_get(&g);
    int64_t now=esp_timer_get_time()/1000;
    guardian_core_tick(&g,now);
    vision_review_snapshot_t v={0}; vision_review_get(&v);
    cJSON *root=cJSON_CreateObject();
    if(!root) return NULL;
    cJSON *node=cJSON_AddObjectToObject(root,"node");
    cJSON_AddStringToObject(node,"id",node_id); cJSON_AddStringToObject(node,"name",node_id);
    cJSON_AddStringToObject(node,"location",""); cJSON_AddStringToObject(root,"boot_id",boot_id);
    bool fresh=g.seen && g.quality!=GUARD_STALE && g.sample.quality_ok;
    value(root,"temperature",g.sample.temperature,fresh&&(g.sample.mask&GUARD_TEMP));
    value(root,"humidity",g.sample.humidity,fresh&&(g.sample.mask&GUARD_HUM));
    value(root,"smoke_raw",g.sample.smoke_raw,fresh&&(g.sample.mask&GUARD_SMOKE));
    value(root,"co2_ppm",g.sample.eco2_ppm,fresh&&(g.sample.mask&GUARD_ECO2));
    value(root,"tvoc_ppb",g.sample.tvoc_ppb,fresh&&(g.sample.mask&GUARD_TVOC));
    cJSON_AddBoolToObject(root,"temp_alarm",g.events[0].latched);
    cJSON_AddBoolToObject(root,"smoke_alarm",g.events[1].latched);
    cJSON_AddBoolToObject(root,"gas_alarm",g.events[2].latched||g.events[3].latched);
    const char *unknown[]={"door_open","fan_on","buzzer_on","risk_fused","risk_load","risk_sensor","risk_baseline","risk_vision","baseline","scene_id"};
    for(unsigned i=0;i<sizeof(unknown)/sizeof(unknown[0]);i++) cJSON_AddNullToObject(root,unknown[i]);
    cJSON_AddBoolToObject(root,"baseline_ready",false);
    cJSON_AddStringToObject(root,"scene",guardian_status_name(g.status));
    cJSON *sampling=cJSON_AddObjectToObject(root,"sampling");
    cJSON_AddNumberToObject(sampling,"accepted_samples",g.sample_count);
    value(sampling,"source_seq",g.sample.source_sequence,g.seen && g.sample.source_sequence_valid);
    value(sampling,"warmup_pct",g.sample.source_warmup_pct,g.seen && g.sample.source_warmup_valid);
    value(sampling,"quality_flags",g.sample.source_quality_flags,g.seen && g.sample.source_quality_valid);
    value(sampling,"age_ms",now-g.sample.received_ms,g.seen);
    cJSON *safe=cJSON_AddObjectToObject(root,"safety");
    cJSON_AddStringToObject(safe,"status",guardian_status_name(g.status));
    cJSON_AddStringToObject(safe,"sensor_quality",guardian_quality_name(g.quality));
    value(safe,"sensor_age_ms",g.seen?now-g.sample.received_ms:0,g.seen);
    cJSON_AddNumberToObject(safe,"sensor_ttl_ms",g.config.stale_ms);
    cJSON_AddBoolToObject(safe,"limits_configured",false);
    cJSON_AddStringToObject(safe,"limit_note","沿用原型阈值，尚未进行现场标定；eCO2不是实测CO2");
    cJSON *events=cJSON_AddArrayToObject(safe,"active_events");
    for(int i=0;i<4;i++) if(g.events[i].latched) {
        cJSON *event=cJSON_CreateObject(); char id[32];
        snprintf(id,sizeof(id),"%s-%lu",boot_id,(unsigned long)g.events[i].sequence);
        cJSON_AddStringToObject(event,"id",id); cJSON_AddStringToObject(event,"type",types[i]);
        cJSON_AddStringToObject(event,"severity",i<=1?"danger":"warning");
        cJSON_AddStringToObject(event,"title",titles[i]);
        cJSON_AddStringToObject(event,"detail",g.events[i].recovered?"读数已恢复，等待现场复位":"核查现场；确认事件不会解除告警");
        cJSON_AddBoolToObject(event,"acknowledged",g.events[i].acknowledged);
        cJSON_AddBoolToObject(event,"recovery_ready",g.events[i].recovered);
        cJSON_AddNumberToObject(event,"created_uptime_ms",g.events[i].created_ms);
        cJSON_AddItemToArray(events,event);
    }
    cJSON *vision=cJSON_AddObjectToObject(root,"vision");
    cJSON_AddStringToObject(vision,"provider","MaixCAM Pro / WiFi / Doubao platform");
    cJSON_AddBoolToObject(vision,"ready",v.valid);
    cJSON_AddStringToObject(vision,"status",!v.valid?"unknown":v.result.outcome==REVIEW_ATTENTION?"warning":v.result.outcome==REVIEW_NO_OBVIOUS_RISK?"normal":"unknown");
    value(vision,"age_ms",v.age_ms,v.valid);
    cJSON_AddNumberToObject(vision,"ttl_ms",VISION_REVIEW_TTL_MS);
    cJSON_AddStringToObject(vision,"summary",v.valid?v.result.summary:v.busy?"WiFi图片已收到，视觉AI分析中":"等待有效WiFi图片及分析结果");
    cJSON_AddStringToObject(vision,"action",v.valid?v.result.action:"");
    cJSON_AddStringToObject(vision,"model","configured_on_gateway");
    cJSON_AddStringToObject(vision,"analysis_state",v.status);
    cJSON_AddBoolToObject(vision,"connected",v.connected);
    cJSON_AddBoolToObject(vision,"busy",v.busy);
    cJSON_AddStringToObject(vision,"frame_id",v.frame_id);
    cJSON_AddBoolToObject(vision,"advisory_only",true);
    cJSON *caps=cJSON_AddObjectToObject(root,"capabilities");
    cJSON_AddBoolToObject(caps,"actuation",false); cJSON_AddBoolToObject(caps,"safety_events",true);
    cJSON_AddBoolToObject(caps,"maixcam_events",true); cJSON_AddBoolToObject(caps,"physical_feedback",false);
    uart_sensor_diagnostics_t diag;uart_sensor_get_diagnostics(&diag);
    cJSON *uart=cJSON_AddObjectToObject(root,"uart");
    cJSON_AddNumberToObject(uart,"rx_gpio",4);cJSON_AddNumberToObject(uart,"tx_gpio",5);
    cJSON_AddNumberToObject(uart,"baud",115200);
    cJSON_AddNumberToObject(uart,"rx_bytes",diag.rx_bytes);
    cJSON_AddNumberToObject(uart,"accepted_frames",diag.accepted_frames);
    cJSON_AddNumberToObject(uart,"rejected_frames",diag.rejected_frames);
    cJSON_AddNumberToObject(uart,"pong_count",diag.pong_count);
    value(uart,"last_rx_age_ms",now-diag.last_rx_ms,diag.last_rx_ms>0);
    value(uart,"last_frame_age_ms",now-diag.last_frame_ms,diag.last_frame_ms>0);
    value(uart,"last_pong_age_ms",now-diag.last_pong_ms,diag.last_pong_ms>0);
    char *json=cJSON_PrintUnformatted(root); cJSON_Delete(root); return json;
}
