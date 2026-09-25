#include "sensor_protocol.h"
#include <inttypes.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static bool append(char *out,size_t capacity,size_t *used,const char *format,...)
{
    if(*used>=capacity)return false;
    va_list args;va_start(args,format);
    int count=vsnprintf(out+*used,capacity-*used,format,args);
    va_end(args);
    if(count<0||(size_t)count>=capacity-*used)return false;
    *used+=(size_t)count;return true;
}
size_t sensor_protocol_format(char *out,size_t capacity,const sensor_wire_frame_t *frame)
{
    if(!out||!capacity||!frame)return 0;
    size_t used=0;out[0]=0;
    if(frame->warmup_pct>100) return 0;
    uint32_t flags=frame->quality_flags;
    if(!isfinite(frame->temperature)||!isfinite(frame->humidity)||
       frame->temperature < -40 || frame->temperature > 125 ||
       frame->humidity < 0 || frame->humidity > 100)flags|=S3_QUALITY_DHT_FAILED;
    if(frame->smoke_raw>4095)flags|=S3_QUALITY_MQ_ADC_FAILED;
    if(!append(out,capacity,&used,"{\"s3_seq\":%"PRIu32",\"s3_uptime_ms\":%"PRIu32
               ",\"s3_quality_flags\":%"PRIu32",\"s3_warmup_pct\":%u",
               frame->seq,frame->uptime_ms,flags,(unsigned)frame->warmup_pct))goto failed;
    if(!(flags&S3_QUALITY_DHT_FAILED)&&
       !append(out,capacity,&used,",\"temp\":%.1f,\"humidity\":%.1f",
               (double)frame->temperature,(double)frame->humidity))goto failed;
    if(!(flags&(S3_QUALITY_MQ_ADC_FAILED|S3_QUALITY_MQ_WARMUP))&&
       !append(out,capacity,&used,",\"smoke\":%u",(unsigned)frame->smoke_raw))goto failed;
    if(!(flags&(S3_QUALITY_SGP_FAILED|S3_QUALITY_SGP_WARMUP))&&
       !append(out,capacity,&used,",\"co2\":%u,\"tvoc\":%u",
               (unsigned)frame->eco2_ppm,(unsigned)frame->tvoc_ppb))goto failed;
    if(!append(out,capacity,&used,"}\r\n"))goto failed;
    return used;
failed:
    out[0]=0;return 0;
}
bool sensor_protocol_parse_command(const char *line,sensor_command_t *command)
{
    if(!line||!command)return false;
    *command=(sensor_command_t){0};
    const char *value=NULL;uint32_t maximum=0;
    if(!strncmp(line,"CMD:PING:",9)){command->kind=S3_CMD_PING;value=line+9;maximum=UINT32_MAX;}
    else if(!strncmp(line,"CMD:BUZ:",8)){command->kind=S3_CMD_BUZZER;value=line+8;maximum=1;}
    else if(!strncmp(line,"CMD:DOOR:",9)){command->kind=S3_CMD_DOOR;value=line+9;maximum=1;}
    else if(!strncmp(line,"CMD:FAN:",8)){command->kind=S3_CMD_FAN;value=line+8;maximum=100;}
    if(!value||!*value||strlen(value)>10)goto failed;
    uint64_t result=0;
    for(const unsigned char *p=(const unsigned char*)value;*p;p++){
        if(*p<'0'||*p>'9')goto failed;
        result=result*10+(*p-'0');if(result>maximum)goto failed;
    }
    command->value=(uint32_t)result;return true;
failed:
    *command=(sensor_command_t){0};return false;
}
