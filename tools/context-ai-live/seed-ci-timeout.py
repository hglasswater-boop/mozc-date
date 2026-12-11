"""Seed only the timing field on a fresh GitHub-hosted Windows CI profile."""
import os
from pathlib import Path
import re


def encode_varint(value: int) -> bytes:
    data = bytearray()
    while value >= 128:
        data.append((value & 127) | 128)
        value >>= 7
    data.append(value)
    return bytes(data)


def main() -> None:
    if (
        os.name != 'nt'
        or os.environ.get('GITHUB_ACTIONS') != 'true'
        or os.environ.get('RUNNER_ENVIRONMENT') != 'github-hosted'
        or os.environ.get('GITHUB_REPOSITORY') != 'hglasswater-boop/mozc-date'
        or os.environ.get('GITHUB_REF') != 'refs/heads/verify/notepad-v1.0.8.0'
    ):
        raise SystemExit('Only permitted on this isolated Windows CI branch')
    src = Path('src/protocol/config.proto').read_text(encoding='utf-8')
    match = re.search(
        r'optional int32 mozc_date_context_model_timeout_ms = (\d+)'
        r' \[default = (\d+)\];',
        src,
    )
    if not match or tuple(map(int, match.groups())) != (412, 150):
        raise SystemExit('Unexpected configuration wire ID or default')
    path = Path(os.environ['LOCALAPPDATA']) / 'Mozc' / 'config1.db'
    path.parent.mkdir(parents=True, exist_ok=True)
    if path.is_symlink() or (path.exists() and path.stat().st_size != 0):
        raise SystemExit('Expected untouched config on disposable CI account')
    value = encode_varint(412 << 3) + encode_varint(1000)
    if value != bytes.fromhex('e019e807'):
        raise SystemExit('Unexpected configuration wire bytes')
    path.write_bytes(value)
    if path.read_bytes() != value:
        raise SystemExit('Could not verify the test configuration on disk')
    print('Product default = 150 ms; disposable test profile = 1000 ms only.')


if __name__ == '__main__':
    main()
