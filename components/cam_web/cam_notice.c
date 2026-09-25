#include "cam_web.h"
#include "project_config.h"
#include "vision_review.h"
#include "esp_http_server.h"
#include "esp_timer.h"
#include "cJSON.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>

#ifndef CFG_VISION_NOTICE_TOKEN
#define CFG_VISION_NOTICE_TOKEN ""
#endif
static cam_web_vision_notice_cb_t callback;
/* HTTP server serializes handlers. Keep only accepted notice IDs. */
static char recent[16][49];
static unsigned cursor;
void cam_web_set_vision_notice_cb(cam_web_vision_notice_cb_t cb) { callback=cb; }
static esp_err_t reply(httpd_req_t *req, const char *status, const char *json)
{
    httpd_resp_set_status(req,status);
    httpd_resp_set_type(req,"application/json");
    httpd_resp_set_hdr(req,"Cache-Control","no-store");
    return httpd_resp_sendstr(req,json);
}
static bool token(const cJSON *item)
{
    if (!cJSON_IsString(item) || !item->valuestring[0] || strlen(item->valuestring)>48) return false;
    for (const unsigned char *p=(const unsigned char *)item->valuestring; *p; ++p)
        if (!((*p>='a'&&*p<='z')||(*p>='A'&&*p<='Z')||(*p>='0'&&*p<='9')||*p=='-'||*p=='_'||*p=='.')) return false;
    return true;
}
esp_err_t cam_web_notice_handler(httpd_req_t *req)
{
    const char *expected=CFG_VISION_NOTICE_TOKEN;
    size_t len=strlen(expected);
    if (len<32 || len>96 || !callback)
        return reply(req,"503 Service Unavailable","{\"accepted\":false,\"error\":\"not_configured\"}");
    char key[97]={0};
    if (httpd_req_get_hdr_value_len(req,"X-Vision-Key")!=len ||
        httpd_req_get_hdr_value_str(req,"X-Vision-Key",key,sizeof(key))!=ESP_OK)
        return reply(req,"401 Unauthorized","{\"accepted\":false}");
    unsigned diff=0;
    for (size_t i=0;i<len;++i) diff|=(unsigned char)key[i]^(unsigned char)expected[i];
    if (diff) return reply(req,"401 Unauthorized","{\"accepted\":false}");
    if (req->content_len<2 || req->content_len>1024)
        return reply(req,"400 Bad Request","{\"accepted\":false,\"error\":\"size\"}");
    char body[1025]; int received=0;
    int64_t start=esp_timer_get_time();
    while (received<req->content_len) {
        int n=httpd_req_recv(req,body+received,req->content_len-received);
        if (n<=0 || esp_timer_get_time()-start>2000000)
            return reply(req,"408 Request Timeout","{\"accepted\":false}");
        received+=n;
    }
    body[received]=0;
    if (memchr(body,0,received)) return reply(req,"400 Bad Request","{\"accepted\":false}");
    const char *end=NULL;
    cJSON *root=cJSON_ParseWithOpts(body,&end,true);
    cJSON *age=cJSON_GetObjectItemCaseSensitive(root,"age_ms");
    cJSON *id=cJSON_GetObjectItemCaseSensitive(root,"notice_id");
    cJSON *frame=cJSON_GetObjectItemCaseSensitive(root,"frame_id");
    vision_review_result_t parsed;
    double elapsed=(esp_timer_get_time()-start)/1000.0;
    bool valid=cJSON_IsObject(root) && token(id) && token(frame) && cJSON_IsNumber(age) &&
        isfinite(age->valuedouble) && age->valuedouble>=0 &&
        age->valuedouble+elapsed<VISION_REVIEW_TTL_MS && vision_review_parse(body,&parsed);
    if (!valid) { cJSON_Delete(root); return reply(req,"400 Bad Request","{\"accepted\":false,\"error\":\"schema_or_age\"}"); }
    for (unsigned i=0;i<16;++i) if (!strcmp(recent[i],id->valuestring)) {
        cJSON_Delete(root);
        return reply(req,"200 OK","{\"accepted\":true,\"duplicate\":true}");
    }
    cJSON_SetNumberValue(age,age->valuedouble+elapsed);
    char *normalized=cJSON_PrintUnformatted(root);
    esp_err_t ret=normalized ? callback(normalized) : ESP_ERR_NO_MEM;
    free(normalized);
    if (ret==ESP_OK) { strlcpy(recent[cursor++%16],id->valuestring,49); }
    cJSON_Delete(root);
    if (ret!=ESP_OK) return reply(req,"409 Conflict","{\"accepted\":false,\"error\":\"busy_or_unavailable\"}");
    return reply(req,"200 OK","{\"accepted\":true,\"delivery\":\"accepted_not_playback_confirmation\"}");
}
