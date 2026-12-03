"""Independent encoder for owned synthetic storage files, not production code."""
import binascii
import struct


def checksum(data: bytes) -> int:
    return binascii.crc32(data) & 0xFFFFFFFF


def header() -> bytes:
    prefix = b"P100DB01" + struct.pack("<IIQI", 1, 32, 0, 0)
    return prefix + struct.pack("<I", checksum(prefix))


def record(key: str, value: bytes = b"", *, sequence: int = 1, operation: int = 1,
           flags: int = 0, reserved: int = 0) -> bytes:
    encoded_key = key.encode("ascii")
    prefix = struct.pack("<IBBHIIQ", 28 + len(encoded_key) + len(value), operation,
                         flags, len(encoded_key), len(value), reserved, sequence)
    content = prefix + encoded_key + value
    return content + struct.pack("<I", checksum(content))


def rechecksum_record(data: bytes) -> bytes:
    return data[:-4] + struct.pack("<I", checksum(data[:-4]))


def rechecksum_header(data: bytes) -> bytes:
    return data[:28] + struct.pack("<I", checksum(data[:28]))
