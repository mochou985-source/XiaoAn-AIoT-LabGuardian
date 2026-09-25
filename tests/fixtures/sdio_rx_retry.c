#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <inttypes.h>

typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_TIMEOUT -2
#define ESP_ERR_INVALID_STATE -3
#define EH_HOST_PORT_WAIT_FOREVER UINT32_MAX
#define EH_HOST_HOST_USES_STATIC_NETIF 0
#define EH_HOST_TRANSPORT_RESTART_ON_FAILURE 0
#define DO_COMBINED_REG_READ 1
#define EH_HOST_PORT_SDIO_HOST_RX_MODE 2
#define EH_HOST_PORT_SDIO_HOST_STREAMING_MODE 2
#define EH_HOST_PORT_SDIO_ALWAYS_HOST_RX_MAX_TRANSPORT_SIZE 3
#define EH_HOST_PORT_SDIO_RX_BLOCK_ONLY_XFER 1
#define ESP_BLOCK_SIZE 512
#define HOSTED_MEM_ALIGNMENT_64 64
#define REG_BUF_LEN 8
#define INT_RAW_INDEX 0
#define PACKET_LEN_INDEX 4
#define SDIO_INT_NEW_PACKET 0
#define SDIO_INT_START_THROTTLE 1
#define SDIO_INT_STOP_THROTTLE 2
#define ESP_OPEN_DATA_PATH 1
#define ESP_SLAVE_CMD53_END_ADDR 0x1f800
#define ESP_RX_BYTE_MAX 0x100000
#define SDIO_RX_STAGING_SLOTS 2
#define SDIO_RX_SLOT_WAIT_RETRIES 4
#define SDIO_RX_SLOT_WAIT_MS 2
#define EH_HOST_EVENT 0
#define EH_HOST_EVENT_TRANSPORT_FAILURE 0
#define EH_SET_BIT(x) (1U << (x))
#define ACQUIRE_LOCK false
#define unlikely(x) (x)
static const char *TAG = "test";
static void test_log(const char *tag, const char *format, ...) { (void)tag; (void)format; }
#define ESP_LOGD(...) test_log(__VA_ARGS__)
#define ESP_LOGV(...) test_log(__VA_ARGS__)
#define ESP_LOGE(...) test_log(__VA_ARGS__)
#define ESP_LOGW(...) test_log(__VA_ARGS__)
#define ESP_LOGI(...) test_log(__VA_ARGS__)

typedef struct { uint8_t *buf; uint32_t buf_size, data_len; } buf_info_t;
static struct { buf_info_t buffer[2]; int head, tail, count; } double_buf;
static volatile uint8_t s_running;
static uint8_t *reg_buf;
static uint32_t registers[2];
static uint8_t dma_buffer[16384];
static uint32_t sdio_rx_byte_count, sdio_rx_slot_drops;
static void *sdio_handle = (void *)1;
static void *sem_double_buf_free = (void *)2;
static void *sem_double_buf_xfer_data = (void *)3;
static bool locked, stop_on_backoff, read_error;
static unsigned fails_remaining, allocs, backoffs, interrupts_seen, reads, queued, clears;
static uint32_t expected_counter;

static void driver_lock(void) { assert(!locked); locked = true; }
static void driver_unlock(void) { assert(locked); locked = false; }
#define SDIO_DRV_LOCK() driver_lock()
#define SDIO_DRV_UNLOCK() driver_unlock()
static void eh_host_port_task_delay_ms(unsigned ms)
{
    if (ms == 20) {
        assert(!locked); /* Other bus users must progress during OOM backoff. */
        assert(sdio_rx_byte_count == expected_counter);
        ++backoffs;
        if (stop_on_backoff && backoffs == 3) s_running = 0;
    } else assert(ms == 100);
}
static bool is_transport_rx_ready(void) { return true; }
static void *eh_host_port_dma_alloc_aligned(uint32_t bytes, uint32_t alignment)
{
    assert(locked && bytes == 7168 && alignment == 64);
    ++allocs;
    if (fails_remaining) { --fails_remaining; return NULL; }
    return dma_buffer;
}
static void eh_host_port_dma_free(void *ptr) { assert(ptr == dma_buffer); }
static int eh_host_port_sdio_wait_slave_intr(void *handle, uint32_t wait)
{
    assert(handle == sdio_handle && wait == EH_HOST_PORT_WAIT_FOREVER && !locked);
    assert(++interrupts_seen == 1); /* No new notification after acknowledged OOM. */
    return ESP_OK;
}
static void sdio_generate_slave_intr(unsigned value) { assert(value == ESP_OPEN_DATA_PATH); }
static int sdio_read_regs(uint8_t *buffer)
{
    assert(locked && buffer == reg_buf);
    registers[0] = EH_SET_BIT(SDIO_INT_NEW_PACKET);
    registers[1] = 7140;
    return ESP_OK;
}
static void sdio_clear_intr(uint32_t value) { assert(locked && value == 1); ++clears; }
static void eh_host_wifi_tx_set_throttle(bool throttle) { (void)throttle; }
static int sdio_get_len_from_slave(uint32_t *len, uint32_t raw, bool take_lock)
{ assert(locked && !take_lock && raw == 7140); *len = raw; return ESP_OK; }
static int eh_host_port_sdio_read_block(void *handle, uint32_t addr, uint8_t *buffer, uint32_t size, bool take_lock)
{
    assert(locked && !take_lock && handle == sdio_handle);
    assert(addr == ESP_SLAVE_CMD53_END_ADDR - 7140 && size == 7168 && buffer == dma_buffer);
    assert(sdio_rx_byte_count == expected_counter);
    ++reads;
    if (read_error) { s_running = 0; return ESP_FAIL; }
    return ESP_OK;
}
static void sdio_rx_free_buffer(uint8_t *buffer) { assert(buffer == dma_buffer); }
static void eh_host_port_sem_wait_ms(void *sem, unsigned ms) { (void)sem; (void)ms; assert(false); }
static void eh_host_port_sem_post(void *sem)
{
    assert(sem == sem_double_buf_xfer_data && !locked);
    assert(double_buf.buffer[0].data_len == 7140 && double_buf.count == 1);
    ++queued;
    s_running = 0;
}
static void esp_event_post(int base, int id, void *data, unsigned len, unsigned wait)
{ (void)base; (void)id; (void)data; (void)len; (void)wait; assert(false); }

/* INSERT_BUFFER_FUNCTION */
/* INSERT_RETRY_FUNCTION */
/* INSERT_READ_TASK */

static void reset_test(unsigned failures, bool stop, bool fail_read, uint32_t initial_count)
{
    memset(&double_buf, 0, sizeof(double_buf));
    s_running = 1; locked = false; reg_buf = (uint8_t *)registers;
    stop_on_backoff = stop; read_error = fail_read; fails_remaining = failures;
    allocs = backoffs = interrupts_seen = reads = queued = clears = 0;
    expected_counter = sdio_rx_byte_count = initial_count;
}

int main(void)
{
    reset_test(3, false, false, 100);
    sdio_read_task(NULL);
    assert(allocs == 4 && backoffs == 3 && interrupts_seen == 1 && clears == 1);
    assert(reads == 1 && queued == 1 && sdio_rx_byte_count == 7240 && !locked);

    reset_test(100, true, false, 100);
    sdio_read_task(NULL);
    assert(backoffs == 3 && interrupts_seen == 1 && reads == 0 && queued == 0);
    assert(sdio_rx_byte_count == 100 && !locked);

    reset_test(0, false, true, 100);
    sdio_read_task(NULL);
    assert(reads == 1 && queued == 0 && sdio_rx_byte_count == 100 && !locked);

    reset_test(0, false, false, 0);
    sdio_read_task(NULL);
    assert(allocs == 1 && backoffs == 0 && reads == 1 && queued == 1 && !locked);
    assert(sdio_rx_byte_count == 7140);

    reset_test(2, false, false, ESP_RX_BYTE_MAX - 5);
    sdio_read_task(NULL);
    assert(backoffs == 2 && reads == 1 && queued == 1 && !locked);
    assert(sdio_rx_byte_count == 7135);
    puts("Actual SDIO buffer/retry/read task: 5 OOM, stop, I/O failure, normal, wrap cases PASS");
    return 0;
}
