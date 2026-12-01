"""Pack the acting face and hand textures for each display."""

import argparse
import json
from pathlib import Path
import struct
import zlib

import numpy as np
from PIL import Image

from pack import TARGETS, texture

CHARACTERS = ("chiwa", "airogu")
EXPRESSIONS = ("cry", "astonished", "clench", "shout", "huff")
FACE_PARTS = ("mouth", "eye_right", "eye_left", "brow_right", "brow_left")
HAND_LAYERS = ("sleeve_back", "palm", "cuff", "prop_cover")
FACE_FLAGS = struct.Struct("<4B")
FACE_PART = struct.Struct("<HHhhHHI")
HAND_PLACEMENT = struct.Struct("<HHhh")
HAND_LAYER = struct.Struct("<HHhhI")
FACE_SLOTS = len(FACE_PARTS) + 1
DECODE_LIMIT = 384 * 1024
ASSETS = Path(__file__).resolve().parents[1] / "assets" / "stage"


def indexed_textures(image, parts):
    boxes = dict.fromkeys(tuple(part["source"]) for part in parts)
    with Image.open(image) as atlas:
        atlas_width, atlas_height = atlas.size
    for x0, y0, x1, y1 in boxes:
        if not (0 <= x0 < x1 <= atlas_width and 0 <= y0 < y1 <= atlas_height):
            raise ValueError(f"Invalid texture bounds in {image.name}")
    pixels = {box: texture(image, 1, box) for box in boxes}
    palette = np.unique(np.concatenate([np.zeros(1, dtype=np.uint32), *pixels.values()]))
    if len(palette) > 65535:
        raise ValueError("Too many colors for a 16-bit texture index")
    indices = {
        box: np.searchsorted(palette, values).astype("<u2").tobytes()
        for box, values in pixels.items()
    }
    return palette, indices


def compress_pack(magic, header, data):
    raw = header + data
    if len(raw) > DECODE_LIMIT:
        raise ValueError(f"{magic.decode('ascii')} exceeds the firmware decode budget")
    return struct.pack("<4sI", magic, len(raw)) + zlib.compress(raw, 9)


def pack_faces(image, faces):
    rows = [faces[character].get(expression, {})
            for character in CHARACTERS for expression in EXPRESSIONS]
    palette, indices = indexed_textures(
        image, (part for row in rows for part in row.get("parts", {}).values()))
    header = bytearray(struct.pack("<HH", len(palette), len(rows)))
    table_bytes = len(header) + len(rows) * (FACE_FLAGS.size + FACE_SLOTS * FACE_PART.size)
    data = bytearray(palette.astype("<u4").tobytes())
    offsets = {}
    for row in rows:
        header.extend(FACE_FLAGS.pack(row.get("brow_opacity", 0),
                                      row.get("mouth_outside_face", False),
                                      row.get("painted_tears", False), 0))
        parts = row.get("parts", {})
        if parts and not all(name in parts for name in FACE_PARTS[:3]):
            raise ValueError("An acting face needs a mouth and both eyes")
        for name in FACE_PARTS:
            if name not in parts:
                header.extend(bytes(FACE_PART.size))
                continue
            part = parts[name]
            box = tuple(part["source"])
            x0, y0, x1, y1 = box
            pixels = indices[box]
            if pixels not in offsets:
                offsets[pixels] = table_bytes + len(data)
                data.extend(pixels)
            header.extend(FACE_PART.pack(x1 - x0, y1 - y0, *part["placement"], offsets[pixels]))
        header.extend(bytes(FACE_PART.size))  # Reserved slot in the face record.
    return compress_pack(b"K2F2", header, data)


def pack_hands(image, hands):
    rows = [hands[character] for character in CHARACTERS]
    palette, indices = indexed_textures(
        image, (layer for row in rows for layer in row["layers"].values()))
    header = bytearray(struct.pack("<HH", len(palette), len(rows)))
    table_bytes = len(header) + len(rows) * (HAND_PLACEMENT.size + len(HAND_LAYERS) * HAND_LAYER.size)
    data = bytearray(palette.astype("<u4").tobytes())
    for row in rows:
        header.extend(HAND_PLACEMENT.pack(*row["elbow"], *row["wrist"]))
        layers = row["layers"]
        for name in HAND_LAYERS:
            if name not in layers:
                header.extend(bytes(HAND_LAYER.size))
                continue
            layer = layers[name]
            box = tuple(layer["source"])
            x0, y0, x1, y1 = box
            header.extend(HAND_LAYER.pack(x1 - x0, y1 - y0, *layer["offset"], table_bytes + len(data)))
            data.extend(indices[box])
    return compress_pack(b"K2W1", header, data)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=ASSETS)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    for target in TARGETS:
        source = ASSETS / "source" / target
        metadata = json.loads(source.with_suffix(".json").read_text(encoding="utf-8"))
        image = source.with_suffix(".png")
        (args.output / f"stage-{target}.bin").write_bytes(pack_faces(image, metadata["faces"]))
        (args.output / f"wave-{target}.bin").write_bytes(pack_hands(image, metadata["hands"]))


if __name__ == "__main__":
    main()
