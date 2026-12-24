#!/usr/bin/env python3
"""Writes a Gambit vertex cache (.gvcache, docs/guides/FileFormats.md) from an OBJ file per frame, which Blender,
Maya and Houdini can all export (docs/pipeline/).

    python3 tools/gvcache.py --mesh Flag.glb --rest rest.obj --rate 30 --output Flag.gvcache frame_*.obj

--mesh is the glTF file the engine draws, --rest the mesh in the pose of that file as the tool sees it, and the frames
the same vertices moving. The tool's vertices are not the glTF file's (exporters split them at UV seams and hard
edges), so every glTF vertex is matched to the rest vertex at its position; --scale and --up say how to get from the
OBJ files to the glTF file's metres and +Y up. Object transforms must be applied, so that the OBJ files hold what the
mesh holds. Normals are computed from the glTF file's triangles. Only the Python standard library is needed.
"""

from __future__ import annotations

import argparse
import base64
import json
import math
import struct
import sys
import urllib.parse
from pathlib import Path

# Normals of the mesh closer than this (the cosine of one degree) are one surface at a shared position.
SAME_SURFACE = 0.99985


class CacheError(Exception):
    pass


def read_gltf(path: Path, name: str | None) -> tuple[list, list, list]:
    """The source vertices of one mesh of a .gltf or .glb file (positions, normals or an empty list) and its
    triangles, in the order the engine numbers them: the triangle primitives' POSITION accessors one after the other."""
    try:
        return parse_gltf(path, name)
    except CacheError:
        raise
    except (ValueError, KeyError, IndexError, TypeError, AttributeError, struct.error) as error:
        raise CacheError(f"{path}: not a valid glTF 2.0 file ({type(error).__name__}: {error})") from error


def parse_gltf(path: Path, name: str | None) -> tuple[list, list, list]:
    data = path.read_bytes()
    binary = None
    if data[:4] == b"glTF":
        offset, text = 12, None
        while offset + 8 <= len(data):
            length, kind = struct.unpack_from("<I4s", data, offset)
            chunk = data[offset + 8:offset + 8 + length]
            if kind == b"JSON":
                text = chunk
            elif kind == b"BIN\x00":
                binary = chunk
            offset += 8 + length
        if text is None:
            raise CacheError(f"{path}: no JSON chunk")
        document = json.loads(text)
    else:
        document = json.loads(data.decode("utf-8-sig"))

    buffers = []
    for buffer in document.get("buffers", []):
        uri = buffer.get("uri")
        if uri is None:
            buffers.append(binary)
        elif uri.startswith("data:"):
            buffers.append(base64.b64decode(uri.split(",", 1)[1]))
        else:
            buffers.append((path.parent / urllib.parse.unquote(uri)).read_bytes())

    def accessor(index: int) -> list:
        item = document["accessors"][index]
        if "sparse" in item or "bufferView" not in item:
            raise CacheError(f"{path}: compressed meshes and sparse accessors are not supported here")
        width = {"SCALAR": 1, "VEC3": 3}[item["type"]]
        kind = item["componentType"]
        if width == 3 and kind != 5126:
            raise CacheError(f"{path}: quantized positions and normals are not supported here: export floats")
        code = {5121: "B", 5123: "H", 5125: "I", 5126: "f"}[kind]
        view = document["bufferViews"][item["bufferView"]]
        element = struct.calcsize(f"<{width}{code}")
        stride = view.get("byteStride", element)
        start = view.get("byteOffset", 0) + item.get("byteOffset", 0)
        content = buffers[view["buffer"]]
        return [struct.unpack_from(f"<{width}{code}", content, start + i * stride) for i in range(item["count"])]

    meshes = document.get("meshes", [])
    chosen = [mesh for mesh in meshes if name is None or mesh.get("name") == name]
    if len(chosen) != 1:
        names = ", ".join(str(mesh.get("name")) for mesh in meshes)
        raise CacheError(f"{path}: name one mesh with --mesh-name ({names})")
    positions, normals, triangles = [], [], []
    have_normals = True
    for primitive in chosen[0]["primitives"]:
        mode = primitive.get("mode", 4)
        if mode < 4:
            continue  # points and lines, which the engine leaves out
        if mode != 4:
            raise CacheError(f"{path}: triangle strips and fans are not supported here: export triangles")
        base = len(positions)
        part = accessor(primitive["attributes"]["POSITION"])
        positions += part
        if "NORMAL" in primitive["attributes"]:
            normals += accessor(primitive["attributes"]["NORMAL"])
        else:
            have_normals = False
        indices = ([value for (value,) in accessor(primitive["indices"])] if "indices" in primitive
                   else list(range(len(part))))
        if any(index >= len(part) for index in indices):
            raise CacheError(f"{path}: an index is beyond the vertices")
        triangles += [tuple(base + index for index in indices[i:i + 3]) for i in range(0, len(indices) - 2, 3)]
    if not positions:
        raise CacheError(f"{path}: the mesh has no triangles")
    return positions, normals if have_normals else [], triangles


def read_obj(path: Path, scale: float, up: str) -> list:
    """The vertex positions of an OBJ file in metres, +Y up."""
    vertices = []
    with path.open(encoding="utf-8", errors="replace") as file:
        for number, line in enumerate(file, 1):
            parts = line.split()
            if parts[:1] == ["v"]:
                try:
                    x, y, z = (float(part) * scale for part in parts[1:4])
                except ValueError:
                    raise CacheError(f"{path}: line {number} is no vertex of three numbers") from None
                if not all(abs(value) <= 1e6 for value in (x, y, z)):
                    raise CacheError(f"{path}: line {number}: coordinates beyond a million metres or not finite")
                vertices.append((x, z, -y) if up == "z" else (x, y, z))
    if not vertices:
        raise CacheError(f"{path}: no vertices")
    return vertices


def match(sources: list, rest: list, tolerance: float) -> tuple[list, list]:
    """For every source vertex the rest vertex at its position (the nearest within `tolerance`), and the pairs of rest
    vertices that are both there: which of them a source vertex is cannot be told."""
    cell = max(tolerance, 1e-9)
    grid: dict = {}
    for index, position in enumerate(rest):
        grid.setdefault(tuple(math.floor(value / cell) for value in position), []).append(index)
    result, twins = [], set()
    for number, position in enumerate(sources):
        key = tuple(math.floor(value / cell) for value in position)
        near = [index for x in (-1, 0, 1) for y in (-1, 0, 1) for z in (-1, 0, 1)
                for index in grid.get((key[0] + x, key[1] + y, key[2] + z), [])]
        best = min(near, key=lambda index: (math.dist(position, rest[index]), index), default=None)
        if best is None or math.dist(position, rest[best]) > tolerance:
            raise CacheError(f"vertex {number} of the glTF mesh at {position} has no vertex of the rest pose within "
                             f"{tolerance}: check --scale, --up, --rest and that object transforms are applied")
        result.append(best)
        twins.update((best, index) for index in near if index != best and rest[index] == rest[best])
    return result, sorted(twins)


def subtract(a: tuple, b: tuple) -> tuple:
    return (a[0] - b[0], a[1] - b[1], a[2] - b[2])


def cross(a: tuple, b: tuple) -> tuple:
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def surfaces(vertex_of: list, normals: list) -> list:
    """For every source vertex the one whose normal it shares: those at one rest vertex that had one normal."""
    group = list(range(len(vertex_of)))
    seen: dict = {}
    for source, vertex in enumerate(vertex_of):
        for other in seen.setdefault(vertex, []):
            if not normals or sum(a * b for a, b in zip(normals[source], normals[other])) >= SAME_SURFACE:
                group[source] = other
                break
        else:
            seen[vertex].append(source)
    return group


def compute_normals(positions: list, triangles: list, group: list) -> list:
    sums = [[0.0, 0.0, 0.0] for _ in positions]
    for triangle in triangles:
        for corner in range(3):
            at = positions[triangle[corner]]
            first = subtract(positions[triangle[(corner + 1) % 3]], at)
            second = subtract(positions[triangle[(corner + 2) % 3]], at)
            # Max's weights: one over the squared lengths of the corner's two edges.
            lengths = sum(value * value for value in first) * sum(value * value for value in second)
            if lengths > 1e-18:
                total = sums[group[triangle[corner]]]
                for axis, value in enumerate(cross(first, second)):
                    total[axis] += value / lengths
    result = []
    for source in range(len(positions)):
        total = sums[group[source]]
        length = math.sqrt(sum(value * value for value in total))
        result.append(tuple(value / length for value in total) if length > 1e-12 else (0.0, 0.0, 1.0))
    return result


def lz4_block(data: bytes) -> bytes:
    """A valid LZ4 block that stores `data` as literals (moving cloth compresses by little anyway)."""
    out = bytearray()
    length = len(data)
    if length < 15:
        out.append(length << 4)
    else:
        out.append(0xF0)
        rest = length - 15
        while rest >= 255:
            out.append(255)
            rest -= 255
        out.append(rest)
    return bytes(out) + data


def single(value: float) -> float:
    return struct.unpack("<f", struct.pack("<f", value))[0]


def octahedron(normal: tuple) -> tuple[int, int]:
    total = sum(abs(value) for value in normal)
    x, y = normal[0] / total, normal[1] / total
    if normal[2] < 0.0:
        x, y = (1.0 - abs(y)) * (1.0 if x >= 0.0 else -1.0), (1.0 - abs(x)) * (1.0 if y >= 0.0 else -1.0)
    return tuple(math.floor(max(-1.0, min(1.0, value)) * 32767.0 + 0.5) for value in (x, y))


def encode(rate: float, frames: list) -> bytes:
    """`frames`: (positions, normals) per frame, one entry per source vertex."""
    count = len(frames[0][0])
    table, blocks = bytearray(), bytearray()
    for number, (positions, normals) in enumerate(frames):
        if not all(abs(value) <= 1e6 for position in positions for value in position):
            raise CacheError(f"frame {number}: coordinates beyond a million or not finite")
        low = [single(min(position[axis] for position in positions)) for axis in range(3)]
        high = [single(max(position[axis] for position in positions)) for axis in range(3)]
        streams = [[], [], [], [], []]
        for position, normal in zip(positions, normals):
            for axis in range(3):
                extent = high[axis] - low[axis]
                share = max(0.0, min(1.0, (position[axis] - low[axis]) / extent)) if extent > 0.0 else 0.0
                streams[axis].append(math.floor(share * 65535.0 + 0.5))
            for part, value in enumerate(octahedron(normal)):
                streams[3 + part].append(value & 0xFFFF)
        raw = bytearray()
        for stream in streams:
            differences = [(value - previous) & 0xFFFF for previous, value in zip([0] + stream, stream)]
            raw += bytes(value & 0xFF for value in differences)
            raw += bytes(value >> 8 for value in differences)
        block = lz4_block(bytes(raw))
        table += struct.pack("<I6f", len(block), *low, *high)
        blocks += block
    return b"GVCH" + struct.pack("<IIIfI", 1, count, len(frames), rate, 0) + bytes(table) + bytes(blocks)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n", 1)[0])
    parser.add_argument("--mesh", type=Path, required=True, help="the .gltf or .glb file the engine draws")
    parser.add_argument("--mesh-name", help="which mesh of a file with several")
    parser.add_argument("--rest", type=Path, required=True, help="the OBJ of the pose the glTF file holds")
    parser.add_argument("--rate", type=float, required=True, help="frames per second")
    parser.add_argument("--output", type=Path, required=True, help="the .gvcache to write")
    parser.add_argument("--scale", type=float, default=1.0, help="metres per unit of the OBJ files (cm: 0.01)")
    parser.add_argument("--up", choices=("y", "z"), default="y", help="the up axis of the OBJ files")
    parser.add_argument("--tolerance", type=float, default=1e-4, help="how far a matched vertex may be, in metres")
    parser.add_argument("frames", type=Path, nargs="+", help="one OBJ per frame, in order")
    arguments = parser.parse_args()
    try:
        if not 0.0 < arguments.rate <= 1000.0:
            raise CacheError("--rate is above 0 and up to 1000")
        if not (0.0 < arguments.scale < math.inf and 0.0 < arguments.tolerance < math.inf):
            raise CacheError("--scale and --tolerance are above 0")
        sources, normals, triangles = read_gltf(arguments.mesh, arguments.mesh_name)
        rest = read_obj(arguments.rest, arguments.scale, arguments.up)
        vertex_of, twins = match(sources, rest, arguments.tolerance)
        group = surfaces(vertex_of, normals)
        frames = []
        for path in arguments.frames:
            moved = read_obj(path, arguments.scale, arguments.up)
            if len(moved) != len(rest):
                raise CacheError(f"{path}: {len(moved)} vertices, and the rest pose has {len(rest)}")
            for first, second in twins:
                if math.dist(moved[first], moved[second]) > arguments.tolerance:
                    raise CacheError(f"{path}: vertices {first + 1} and {second + 1} are at one position in the rest "
                                     "pose and move apart, so the glTF file's vertices there cannot be told from each "
                                     "other: weld them, or keep the parts a little apart in the rest pose")
            positions = [moved[vertex] for vertex in vertex_of]
            frames.append((positions, compute_normals(positions, triangles, group)))
        arguments.output.write_bytes(encode(arguments.rate, frames))
    except (CacheError, OSError) as error:
        print(f"gvcache: {error}", file=sys.stderr)
        return 1
    print(f"Wrote {len(arguments.frames)} frames of {len(sources)} vertices to {arguments.output}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
