"""Compile/test the production pure-C serializer and command parser; no serial IO."""
from pathlib import Path
import json
import os
import shutil
import subprocess
import tempfile

root=Path(__file__).resolve().parents[1]
compiler=os.environ.get('CC') or shutil.which('gcc')
if not compiler and Path('D:/mingw64/bin/gcc.exe').exists():
    compiler='D:/mingw64/bin/gcc.exe'
if not compiler:
    raise SystemExit('Set CC to a host C compiler (this test does not target hardware).')
with tempfile.TemporaryDirectory(prefix='s3-protocol-') as temp:
    exe=Path(temp)/('test.exe' if os.name=='nt' else 'test')
    subprocess.run([compiler,'-std=c11','-Wall','-Wextra','-Werror',
                    '-I'+str(root/'main'),str(root/'main/sensor_protocol.c'),
                    str(root/'tests/test_sensor_protocol.c'),'-o',str(exe)],check=True)
    raw=subprocess.check_output([str(exe)])
    frames=[json.loads(line) for line in raw.splitlines() if line]
    assert len(frames)==3
    assert frames[0]['s3_seq']==4294967295 and isinstance(frames[0]['s3_seq'],int)
    assert frames[0]['s3_uptime_ms']==4294967295 and frames[0]['temp']==23.5
    assert frames[1]['s3_warmup_pct']==0 and 'temp' in frames[1] and 'co2' not in frames[1]
    assert set(frames[2])=={'s3_seq','s3_uptime_ms','s3_quality_flags','s3_warmup_pct'}
    print('PASS: max uint32, flat numeric JSON, CRLF, partial/meta-only frames, bounds, strict PING/BUZ/DOOR/FAN parsing')
