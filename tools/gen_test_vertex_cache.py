#!/usr/bin/env python3
"""Generates GambitTests/Assets/VertexCache (T34): what a tool would hand to tools/gvcache.py and what it makes of it.

    python3 tools/gen_test_vertex_cache.py

A square of 1 m, as a glTF file with the split vertices an exporter writes (two triangles with their own corners), and
as OBJ files in centimetres with +Z up and shared vertices: the rest pose and two frames. Square.gvcache is made from
them by tools/gvcache.py; GambitTests checks that the engine reads in it what the OBJ files hold.
"""

from __future__ import annotations

import base64
import json
import struct
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
OUTPUT = REPO_ROOT / "GambitTests/Assets/VertexCache"

# The corners in the glTF file's space (metres, +Y up): a square in the XY plane.
CORNERS = [(0.0, 0.0, 0.0), (1.0, 0.0, 0.0), (1.0, 1.0, 0.0), (0.0, 1.0, 0.0)]
SPLIT = [0, 1, 2, 0, 2, 3]  # the glTF vertices: each triangle has its own
# The frames: corner 2 comes forward, then the whole square moves up.
FRAMES = [[CORNERS[0], CORNERS[1], (1.0, 1.0, 0.5), CORNERS[3]],
          [(x, y + 2.0, z) for x, y, z in CORNERS]]


def gltf() -> str:
    positions = b"".join(struct.pack("<3f", *CORNERS[corner]) for corner in SPLIT)
    normals = b"".join(struct.pack("<3f", 0.0, 0.0, 1.0) for _ in SPLIT)
    indices = struct.pack("<6H", *range(6))
    binary = positions + normals + indices
    return json.dumps({
        "asset": {"version": "2.0", "generator": "Gambit tools/gen_test_vertex_cache.py"},
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": [{"name": "Square", "mesh": 0}],
        "meshes": [{"name": "Square", "primitives": [{"attributes": {"POSITION": 0, "NORMAL": 1}, "indices": 2}]}],
        "buffers": [{"byteLength": len(binary),
                     "uri": "data:application/octet-stream;base64," + base64.b64encode(binary).decode("ascii")}],
        "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": 72},
                        {"buffer": 0, "byteOffset": 72, "byteLength": 72},
                        {"buffer": 0, "byteOffset": 144, "byteLength": 12}],
        "accessors": [{"bufferView": 0, "componentType": 5126, "count": 6, "type": "VEC3", "min": [0, 0, 0],
                       "max": [1, 1, 0]},
                      {"bufferView": 1, "componentType": 5126, "count": 6, "type": "VEC3"},
                      {"bufferView": 2, "componentType": 5123, "count": 6, "type": "SCALAR"}],
    }, indent=2) + "\n"


def obj(corners: list) -> str:
    # Centimetres, +Z up: the inverse of what --scale 0.01 --up z does.
    lines = [f"v {100.0 * x:g} {0.0 - 100.0 * z:g} {100.0 * y:g}" for x, y, z in corners]
    return "\n".join(lines + ["f 1 2 3 4"]) + "\n"


def main() -> None:
    OUTPUT.mkdir(parents=True, exist_ok=True)
    files = {"Square.gltf": gltf(), "rest.obj": obj(CORNERS)}
    files.update({f"frame_{number}.obj": obj(frame) for number, frame in enumerate(FRAMES)})
    for name, text in files.items():
        (OUTPUT / name).write_text(text, encoding="utf-8", newline="\n")
    subprocess.run(
        [sys.executable, "-I", str(REPO_ROOT / "tools/gvcache.py"), "--mesh", str(OUTPUT / "Square.gltf"), "--rest",
         str(OUTPUT / "rest.obj"), "--rate", "2", "--scale", "0.01", "--up", "z", "--output",
         str(OUTPUT / "Square.gvcache"), str(OUTPUT / "frame_0.obj"), str(OUTPUT / "frame_1.obj")], check=True)


if __name__ == "__main__":
    main()
