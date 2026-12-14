"""Exercise the installed CLI contract (including slim-package empty layout) using synthetic files."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


cli = sys.argv[1]
with tempfile.TemporaryDirectory(prefix='demo test ') as tmp:
    root = Path(tmp)
    system = root / 'system'
    system.mkdir()
    (system / 'README.payload.txt').write_text('Slim package without bundled game files.\n')
    env = {k: v for k, v in os.environ.items() if not k.startswith('ADDICTION_')}
    env.update(XDG_DATA_HOME=tmp, ADDICTION_SYSTEM_PAYLOAD_ROOT=str(system))

    def invoke(*args, rc=0, **overrides):
        result = subprocess.run([cli, *args], env=env | overrides, text=True, capture_output=True)
        assert result.returncode == rc, (args, result)
        return json.loads(result.stdout) if '--json' in args else (result.stdout + result.stderr)

    # 1. Fresh slim .deb layout (no user payload, only README.payload.txt in /usr/lib)
    empty_json = invoke('--check', '--json', rc=1)
    assert not empty_json['ok']
    assert '--import-dir' in empty_json['payload']['error']
    assert '--import-archives' in empty_json['payload']['error']
    empty_txt = invoke('--check', rc=1)
    assert '--import-dir' in empty_txt and '--import-archives' in empty_txt
    dry_empty = invoke('--dry-run', rc=1)
    assert '--import-dir' in dry_empty

    if len(sys.argv) == 3 and sys.argv[2] == '--slim-only':
        sys.exit(0)
    (system / 'README.payload.txt').unlink()

    # 2. Unrecognized synthetic EXE without ADDICTION_EXPECT_EXE_SHA256 must fail --check and --dry-run
    main = Path('Addiction_Demo.exe')
    exe = Path('Addiction_Demo/Binaries/Win64/Addiction_Demo-Win64-Shipping.exe')
    pak = Path('Addiction_Demo/Content/Paks/Addiction_Demo-WindowsNoEditor.pak')
    for f in [main, exe, pak]:
        (system / f).parent.mkdir(parents=True, exist_ok=True)
        (system / f).write_bytes(f.name.encode())

    untrusted = invoke('--check', '--json', rc=1)
    assert not untrusted['ok']
    assert 'Unrecognized Shipping EXE' in untrusted['exe']['message']
    assert 'Unrecognized Shipping EXE' in invoke('--dry-run', rc=1)

    # 3. Opt in to synthetic EXE hash via ADDICTION_EXPECT_EXE_SHA256
    exe_sha = hashlib.sha256(exe.name.encode()).hexdigest()
    env['ADDICTION_EXPECT_EXE_SHA256'] = exe_sha
    assert invoke('--check', '--json')['payload']['source'] == 'system'

    if len(sys.argv) == 3:
        def compress(name, *files):
            archive = root / f'{name}.7z'
            subprocess.run([sys.argv[2], 'a', archive, *files], check=True, cwd=system,
                           stdout=subprocess.DEVNULL)
            return archive

        runtime = compress('runtime', main, exe)
        assets = compress('assets', pak)
        result = invoke('--import-archives', runtime, assets, '--json')
        (system / main).write_bytes(b'changed')
        bad = root / 'broken.7z'
        bad.write_bytes(b'invalid')
        assert not invoke('--import-archives', compress('update', main, exe), bad,
                          '--json', rc=1)['ok']
    else:
        (system / 'ignored').symlink_to(system / main)
        result = invoke('--import-dir', system, '--json')
        (system / main).write_bytes(b'changed')
        assert not invoke('--import-dir', system, '--json', ADDICTION_STRICT_EXE='1', rc=1)['ok']

    dest = Path(result['destination_root'])
    assert result['files_imported'] == 3
    assert not (dest / 'ignored').is_symlink()
    assert (dest / main).read_bytes() == main.name.encode()
    report = invoke('--check', '--json', '--verify-pak')
    assert report['payload']['source'] == 'user'
    assert report['exe']['sha256'] == exe_sha
    assert report['pak']['sha256'] == hashlib.sha256(pak.name.encode()).hexdigest()
    assert not invoke('--check', '--json', ADDICTION_EXPECT_PAK_SHA256='mismatch', rc=1)['ok']
    assert invoke('--check', '--json', ADDICTION_DEMO_ROOT=str(system))['payload']['source'] == 'env_override'
    invoke('--dry-run', ADDICTION_STRICT_EXE='1', rc=1)
    invoke('--dry-run', ADDICTION_STRICT_PAK='1', rc=1)
    invoke('--import-dir', system, ADDICTION_STRICT_PAK='1', rc=1)
    assert (dest / main).read_bytes() == main.name.encode()
    invoke('--dry-run', '--gamescope-hdr', ADDICTION_GAMESCOPE_BIN=str(root / 'missing'), rc=1)
    wrapper = root / 'gamescope'
    wrapper.write_text('#!/bin/sh\nprintf "%s %s %s" "$DXVK_HDR" "$ENABLE_HDR_WSI" "$*"\n')
    wrapper.chmod(0o755)
    output = invoke('--gamescope-hdr', '--runner', '/bin/true', '--res', '2560x1440',
                    ADDICTION_GAMESCOPE_BIN=str(wrapper))
    assert output.startswith('1 1 --hdr-enabled -f -W 2560 -H 1440 -- /bin/true ')
    assert 'SavedHDRProfile' in output
