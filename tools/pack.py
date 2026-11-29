"""Pack the Keshin2D mesh, face parts, and numeric demo controls."""

import argparse
import json
from pathlib import Path
import struct
import zlib

import numpy as np
from PIL import Image, ImageFilter

TARGETS = ("stopwatch", "cores3")
HEADER = struct.Struct("<4sHHHHI")
MOTION_KEY = struct.Struct("<hhhhbbBBBBB")
RIG_SECTION = struct.Struct("<IIHH")
EXPRESSION_ENTRY = struct.Struct("<12sIII")
RIG_HEADER = struct.Struct("<IIhh")
LAYER = struct.Struct("<4HBBHIII")
VARIANTS = (16, 19, 19, 7, 7)


def box_fields(box: tuple[int, int, int, int]) -> tuple[int, int, int, int]:
    x0, y0, x1, y1 = box
    return x0, y0, x1 - x0, y1 - y0


def texture(path: Path, opacity: float, bounds=None, size=None) -> np.ndarray:
    with Image.open(path) as image:
        rgba = image.convert("RGBA")
        if bounds is None:
            # Match the model's smooth texture filtering at display resolution.
            rgba = rgba.convert("RGBa").filter(ImageFilter.GaussianBlur(0.58)).convert("RGBA")
        else:
            rgba = rgba.crop(bounds)
        if size is not None and size != rgba.size:
            rgba = rgba.resize(size, Image.Resampling.LANCZOS)
        r, g, b, a = np.moveaxis(np.asarray(rgba, dtype=np.uint32), -1, 0)
    alpha = np.rint(a * (32 * opacity / 255)).astype(np.uint32)
    rgb = ((r & 248) << 8) | ((g & 252) << 3) | (b >> 3)
    return np.where(alpha > 0, (alpha << 16) | rgb, 0).flatten()


def sample_mesh(points, x, y):
    # The model's grid draws an upper-left and lower-right triangle per cell.
    row, col = points.shape[1:3]
    xx, yy = np.meshgrid(np.asarray(x) * (col - 1), np.asarray(y) * (row - 1))
    i = np.minimum(xx.astype(int), col - 2)
    j = np.minimum(yy.astype(int), row - 2)
    u = (xx - i)[None, ..., None]
    v = (yy - j)[None, ..., None]
    a, b = points[:, j, i], points[:, j, i + 1]
    c, d = points[:, j + 1, i], points[:, j + 1, i + 1]
    return np.where(u + v <= 1, a + (b - a) * u + (c - a) * v,
                    d + (c - d) * (1 - u) + (b - d) * (1 - v))


def simplify_mesh(points, columns, rows):
    fine = points.reshape(25, rows, columns, 2)
    fine_x, fine_y = np.linspace(0, 1, columns), np.linspace(0, 1, rows)
    choices = sorted(((c, r) for c in range(2, columns + 1) for r in range(2, rows + 1)),
                     key=lambda shape: (shape[0] * shape[1], sum(shape)))
    for c, r in choices:
        grid = np.rint(sample_mesh(fine, np.linspace(0, 1, c), np.linspace(0, 1, r)))
        error = sample_mesh(grid, fine_x, fine_y) - fine
        if np.max(np.sum(error * error, axis=-1)) <= (16 * 0.63) ** 2:
            return grid.reshape(25, -1), c, r
    raise ValueError("Unable to simplify the rig mesh")


def rig_section(input_dir: Path, spec) -> bytes:
    layers, vertices = spec["layers"], spec["vertices"]
    selected = spec["selected"]
    bounds = spec["groupBounds"]
    if len(vertices) != 25 or len(selected) != 22 or tuple(spec["counts"]) != VARIANTS:
        raise ValueError("Unexpected rig or expression layout")
    parts = {i: texture(input_dir / f"part-{i}.png", layer["opacity"])
             for i, layer in enumerate(layers) if layer["group"] == 0}
    feature_bounds = bounds
    if spec.get("croppedFeatures", False):
        feature_bounds = [None] + [(0, 0, *box_fields(box)[2:]) for box in bounds[1:]]
    feature_scales = spec.get("featureScale", 1)
    if isinstance(feature_scales, (int, float)):
        feature_scales = [feature_scales] * len(VARIANTS)
    if len(feature_scales) != len(VARIANTS) or not all(0 < scale <= 1 for scale in feature_scales):
        raise ValueError("Each feature group needs a texture scale between zero and one")
    feature_sizes = [None] + [tuple(max(2, round(side * scale)) for side in box_fields(box)[2:])
                              for box, scale in zip(bounds[1:], feature_scales)]
    faces = [np.concatenate([texture(input_dir / f"feature-{i}-{g}-{n}.png", 1,
                                     feature_bounds[g], feature_sizes[g])
                             for g, count in enumerate(VARIANTS, 1) for n in range(count)])
             for i in range(len(selected))]
    palette = np.unique(np.concatenate([*parts.values(), *faces]))
    if len(palette) > 65536 or palette[0] != 0:
        raise ValueError("Rig texture palette exceeds 16-bit indices")

    def indexed(values):
        return np.searchsorted(palette, values).astype("<u2").tobytes()

    table = bytearray(RIG_HEADER.pack(len(layers), len(palette), *(round(p * 16) for p in spec["pivot"])))
    geometry_start = RIG_HEADER.size + len(layers) * LAYER.size
    payload = bytearray(palette.astype("<u4").tobytes())
    mesh_vertices = 0
    for i, layer in enumerate(layers):
        group = layer["group"]
        if group:
            width, height = feature_sizes[group]
            cols, rows = (5 if group == 1 else 3), 2
            texture_offset = 0
        else:
            width, height, cols, rows = (layer[key] for key in ("w", "h", "cols", "rows"))
            texture_offset = geometry_start + len(payload)
            payload.extend(indexed(parts[i]))
        points = np.asarray([pose[i] for pose in vertices])
        if points.shape != (25, 2 * cols * rows) or np.any(np.abs(points) >= 16384):
            raise ValueError(f"Invalid mesh in layer {i}")
        anchors = layer.get("anchors")
        if layer["motion"] == 5 and (not anchors or len(anchors) != cols * rows):
            raise ValueError(f"Missing anchor weights for layer {i}")
        if not group and anchors is None:
            points, cols, rows = simplify_mesh(points, cols, rows)
        mesh_vertices += cols * rows
        center = points[12]
        offsets = np.rint((points - center) / 5)
        if np.any(np.abs(offsets) > 127):
            raise ValueError(f"Mesh displacement exceeds the packed range in layer {i}")
        if not group and np.max(np.abs(offsets)) <= 1:
            # Live's shoulders stay still. Avoid repainting a whole part
            # whose authored motion is no more than one subpixel step.
            offsets.fill(0)
        points_offset = geometry_start + len(payload)
        payload.extend(center.astype("<i2").tobytes())
        payload.extend(offsets.astype("i1").tobytes())
        if anchors is not None:
            payload.extend(b"".join(struct.pack("<Bb", follow, sway) for follow, sway in anchors))
        table += LAYER.pack(width, height, cols, rows, group, layer["flags"], layer["motion"],
                            layer["show"], texture_offset, points_offset)

    rig = table + payload
    compressed = zlib.compress(rig, level=9)
    table = bytearray(RIG_SECTION.pack(len(rig), len(compressed), len(selected), 0))
    folder_end = RIG_SECTION.size + len(selected) * EXPRESSION_ENTRY.size
    payload = bytearray(compressed)
    for i, ((_, label), face) in enumerate(zip(selected, faces)):
        title = label.encode("ascii")
        if not 1 <= len(title) < 12:
            raise ValueError(f"Expression label does not fit: {label}")
        packed = zlib.compress(indexed(face), level=9)
        table += EXPRESSION_ENTRY.pack(title, spec["overBrow"][i], folder_end + len(payload), len(packed))
        payload.extend(packed)
    print(f"  rig={len(rig):,} bytes decoded, {mesh_vertices:,} vertices, "
          f"face={len(faces[0]) * 2:,} bytes per bank, palette={len(palette):,}")
    return table + payload


def motion_section(spec, labels):
    keys = bytearray()
    expressions = [name for name, _ in labels]

    def scaled(value, resolution, low, high):
        return min(high, max(low, round(value * resolution)))

    for yaw, pitch, roll, lift, gx, gy, eye_r, eye_l, voice, vowel, expression in spec["results"]:
        pitch_limit = 16 if pitch >= 0 else 23
        keys.extend(MOTION_KEY.pack(scaled(yaw, 256 / 24, -256, 256), scaled(-pitch, 256 / pitch_limit, -256, 256),
                                    round(roll * 1000), round(lift * 16),
                                    scaled(gx, 127, -127, 127), scaled(gy, 127, -127, 127),
                                    scaled(eye_r, 255, 0, 255), scaled(eye_l, 255, 0, 255),
                                    scaled(voice, 255, 0, 255), vowel, expressions.index(expression)))
    return keys


def pack(input_dir: Path, output: Path) -> None:
    spec = json.loads((input_dir / "rig.json").read_text())
    motion = json.loads((input_dir / "motion.json").read_text())
    keys = motion_section(motion, spec["selected"])
    rig = rig_section(input_dir, spec)
    header = HEADER.pack(b"K2D8", spec["width"], spec["height"], len(motion["results"]),
                         motion["frequency"], round(motion["duration"] * 1000000))
    output.write_bytes(header + keys + rig)
    print(f"{output.name}: {output.stat().st_size:,} bytes, including {len(keys):,} bytes of demo controls")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    for target in TARGETS:
        pack(args.source / target, args.output / f"{target}.bin")


if __name__ == "__main__":
    main()
