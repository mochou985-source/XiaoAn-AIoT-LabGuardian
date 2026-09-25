#include "face_storage_guard.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
static uint8_t bytes[1025];
static size_t read_bytes, reads, fail_offset;
static esp_err_t read_memory(void *user,size_t offset,void *out,size_t length)
{
    assert(user==bytes && offset==read_bytes && length<=512 && offset+length<=sizeof(bytes));
    reads++;
    if(offset==fail_offset) return ESP_FAIL;
    memcpy(out,bytes+offset,length);read_bytes+=length;
    return ESP_OK;
}
static void reset(void){memset(bytes,0xff,sizeof(bytes));read_bytes=reads=0;fail_offset=SIZE_MAX;}
int main(void)
{
    reset();assert(face_storage_check_blank(sizeof(bytes),read_memory,bytes)==ESP_OK);
    assert(read_bytes==sizeof(bytes)&&reads==3);
    reset();bytes[0]=0;assert(face_storage_check_blank(sizeof(bytes),read_memory,bytes)==ESP_ERR_INVALID_STATE);
    reset();bytes[512]=0xfe;assert(face_storage_check_blank(sizeof(bytes),read_memory,bytes)==ESP_ERR_INVALID_STATE);
    reset();bytes[1024]=0;assert(face_storage_check_blank(sizeof(bytes),read_memory,bytes)==ESP_ERR_INVALID_STATE);
    reset();fail_offset=0;assert(face_storage_check_blank(sizeof(bytes),read_memory,bytes)==ESP_FAIL);
    reset();fail_offset=512;assert(face_storage_check_blank(sizeof(bytes),read_memory,bytes)==ESP_FAIL);
    reset();fail_offset=1024;assert(face_storage_check_blank(sizeof(bytes),read_memory,bytes)==ESP_FAIL);
    reset();assert(face_storage_check_blank(0,read_memory,bytes)==ESP_ERR_INVALID_ARG&&!reads);
    reset();assert(face_storage_check_blank(sizeof(bytes),NULL,bytes)==ESP_ERR_INVALID_ARG&&!reads);
    reset();assert(face_storage_check_blank(1,read_memory,bytes)==ESP_OK&&read_bytes==1&&reads==1);
    puts("face_storage_guard: 10 erased/nonblank/read-failure/boundary cases PASS");
}
