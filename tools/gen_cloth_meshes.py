#!/usr/bin/env python3
"""Generates the cloth meshes of Projects/FeatureTest (T34): a flag and a cape, each a .gltf with its buffer as a
data URI, and a ripple as a tool that simulates cloth can deliver it in glTF alone (docs/pipeline/): one shape
key per frame and a clip that plays them.

    python3 tools/gen_cloth_meshes.py [--output Projects/FeatureTest/Assets/Cloth]

Everything is computed here, so the files carry no third-party content (D-080) and rerunning the script on any machine
rewrites identical bytes. Both are grids whose quads are cut along alternating diagonals, so that the cloth simulated
from the flag and the cape (`cloth.bake`) has no grain. What is baked from them:
GambitTests/src/Automation/ClothCommandsTests.cpp.
"""

from __future__ import annotations

import argparse
import base64
import json
import math
import struct
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent

FLOAT, UNSIGNED_SHORT = 5126, 5123
ARRAY_BUFFER, ELEMENT_ARRAY_BUFFER = 34962, 34963


def flag_point(u: float, v: float) -> tuple[float, float, float]:
    """1.5 by 1 metres, hanging from its pole on the y axis."""
    return (1.5 * u, -v, 0.0)


def cape_point(u: float, v: float) -> tuple[float, float, float]:
    """From shoulders 0.5 m wide at 1.45 m down to a hem 0.9 m wide, behind a wearer who faces +z."""
    across = u - 0.5
    width = 0.5 + 0.4 * v
    return (width * across, 1.45 - 1.2 * v, -0.18 - 0.08 * v + 0.16 * across * across)


def grid(columns: int, rows: int, point) -> tuple[list, list, list, list]:
    """Positions, normals, texture coordinates and indices; u goes right and v down, seen from +z."""
    positions, normals, uvs, indices = [], [], [], []
    for row in range(rows + 1):
        for column in range(columns + 1):
            u, v = column / columns, row / rows
            positions.append(point(u, v))
            uvs.append((u, v))
            right = [a - b for a, b in zip(point(u + 1e-4, v), point(u - 1e-4, v))]
            down = [a - b for a, b in zip(point(u, v + 1e-4), point(u, v - 1e-4))]
            normal = (down[1] * right[2] - down[2] * right[1], down[2] * right[0] - down[0] * right[2],
                      down[0] * right[1] - down[1] * right[0])
            length = sum(value * value for value in normal) ** 0.5
            normals.append(tuple(value / length for value in normal))
    for row in range(rows):
        for column in range(columns):
            a = row * (columns + 1) + column
            b, c, d = a + 1, a + columns + 1, a + columns + 2
            if (row + column) % 2 == 0:
                indices += [a, c, d, a, d, b]
            else:
                indices += [a, c, b, b, c, d]
    return positions, normals, uvs, indices


RIPPLE_FRAMES = 12  # one second at 12 frames per second


def ripple_point(u: float, v: float, frame: int) -> tuple[float, float, float]:
    """A strip 1 by 0.5 metres with one wave running away from its pole."""
    phase = 2.0 * math.pi * (u - frame / RIPPLE_FRAMES)
    return (u, -0.5 * v, 0.1 * u * math.sin(phase))


def document(name: str, color: list, mesh: tuple, shapes: list | None = None) -> str:
    positions, normals, uvs, indices = mesh
    binary = bytearray()
    views, accessors = [], []

    def add(data: bytes, target: int, accessor: dict) -> None:
        while len(binary) % 4 != 0:
            binary.append(0)
        view = {"buffer": 0, "byteOffset": len(binary), "byteLength": len(data)}
        if target is not None:
            view["target"] = target
        views.append(view)
        binary.extend(data)
        accessors.append({"bufferView": len(views) - 1, **accessor})

    for values, kind in ((positions, "VEC3"), (normals, "VEC3"), (uvs, "VEC2")):
        data = b"".join(struct.pack(f"<{len(value)}f", *value) for value in values)
        accessor = {"componentType": FLOAT, "count": len(values), "type": kind}
        if values is positions:
            # The bounds of the values as they are stored (single precision).
            stored = [struct.unpack("<3f", struct.pack("<3f", *value)) for value in values]
            accessor["min"] = [min(column) for column in zip(*stored)]
            accessor["max"] = [max(column) for column in zip(*stored)]
        add(data, ARRAY_BUFFER, accessor)
    add(struct.pack(f"<{len(indices)}H", *indices), ELEMENT_ARRAY_BUFFER,
        {"componentType": UNSIGNED_SHORT, "count": len(indices), "type": "SCALAR"})

    def floats(values: list, kind: str, width: int, bounds: bool = False, target: int | None = None) -> None:
        data = b"".join(struct.pack(f"<{width}f", *value) for value in values)
        accessor = {"componentType": FLOAT, "count": len(values), "type": kind}
        if bounds:
            stored = [struct.unpack(f"<{width}f", struct.pack(f"<{width}f", *value)) for value in values]
            accessor["min"] = [min(column) for column in zip(*stored)]
            accessor["max"] = [max(column) for column in zip(*stored)]
        add(data, target, accessor)

    # One morph target per frame of `shapes` (the positions of a frame), as differences from the mesh, and a clip whose
    # key i has weight 1 for target i alone; the last key returns to the first, so that the clip loops.
    targets, animations = [], []
    for shape in shapes or []:
        targets.append({"POSITION": len(accessors), "NORMAL": len(accessors) + 1})
        for values, base, bounds in ((shape[0], positions, True), (shape[1], normals, False)):
            floats([tuple(a - b for a, b in zip(value, rest)) for value, rest in zip(values, base)], "VEC3", 3,
                   bounds, ARRAY_BUFFER)
    if shapes:
        count = len(shapes)
        times, weights = len(accessors), len(accessors) + 1
        floats([(key / count,) for key in range(count + 1)], "SCALAR", 1, True)
        floats([(1.0 if target == key % count else 0.0,) for key in range(count + 1) for target in range(count)],
               "SCALAR", 1)
        animations = [{"name": "ripple", "samplers": [{"input": times, "output": weights, "interpolation": "LINEAR"}],
                       "channels": [{"sampler": 0, "target": {"node": 0, "path": "weights"}}]}]

    gltf = {
        "asset": {"version": "2.0", "generator": "Gambit tools/gen_cloth_meshes.py"},
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": [{"name": name, "mesh": 0}],
        "meshes": [{"name": name, "primitives": [
            {"attributes": {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2}, "indices": 3, "material": 0}]}],
        "materials": [{"name": name, "doubleSided": True, "pbrMetallicRoughness": {
            "baseColorFactor": color, "metallicFactor": 0.0, "roughnessFactor": 0.8}}],
        "buffers": [{"byteLength": len(binary),
                     "uri": "data:application/octet-stream;base64," + base64.b64encode(binary).decode("ascii")}],
        "bufferViews": views,
        "accessors": accessors,
    }
    if shapes:
        primitive = gltf["meshes"][0]["primitives"][0]
        primitive["targets"] = targets
        gltf["meshes"][0]["extras"] = {"targetNames": [f"Frame {index}" for index in range(len(shapes))]}
        gltf["animations"] = animations
    return json.dumps(gltf, indent=2) + "\n"


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--output", type=Path, default=REPO_ROOT / "Projects/FeatureTest/Assets/Cloth")
    output = parser.parse_args().output
    output.mkdir(parents=True, exist_ok=True)
    for name, color, mesh in (("Flag", [0.6, 0.04, 0.03, 1.0], grid(18, 12, flag_point)),
                              ("Cape", [0.03, 0.08, 0.45, 1.0], grid(12, 18, cape_point))):
        (output / f"{name}.gltf").write_text(document(name, color, mesh), encoding="utf-8", newline="\n")
    shapes = [grid(8, 4, lambda u, v, frame=frame: ripple_point(u, v, frame)) for frame in range(RIPPLE_FRAMES)]
    ripple = document("Ripple", [0.05, 0.4, 0.1, 1.0], shapes[0], [(shape[0], shape[1]) for shape in shapes])
    (output / "Ripple.gltf").write_text(ripple, encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main()
