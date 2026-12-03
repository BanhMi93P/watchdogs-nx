#!/usr/bin/env python3
"""Generate and verify a BDKI (.idx) sidecar index for a BDKC deko3d_shaders.bin cache."""
import argparse
import os
import struct
import sys

TAG = b'uam110-sw8-bnx4\0'
HEAD_FMT = '<4sI16sQQQQQQII'
REC_FMT = '<QQ'
AT_MASK = 0xFFFFFFFFFF


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument('cache', help='Path to deko3d_shaders.bin')
    args = ap.parse_args()

    cache_path = os.path.abspath(args.cache)
    with open(cache_path, 'rb') as f:
        data = f.read()

    if len(data) < 24 or data[:4] != b'BDKC':
        sys.exit(f'make_dksh_idx: invalid BDKC header in {cache_path}')
    version = struct.unpack_from('<I', data, 4)[0]
    if version != 1:
        sys.exit(f'make_dksh_idx: expected BDKC v1, got v{version}')
    if data[8:24] != TAG:
        sys.exit(f'make_dksh_idx: unexpected tag {data[8:24]!r}')

    records = []
    at = 24
    length = len(data)
    while at + 16 <= length:
        key, size = struct.unpack_from('<QI', data, at)
        magic = data[at + 12:at + 16]
        if size > (16 << 20) or at + 12 + size > length or magic != b'DKSH':
            break
        records.append((key, at + 12, size))
        at += 12 + size

    if not records:
        sys.exit(f'make_dksh_idx: zero DKSH records found in {cache_path}')

    first_key, first_at, first_size = records[0]
    last_key, last_at, last_size = records[-1]
    end_off = last_at + last_size
    if end_off != at:
        sys.exit('make_dksh_idx: internal offset mismatch')

    head = struct.pack(
        HEAD_FMT,
        b'BDKI',
        1,
        TAG,
        end_off,
        len(records),
        first_key,
        last_key,
        first_at,
        last_at,
        first_size,
        last_size,
    )
    assert len(head) == 80

    idx_path = cache_path + '.idx'
    tmp_path = idx_path + '.tmp'
    with open(tmp_path, 'wb') as f:
        f.write(head)
        buf = bytearray()
        for key, dksh_at, size in records:
            buf += struct.pack(REC_FMT, key, (dksh_at & AT_MASK) | (size << 40))
        f.write(buf)
    os.replace(tmp_path, idx_path)

    # Self-verify matching banjo_renut_deko3d.cpp ReadCacheIndex
    with open(idx_path, 'rb') as f:
        idx_data = f.read()
    parsed = struct.unpack_from(HEAD_FMT, idx_data, 0)
    assert parsed[0] == b'BDKI' and parsed[1] == 1 and parsed[2] == TAG
    assert parsed[3] <= length and parsed[4] == len(records)
    assert parsed[8] + parsed[10] == parsed[3]
    assert len(idx_data) == 80 + 16 * len(records)
    k0, sz0 = struct.unpack_from('<QI', data, parsed[7] - 12)
    m0 = data[parsed[7]:parsed[7] + 4]
    k1, sz1 = struct.unpack_from('<QI', data, parsed[8] - 12)
    m1 = data[parsed[8]:parsed[8] + 4]
    assert (k0, sz0, m0) == (parsed[5], parsed[9], b'DKSH')
    assert (k1, sz1, m1) == (parsed[6], parsed[10], b'DKSH')

    print(f'make_dksh_idx: {len(records)} records, end={end_off} -> {idx_path} ({os.path.getsize(idx_path) >> 10} KB, verified)')
    return 0


if __name__ == '__main__':
    sys.exit(main())
