"""Read co-op history and exception location from a local BLACK Windows dump."""
import argparse
import mmap
import re
import struct


def report(data):
    if data[:4] != b"MDMP":
        raise ValueError("Expected a Windows minidump")

    def unpack(fmt, offset):
        return struct.unpack_from("<" + fmt, data, offset)

    count, directory = unpack("II", 8)
    streams = {}
    for index in range(count):
        kind, size, offset = unpack("III", directory + index * 12)
        if offset + size <= len(data):
            streams[kind] = offset
    if 6 in streams:
        thread, code, address = unpack("I4xI12xQ", streams[6])
        location = hex(address)
        if 4 in streams:
            modules = streams[4]
            for index in range(unpack("I", modules)[0]):
                base, length, name = unpack("QI8xI", modules + 4 + index * 108)
                if base <= address < base + length:
                    size = unpack("I", name)[0]
                    path = data[name+4:name+4+size].decode("utf-16le", "replace")
                    location = path.replace(chr(92), "/").split("/")[-1] + f"+0x{address-base:x}"
                    break
        yield f"Exception 0x{code:08x} at {location} on thread {thread}"
    # Module data may be duplicated by indirect memory capture.
    entries = {}
    for match in re.finditer(rb"BLKTRACE1 (\d{1,10}) (\d{1,20}) ([ -~]{1,165})\n", data):
        seq, stamp, message = match.groups()
        entries[int(seq)] = (int(stamp), message.decode("ascii"))
    if not entries:
        yield "No co-op history in this dump."
        return
    end = max(t for t, _ in entries.values())
    for seq in sorted(entries)[-256:]:
        stamp, message = entries[seq]
        yield f"{(stamp-end)/1000:8.3f}s  {message}"


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dump")
    args = parser.parse_args()
    with open(args.dump, "rb") as file, mmap.mmap(file.fileno(), 0, access=mmap.ACCESS_READ) as data:
        print(*report(data), sep="\n")
