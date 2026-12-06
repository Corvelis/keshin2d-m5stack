"""Pack a rig's expression textures into a lossless, incrementally decoded atlas."""

import lzma
import struct
import zlib

from pack import EXPRESSION_ENTRY, HEADER, LAYER, MOTION_KEY, RIG_HEADER, RIG_SECTION, VARIANTS


def compact_model(source, face_bytes):
    magic, _, _, keys, _, _ = HEADER.unpack_from(source)
    start = HEADER.size + MOTION_KEY.size * keys
    decoded, compressed, count, reserved = RIG_SECTION.unpack_from(source, start)
    if magic != b'K2D8' or reserved or count != 26:
        raise ValueError('Expected a regular 26-expression K2D8 model')
    layers_start = start + RIG_SECTION.size + EXPRESSION_ENTRY.size * count
    scene = source[layers_start:layers_start + compressed]
    layer_data = zlib.decompress(scene)
    assert len(layer_data) == decoded
    layers, *_ = RIG_HEADER.unpack_from(layer_data)
    sizes = {}
    for i in range(layers):
        w, h, _, _, group, *_ = LAYER.unpack_from(layer_data, RIG_HEADER.size + i * LAYER.size)
        if group:
            assert group not in sizes or sizes[group] == 2 * w * h
            sizes[group] = 2 * w * h
    entries = [EXPRESSION_ENTRY.unpack_from(source, start + RIG_SECTION.size + i * EXPRESSION_ENTRY.size)
               for i in range(count)]
    banks = [zlib.decompress(source[start + offset:start + offset + size])
             for _, _, offset, size in entries]
    atlas = bytearray()
    records = [bytearray(4) for _ in entries]
    lookups = [{} for _ in VARIANTS]
    spans = []
    base = 0
    for group, variants in enumerate(VARIANTS, 1):
        length = sizes[group]
        spans.append((base, variants, length))
        base += variants * length

    def store(group, expression):
        start, variants, length = spans[group]
        offsets = lookups[group]
        bank, record = banks[expression], records[expression]
        ready_bytes, = struct.unpack_from('<I', record)
        for i in range(variants):
            at = start + i * length
            pixels = bank[at:at + length]
            if pixels not in offsets:
                offsets[pixels] = len(atlas)
                atlas.extend(pixels)
            offset = offsets[pixels]
            ready_bytes = max(ready_bytes, offset + length)
            record.extend(struct.pack('<I', offset))
        struct.pack_into('<I', record, 0, ready_bytes)

    # A small sequential prefix paints the first frame. The remaining
    # expressions still share texture data across the whole atlas.
    for group in range(len(spans)):
        store(group, 0)
    for group in range(len(spans)):
        for expression in range(1, count):
            store(group, expression)
    assert base == face_bytes and all(len(bank) == base for bank in banks)
    for bank, record in zip(banks, records):
        recovered = bytearray()
        cursor = 4
        ready_bytes, = struct.unpack_from('<I', record)
        for group, variants in enumerate(VARIANTS, 1):
            length = sizes[group]
            for _ in range(variants):
                offset, = struct.unpack_from('<I', record, cursor)
                assert offset + length <= ready_bytes
                recovered.extend(atlas[offset:offset + length])
                cursor += 4
        assert recovered == bank
    packed = lzma.compress(atlas, format=lzma.FORMAT_ALONE, preset=6)
    assert lzma.decompress(packed, format=lzma.FORMAT_ALONE) == atlas
    end = RIG_SECTION.size + EXPRESSION_ENTRY.size * count + len(scene)
    table = bytearray(RIG_SECTION.pack(decoded, compressed, count, 2))
    for (label, brow, _, _), record in zip(entries, records):
        table.extend(EXPRESSION_ENTRY.pack(label, brow, end, len(record)))
        end += len(record)
    payload = struct.pack('<I', len(atlas)) + packed[:5] + packed[13:]
    return source[:start] + table + scene + b''.join(records) + payload
