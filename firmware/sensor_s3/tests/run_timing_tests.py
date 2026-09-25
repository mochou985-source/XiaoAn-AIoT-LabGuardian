"""Check SGP30 minimum waits using the production helper, without hardware."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
compiler = os.environ.get('CC') or shutil.which('gcc')
if not compiler and Path('D:/mingw64/bin/gcc.exe').exists():
    compiler = 'D:/mingw64/bin/gcc.exe'
if not compiler:
    raise SystemExit('Set CC to a host C compiler.')
with tempfile.TemporaryDirectory(prefix='s3-timing-') as temp:
    exe = Path(temp) / ('test.exe' if os.name == 'nt' else 'test')
    subprocess.run([compiler, '-std=c11', '-Wall', '-Wextra', '-Werror',
                    '-I'+str(root/'main'), str(root/'tests/test_sensor_timing.c'),
                    '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
