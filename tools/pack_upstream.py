"""Prepare M5Stack model bundles from K2D8 model and gesture exports."""

import argparse
from pathlib import Path
import struct
import zlib

import numpy as np
from PIL import Image

from compact_models import compact_model
from pack import EXPRESSION_ENTRY, HEADER, LAYER, MOTION_KEY, RIG_HEADER, RIG_SECTION, VARIANTS


MODELS = ('chiwa', 'chiwa_chibi', 'airogu', 'airogu_chibi', 'kurage', 'kurage_chibi')
BUNDLE_HEADER = struct.Struct('<4sI')
MODEL_ENTRY = struct.Struct('<7I')


def resize_texture(pixels, width, height, scale):
    if scale == 1:
        return pixels
    channels = ((pixels >> 11 & 31) * 255 // 31, (pixels >> 5 & 63) * 255 // 63,
                (pixels & 31) * 255 // 31, (pixels >> 16) * 255 // 32)
    rgba = np.stack(channels, axis=-1).astype(np.uint8).reshape(height, width, 4)
    size = (max(2, round(width * scale)), max(2, round(height * scale)))
    image = Image.fromarray(rgba).resize(size, Image.Resampling.LANCZOS)
    r, g, b, a = np.moveaxis(np.asarray(image, dtype=np.uint32), -1, 0)
    alpha = (a * 32 + 127) // 255
    color = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
    return np.where(alpha, (alpha << 16) | color, 0).ravel()


def prepare_model(data, scale):
    magic, width, height, keys, _, _ = HEADER.unpack_from(data)
    if magic != b'K2D8' or (width, height) != (320, 336):
        raise ValueError('Expected a 320 × 336 K2D8 export')
    start = HEADER.size + keys * MOTION_KEY.size
    expected, compressed, count, reserved = RIG_SECTION.unpack_from(data, start)
    entries = [EXPRESSION_ENTRY.unpack_from(data, start + RIG_SECTION.size + i * EXPRESSION_ENTRY.size)
               for i in range(count)]
    scene_start = start + RIG_SECTION.size + count * EXPRESSION_ENTRY.size
    scene = zlib.decompress(data[scene_start:scene_start + compressed])
    layers, colors, pivot_x, pivot_y = RIG_HEADER.unpack_from(scene)
    if len(scene) != expected or count != 26 or reserved:
        raise ValueError('Unexpected rig layout')
    rows = [LAYER.unpack_from(scene, RIG_HEADER.size + i * LAYER.size) for i in range(layers)]
    group_sizes = {group: (w, h) for w, h, _, _, group, *_ in rows if group}
    groups = [group_sizes[i] for i in range(1, len(VARIANTS) + 1)]
    if scale == 1:
        return data, 2 * sum(w * h * variants for (w, h), variants in zip(groups, VARIANTS))

    palette = np.frombuffer(scene, '<u4', colors, RIG_HEADER.size + layers * LAYER.size)
    textures = {}
    for i, (w, h, _, _, group, _, _, _, texture, _) in enumerate(rows):
        if not group:
            indices = np.frombuffer(scene, '<u2', w * h, texture)
            textures[i] = resize_texture(palette[indices], w, h, scale)

    banks = []
    for _, _, offset, length in entries:
        old_bank = np.frombuffer(zlib.decompress(data[start + offset:start + offset + length]), '<u2')
        frames = []
        pos = 0
        for (w, h), variants in zip(groups, VARIANTS):
            end = pos + w * h * variants
            for indices in old_bank[pos:end].reshape(variants, w * h):
                frames.append(resize_texture(palette[indices], w, h, scale))
            pos = end
        if pos != len(old_bank):
            raise ValueError('Unexpected face bank size')
        banks.append(np.concatenate(frames))

    new_palette = np.unique(np.concatenate([np.zeros(1, np.uint32), *textures.values(), *banks]))
    if len(new_palette) > 65536:
        raise ValueError('Converted texture palette exceeds the rig format')

    def indexed(pixels):
        return np.searchsorted(new_palette, pixels).astype('<u2').tobytes()

    table = bytearray(RIG_HEADER.pack(layers, len(new_palette), pivot_x, pivot_y))
    payload = bytearray(new_palette.astype('<u4').tobytes())
    base = RIG_HEADER.size + layers * LAYER.size
    for i, (w, h, columns, r, group, flags, motion, visible, _, points) in enumerate(rows):
        texture = 0
        if not group:
            texture = base + len(payload)
            payload.extend(indexed(textures[i]))
        points_new = base + len(payload)
        stride = 2 * columns * r
        points_end = points + stride * (27 + (motion == 5))
        payload.extend(scene[points:points_end])
        table.extend(LAYER.pack(max(2, round(w * scale)), max(2, round(h * scale)), columns, r,
                                group, flags, motion, visible, texture, points_new))

    raw_scene = table + payload
    packed_scene = zlib.compress(raw_scene, 9)
    table = bytearray(RIG_SECTION.pack(len(raw_scene), len(packed_scene), count, reserved))
    payload = bytearray(packed_scene)
    offsets = RIG_SECTION.size + count * EXPRESSION_ENTRY.size
    for (label, brow, _, _), bank in zip(entries, banks):
        encoded = zlib.compress(indexed(bank), 9)
        table.extend(EXPRESSION_ENTRY.pack(label, brow, offsets + len(payload), len(encoded)))
        payload.extend(encoded)
    return data[:start] + table + payload, banks[0].size * 2


def pack_models(source, destination, scale):
    index = bytearray(BUNDLE_HEADER.pack(b'K2M1', len(MODELS)))
    base = len(index) + len(MODELS) * MODEL_ENTRY.size
    payload = bytearray()
    for name in MODELS:
        model, face_bytes = prepare_model((source / f'{name}.k2d').read_bytes(), scale)
        model = compact_model(model, face_bytes)
        hands = (source / f'{name}.hands').read_bytes()
        face_file = source / f'{name}.faces'
        faces = face_file.read_bytes() if face_file.exists() else b''
        record = [face_bytes]
        for blob in (model, hands, faces):
            record.extend((len(payload) + base, len(blob)))
            payload.extend(blob)
        index.extend(MODEL_ENTRY.pack(*record))
        print(f'{destination.stem:9} {name:13} model={len(model):,} bytes, face bank={face_bytes:,} bytes')
    destination.write_bytes(index + payload)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path, help='Directory with the K2D8, .hands and .faces exports')
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    for name, scale in (('stopwatch', 1), ('cores3', 208 / 336)):
        pack_models(args.source, args.output / f'{name}.bin', scale)


if __name__ == '__main__':
    main()
