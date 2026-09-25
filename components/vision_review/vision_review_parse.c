#include "vision_review.h"
#include "cJSON.h"
#include <string.h>

static bool copy_text(char *dst, size_t capacity, const cJSON *field)
{
    if (!cJSON_IsString(field) || !field->valuestring || !field->valuestring[0]) return false;
    const char *src=field->valuestring;
    size_t length=strlen(src), n=length<capacity-1?length:capacity-1;
    if (n<length) while(n && ((unsigned char)src[n]&0xc0)==0x80) --n;
    memcpy(dst,src,n);dst[n]=0;
    return n>0;
}
bool vision_review_parse(const char *text, vision_review_result_t *result)
{
    if (!result) return false;
    memset(result,0,sizeof(*result));
    if (!text || strlen(text)>4096) return false;
    cJSON *root=cJSON_ParseWithOpts(text,NULL,true);
    if (!cJSON_IsObject(root)) {cJSON_Delete(root);return false;}
    cJSON *outcome=cJSON_GetObjectItemCaseSensitive(root,"outcome");
    bool ok=cJSON_IsString(outcome);
    if(ok) {
        if(!strcmp(outcome->valuestring,"attention")) result->outcome=REVIEW_ATTENTION;
        else if(!strcmp(outcome->valuestring,"no_obvious_risk")) result->outcome=REVIEW_NO_OBVIOUS_RISK;
        else if(strcmp(outcome->valuestring,"uncertain")) ok=false;
    }
    ok=ok && copy_text(result->summary,sizeof(result->summary),cJSON_GetObjectItemCaseSensitive(root,"summary"))
        && copy_text(result->action,sizeof(result->action),cJSON_GetObjectItemCaseSensitive(root,"action"));
    cJSON_Delete(root);
    if(!ok) memset(result,0,sizeof(*result));
    return ok;
}
