#!/usr/bin/env python3
"""Check an Image data product file of RpiCameraManager and write its JPEG next to it.

    python3 extract_jpeg.py <file.fdp> [...]

Assumes the default F Prime type configuration: FwPacketDescriptorType U16,
FwDpIdType and FwDpPriorityType U32, FwSizeStoreType U64, time base U16 and
context U8, 32 bytes of user data, CRC-32 hashes, and a deployment that
gives the component its dictionary ids (record ids relative to the container).
"""

import struct
import sys
import zlib

# descriptor, id, priority, time (base, context, s, us), processing types, user data, state, data size
HEADER = struct.Struct(">HIIHBIIB32sBQ")
HASH = struct.Struct(">I")
RECORD_ID = struct.Struct(">I")
IMAGE_INFO = struct.Struct(">IIBIf")  # width, height, quality, exposureTime, analogGain
COUNT = struct.Struct(">Q")
PACKET_DESCRIPTOR_DP = 5  # ComCfg.Apid.FW_PACKET_DP


def extract(path):
    with open(path, "rb") as file:
        packet = file.read()
    descriptor, container_id, _, _, _, seconds, microseconds, _, _, _, data_size = HEADER.unpack_from(packet)
    assert descriptor == PACKET_DESCRIPTOR_DP, f"packet descriptor {descriptor}"
    (header_hash,) = HASH.unpack_from(packet, HEADER.size)
    assert header_hash == zlib.crc32(packet[: HEADER.size]), "header hash"
    data_offset = HEADER.size + HASH.size
    data = packet[data_offset : data_offset + data_size]
    assert len(data) == data_size and len(packet) == data_offset + data_size + HASH.size, "file size"
    (data_hash,) = HASH.unpack_from(packet, data_offset + data_size)
    assert data_hash == zlib.crc32(data), "data hash"

    (info_id,) = RECORD_ID.unpack_from(data)
    width, height, quality, exposure, gain = IMAGE_INFO.unpack_from(data, RECORD_ID.size)
    offset = RECORD_ID.size + IMAGE_INFO.size
    (jpeg_id,) = RECORD_ID.unpack_from(data, offset)
    (count,) = COUNT.unpack_from(data, offset + RECORD_ID.size)
    jpeg = data[offset + RECORD_ID.size + COUNT.size :]
    assert jpeg_id == info_id + 1, f"record ids {info_id}, {jpeg_id}"
    assert count == len(jpeg), f"JpegRecord holds {count} bytes, {len(jpeg)} follow"
    assert jpeg[:2] == b"\xff\xd8" and jpeg[-2:] == b"\xff\xd9", "not a JPEG"
    output = path + ".jpg"
    with open(output, "wb") as file:
        file.write(jpeg)
    print(
        f"{output}: container {container_id:#x} time {seconds}.{microseconds:06d} "
        f"{width}x{height} quality {quality} exposure {exposure} us gain {gain:g} JPEG {count} bytes"
    )


if __name__ == "__main__":
    for name in sys.argv[1:]:
        extract(name)
