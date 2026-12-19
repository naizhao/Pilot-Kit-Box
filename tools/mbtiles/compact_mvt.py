"""Reorder disconnected LineString components within a feature to improve gzip locality."""
import gzip


def varint(data, pos):
    number = 0
    for shift in range(0, 70, 7):
        byte = data[pos]
        pos += 1
        number |= (byte & 127) << shift
        if byte < 128:
            return number, pos
    raise ValueError("Invalid protobuf varint")


def encode(value):
    result = bytearray()
    while value >= 128:
        result.append((value & 127) | 128)
        value >>= 7
    result.append(value)
    return result


def packed(field, value):
    return encode(8 * field + 2) + encode(len(value)) + value


def fields(data):
    pos = 0
    while pos < len(data):
        start = pos
        key, pos = varint(data, pos)
        wire = key & 7
        if wire == 0:
            value, pos = varint(data, pos)
        elif wire in (1, 2, 5):
            if wire == 2:
                length, pos = varint(data, pos)
            else:
                length = 8 if wire == 1 else 4
            value = data[pos:pos + length]
            pos += length
            if len(value) != length:
                raise ValueError("Truncated MVT field")
        else:
            raise ValueError("Unsupported MVT wire type")
        yield key >> 3, value, data[start:pos]


def decode_lines(geometry):
    x = y = pos = 0
    lines = []
    while pos < len(geometry):
        command, pos = varint(geometry, pos)
        count, opcode = divmod(command, 8)
        if opcode == 1 and count == 1:
            lines.append([])
        elif opcode != 2 or not lines or not count:
            raise ValueError("Invalid LineString geometry")
        for _ in range(count):
            dx, pos = varint(geometry, pos)
            dy, pos = varint(geometry, pos)
            x += (dx >> 1) ^ -(dx & 1)
            y += (dy >> 1) ^ -(dy & 1)
            lines[-1].append((x, y))
    if any(len(line) < 2 for line in lines):
        raise ValueError("Short LineString component")
    return lines


def reorder_lines(geometry):
    lines = decode_lines(geometry)
    if len(lines) < 2:
        return geometry
    lines.sort(key=lambda line: (line[0][0] // 16, line[0][1] // 16, line[0]))
    new = bytearray()
    x = y = 0
    for line in lines:
        for index, (nx, ny) in enumerate(line):
            if index == 0:
                new.append(9)
            elif index == 1:
                new.extend(encode((len(line) - 1) * 8 + 2))
            dx, dy = nx - x, ny - y
            new.extend(encode((dx << 1) ^ -(dx < 0)))
            new.extend(encode((dy << 1) ^ -(dy < 0)))
            x, y = nx, ny
    if decode_lines(new) != lines:
        raise ValueError("Line coordinates changed during repacking")
    return new


def compact_tile(blob):
    output = bytearray()
    for tag, layer, original in fields(gzip.decompress(blob)):
        if tag != 3 or not any(k == 1 and val == b"transportation" for k, val, _ in fields(layer)):
            output.extend(original)
            continue
        new = bytearray()
        for key, feature, raw in fields(layer):
            if key == 2 and any(k == 3 and val == 2 for k, val, _ in fields(feature)):
                feature = b"".join(packed(k, reorder_lines(val)) if k == 4 else chunk
                                   for k, val, chunk in fields(feature))
                raw = packed(key, feature)
            new.extend(raw)
        output.extend(packed(tag, new))
    return gzip.compress(output, compresslevel=9, mtime=0)
