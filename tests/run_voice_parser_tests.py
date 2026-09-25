"""Host-side boundary tests; does not build/flash firmware or call a cloud API."""
from pathlib import Path
import shutil
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
compiler = shutil.which('gcc') or shutil.which('clang')
if not compiler:
    raise SystemExit('Install a host C compiler (gcc or clang) to run these tests.')
with tempfile.TemporaryDirectory(prefix='labguardian_voice_') as directory:
    output = Path(directory) / 'voice_parser_tests.exe'
    subprocess.run([compiler, '-std=c11', '-Wall', '-Wextra', '-Werror',
        '-I' + str(root/'components/voice_transport/include'),
        '-I' + str(root/'components/voice_session/include'),
        str(root/'tests/test_voice_parsers.c'),
        str(root/'components/voice_transport/voice_sse.c'),
        str(root/'components/voice_session/voice_sentence.c'),
        '-o', str(output)], check=True)
    subprocess.run([str(output)], check=True)
