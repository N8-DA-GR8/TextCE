#!/usr/bin/env python3
"""Usage: mkfw.py rtl8761bu_fw.bin rtl8761bu_config.bin [rom_version]  -> rtlfw.bin"""
import struct, sys
fw = open(sys.argv[1], 'rb').read()
cfg = open(sys.argv[2], 'rb').read()
rom = int(sys.argv[3]) if len(sys.argv) > 3 else 1
assert fw[:8] == b'Realtech', 'unexpected firmware format'
ver, n = struct.unpack_from('<IH', fw, 8)
ids = struct.unpack_from(f'<{n}H', fw, 14)
lens = struct.unpack_from(f'<{n}H', fw, 14 + 2 * n)
offs = struct.unpack_from(f'<{n}I', fw, 14 + 4 * n)
i = ids.index(rom + 1)
patch = fw[offs[i]:offs[i] + lens[i] - 4] + struct.pack('<I', ver) + cfg
open('rtlfw.bin', 'wb').write(bytes([rom]) + patch)
print(len(patch) + 1, 'bytes written to rtlfw.bin')
