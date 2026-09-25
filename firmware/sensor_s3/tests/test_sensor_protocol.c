#include "sensor_protocol.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    char line[320];
    sensor_wire_frame_t f={.seq=UINT32_MAX,.uptime_ms=UINT32_MAX,.warmup_pct=100,
        .temperature=23.5f,.humidity=61.2f,.smoke_raw=4095,.eco2_ppm=500,.tvoc_ppb=12};
    size_t len=sensor_protocol_format(line,sizeof(line),&f);
    assert(len>0 && len<320 && line[len-2]=='\r' && line[len-1]=='\n');
    assert(strstr(line,"\"s3_seq\":4294967295") && strstr(line,"\"s3_uptime_ms\":4294967295"));
    assert(strstr(line,"\"temp\":23.5") && strstr(line,"\"co2\":500"));
    fputs(line,stdout);
    f.quality_flags=S3_QUALITY_MQ_WARMUP|S3_QUALITY_SGP_WARMUP;f.warmup_pct=0;
    len=sensor_protocol_format(line,sizeof(line),&f);
    assert(len>0 && strstr(line,"\"temp\":") && !strstr(line,"\"smoke\":") && !strstr(line,"\"co2\":"));
    fputs(line,stdout);
    f.quality_flags=S3_QUALITY_DHT_FAILED|S3_QUALITY_MQ_ADC_FAILED|S3_QUALITY_SGP_FAILED;
    len=sensor_protocol_format(line,sizeof(line),&f);
    assert(len>0 && !strstr(line,"\"temp\":") && !strstr(line,"\"humidity\":") && !strstr(line,"\"smoke\":") && !strstr(line,"\"tvoc\":"));
    fputs(line,stdout);
    f.quality_flags=0;f.temperature=NAN;f.smoke_raw=4096;
    assert(sensor_protocol_format(line,sizeof(line),&f)>0);
    assert(!strstr(line,"\"temp\":") && !strstr(line,"\"smoke\":") && strstr(line,"\"co2\":"));
    char small[9];memset(small,'X',sizeof(small));
    assert(sensor_protocol_format(small,8,&f)==0 && small[0]==0 && small[8]=='X');
    sensor_command_t c;
    assert(sensor_protocol_parse_command("CMD:PING:4294967295",&c) && c.kind==S3_CMD_PING && c.value==UINT32_MAX);
    assert(sensor_protocol_parse_command("CMD:BUZ:1",&c) && c.kind==S3_CMD_BUZZER && c.value==1);
    assert(sensor_protocol_parse_command("CMD:BUZ:0",&c) && c.value==0);
    assert(sensor_protocol_parse_command("CMD:DOOR:1",&c) && c.kind==S3_CMD_DOOR);
    assert(sensor_protocol_parse_command("CMD:FAN:100",&c) && c.kind==S3_CMD_FAN && c.value==100);
    const char *bad[]={"CMD:BUZ:2","CMD:BUZ:-1","CMD:BUZ:x","CMD:BUZ:1junk","CMD:BUZ:",
        "CMD:PING:4294967296","CMD:PING:1\nCMD:BUZ:1","CMD:FAN:101","garbageCMD:BUZ:1"};
    for(size_t i=0;i<sizeof(bad)/sizeof(bad[0]);i++)
        assert(!sensor_protocol_parse_command(bad[i],&c) && c.kind==S3_CMD_NONE);
    return 0;
}
