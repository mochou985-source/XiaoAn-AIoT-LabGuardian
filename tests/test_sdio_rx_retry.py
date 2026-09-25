"""Check the local ESP-Hosted OOM fix and test the actual extracted C receive loop.

Run with a native GCC-compatible compiler (not the ESP cross compiler).
This script never edits the managed component or applies patches.
"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

RELATIVE_DRIVER = Path('managed_components/espressif__esp_hosted/host/mcu/eh_host_mcu_transport/src/eh_host_bus_sdio.c')


def extract(body, start, end):
    at = body.index(start)
    return body[at:body.index(end, at)]


def check_patch(body):
    try:
        buffer = extract(body, 'static uint8_t * sdio_rx_get_buffer(', 'static void sdio_rx_free_buffer(')
        retry = extract(body, 'static uint8_t *sdio_rx_get_buffer_wait(', 'static esp_err_t sdio_rx_push_data_to_queue(')
        task = extract(body, 'static void sdio_read_task(void *pvParameters)\n{', 'static void sdio_process_rx_task(')
    except ValueError as error:
        raise SystemExit('SDIO OOM patch missing or upstream layout changed; review tools/patches/README_SDIO_RX_OOM.md') from error
    compact_retry = ''.join(retry.split())
    assert 'SDIO_DRV_UNLOCK();eh_host_port_task_delay_ms(20);SDIO_DRV_LOCK();' in compact_retry, 'Retry must release lock during backoff'
    assert 'while(s_running&&!buf)' in compact_retry and 'if(s_running)' in compact_retry, 'Retry must stop promptly'
    assert 'sdio_rx_get_buffer_wait(len_from_slave)' in task, 'Read task must use the retry helper'
    assert 'eh_host_port_sdio_wait_slave_intr' not in retry, 'OOM retry must not need another interrupt'
    assert task.index('if (unlikely(ret))') < task.index('sdio_rx_byte_count += len_from_slave;'), 'Failed reads must not advance byte count'
    return buffer, retry, task


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--project', type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument('--cc', default=os.environ.get('CC', 'gcc'), help='Native GCC-compatible compiler')
    parser.add_argument('--check-only', action='store_true', help='Detect patch presence without compiling the regression harness')
    args = parser.parse_args()
    body = (args.project / RELATIVE_DRIVER).read_text(encoding='utf-8-sig')
    functions = check_patch(body)
    print('ESP-Hosted SDIO OOM patch detected', flush=True)
    if args.check_only:
        return
    compiler = shutil.which(args.cc)
    if not compiler:
        raise SystemExit('Native compiler not found; pass --cc /path/to/gcc or use --check-only')
    template = (args.project / 'tests/fixtures/sdio_rx_retry.c').read_text(encoding='utf-8')
    for marker, actual in zip(('BUFFER_FUNCTION', 'RETRY_FUNCTION', 'READ_TASK'), functions):
        token = '/* INSERT_' + marker + ' */'
        assert template.count(token) == 1
        template = template.replace(token, actual)
    with tempfile.TemporaryDirectory(prefix='sdio_rx_retry_') as temp:
        source = Path(temp) / 'test.c'
        executable = Path(temp) / ('test.exe' if os.name == 'nt' else 'test')
        source.write_text(template, encoding='utf-8')
        subprocess.run([compiler, '-std=c11', '-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter',
                        str(source), '-o', str(executable)], check=True)
        subprocess.run([str(executable)], check=True)


if __name__ == '__main__':
    main()
