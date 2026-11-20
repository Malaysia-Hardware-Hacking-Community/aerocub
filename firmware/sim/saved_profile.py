"""Seed an existing pet for scenarios that start after onboarding."""

import struct
import sys
import zlib
from pathlib import Path

build = Path(sys.argv[1])
enclosure = ("Meadow", "Lagoon", "Glasshouse").index(sys.argv[2])
table = (build / "partition_table/partition-table.bin").read_bytes()
for magic, kind, subtype, offset, size, label, _ in struct.iter_unpack("<HBBII16sI", table):
    if magic == 0x50AA and kind == 1 and subtype == 0x40 and label.rstrip(b"\0") == b"pet_profile":
        break
else:
    raise SystemExit(f"No pet profile partition in {build}")

# pet_profile.c's V1 record, with default appearance and the requested home.
record = struct.pack("<4s17sB18x", b"CBA1", b"Cub", enclosure)
fixture = build / f"saved-{enclosure}.bin"
fixture.write_bytes(record + struct.pack("<I", zlib.crc32(record)))
print(f"{offset:#x}={fixture}")
