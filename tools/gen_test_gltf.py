#!/usr/bin/env python3
"""Generates the glTF 2.0 test models of GambitTests (T08): small files that exercise the glTF importer.

    python3 tools/gen_test_gltf.py [--output GambitTests/Assets/Models]

Everything is computed here (geometry, textures), so the files are reproducible and carry no third-party content
(D-080). The output is deterministic: rerunning the script on any machine rewrites identical bytes. Files:

- TexturedCube.gltf + TexturedCube.bin + Checker.png + Bumps.png: a .gltf with external buffer and images. A node
  hierarchy (Root with Cube, Lamp and Camera), a cube without tangents (MikkTSpace generates them), a material that
  uses one image as sRGB base color and as linear occlusion, a nearest/clamp sampler, KHR_texture_transform,
  KHR_lights_punctual and a perspective camera.
- Shapes.glb: a binary glTF with an embedded PNG. A triangle strip, a triangle fan with byte indices and skinning
  attributes, a mesh without normals, a quantized mesh (KHR_mesh_quantization, required), a mesh with two primitives
  and two materials (alpha mask, emissive with KHR_materials_emissive_strength and alpha blend), a points-only mesh,
  node matrices, an unnamed node, spot and directional lights and an orthographic camera.
- Embedded.gltf: buffers and image as base64 data URIs, two meshes with the same name.
- Rig.glb + Rig.ganim (T14): a skinned humanoid of 21 joints (children listed before parents in the skin) under an
  Armature node, a rigid Torch in the right hand, a Spinner node, and the clips walk (root motion, events in extras),
  idle (cubic splines, a node channel), wave (one arm, normalized short rotations, event in the sidecar), turn (root
  motion with yaw) and bow (for additive layers).
- Morph.glb (T15): a square "Face" with the morph targets Bulge (with normals), Wide and Corner (a sparse accessor),
  drawn by two nodes of which "Twin" has weights of its own, a skinned "Pillar" of two joints with the target Swell,
  and the clips smile (linear), jump (step), ease (cubic splines) and bend (a joint and the pillar's weight).
"""

from __future__ import annotations

import argparse
import base64
import json
import math
import struct
import zlib
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent

# glTF enums.
BYTE, UNSIGNED_BYTE, SHORT, UNSIGNED_SHORT, UNSIGNED_INT, FLOAT = 5120, 5121, 5122, 5123, 5125, 5126
ARRAY_BUFFER, ELEMENT_ARRAY_BUFFER = 34962, 34963
POINTS, TRIANGLES, TRIANGLE_STRIP, TRIANGLE_FAN = 0, 4, 5, 6
NEAREST, LINEAR, LINEAR_MIPMAP_LINEAR = 9728, 9729, 9987
REPEAT, CLAMP_TO_EDGE = 10497, 33071

COMPONENT_FORMATS = {BYTE: "b", UNSIGNED_BYTE: "B", SHORT: "h", UNSIGNED_SHORT: "H", UNSIGNED_INT: "I", FLOAT: "f"}
TYPE_SIZES = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}


def encode_png(width: int, height: int, rows: list[bytes], channels: int) -> bytes:
    """A PNG of 8-bit RGB (channels 3) or RGBA (channels 4) rows, zlib level 9."""
    def chunk(kind: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)

    color_type = 2 if channels == 3 else 6
    header = struct.pack(">IIBBBBB", width, height, 8, color_type, 0, 0, 0)
    raw = b"".join(b"\x00" + row for row in rows)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")


def checker_png() -> bytes:
    """8x8 RGB: orange and blue squares of 2x2 texels."""
    rows = []
    for y in range(8):
        row = bytearray()
        for x in range(8):
            row += bytes((230, 120, 30)) if ((x // 2) + (y // 2)) % 2 == 0 else bytes((40, 80, 200))
        rows.append(bytes(row))
    return encode_png(8, 8, rows, 3)


def bumps_png() -> bytes:
    """16x16 RGB tangent-space normal map: a ring of bumps (encoded as n * 0.5 + 0.5)."""
    rows = []
    for y in range(16):
        row = bytearray()
        for x in range(16):
            u = (x + 0.5) / 16.0 * 2.0 * math.pi
            v = (y + 0.5) / 16.0 * 2.0 * math.pi
            nx, ny = 0.4 * math.sin(u), 0.4 * math.sin(v)
            nz = math.sqrt(max(0.0, 1.0 - nx * nx - ny * ny))
            row += bytes(round((c * 0.5 + 0.5) * 255.0) for c in (nx, ny, nz))
        rows.append(bytes(row))
    return encode_png(16, 16, rows, 3)


def leaf_png() -> bytes:
    """16x16 RGBA: a green diamond, opaque inside and fully transparent outside (alpha mask tests)."""
    rows = []
    for y in range(16):
        row = bytearray()
        for x in range(16):
            inside = abs(x - 7.5) + abs(y - 7.5) <= 7.0
            row += bytes((60, 170, 60, 255 if inside else 0))
        rows.append(bytes(row))
    return encode_png(16, 16, rows, 4)


class Document:
    """A glTF document under construction with one binary buffer."""

    def __init__(self) -> None:
        self.json: dict = {"asset": {"version": "2.0", "generator": "Gambit tools/gen_test_gltf.py"}}
        self.binary = bytearray()

    def _list(self, name: str) -> list:
        return self.json.setdefault(name, [])

    def add(self, name: str, item: dict) -> int:
        items = self._list(name)
        items.append(item)
        return len(items) - 1

    def view(self, data: bytes, target: int | None = None, stride: int | None = None) -> int:
        while len(self.binary) % 4 != 0:
            self.binary.append(0)
        view = {"buffer": 0, "byteOffset": len(self.binary), "byteLength": len(data)}
        if stride is not None:
            view["byteStride"] = stride
        if target is not None:
            view["target"] = target
        self.binary += data
        return self.add("bufferViews", view)

    def accessor(self, values: list, component: int, kind: str, normalized: bool = False, bounds: bool = False,
                 target: int | None = ARRAY_BUFFER) -> int:
        """An accessor over tightly packed `values` (a flat list); `bounds` writes min and max (POSITION needs them)."""
        width = TYPE_SIZES[kind]
        count = len(values) // width
        element = struct.calcsize("<" + COMPONENT_FORMATS[component])
        packed = bytearray()
        for index in range(count):
            element_values = values[index * width:(index + 1) * width]
            packed += struct.pack("<" + COMPONENT_FORMATS[component] * width, *element_values)
            # Vertex attributes start on 4-byte boundaries (glTF 3.6.2.4).
            if target == ARRAY_BUFFER:
                while (len(packed) % 4) != 0:
                    packed.append(0)
        stride = None
        if target == ARRAY_BUFFER and (element * width) % 4 != 0:
            stride = len(packed) // count
        accessor = {"bufferView": self.view(bytes(packed), target, stride), "componentType": component,
                    "count": count, "type": kind}
        if normalized:
            accessor["normalized"] = True
        if bounds:
            columns = [values[i::width] for i in range(width)]
            accessor["min"] = [min(column) for column in columns]
            accessor["max"] = [max(column) for column in columns]
        return self.add("accessors", accessor)

    def sparse_accessor(self, count: int, indices: list, values: list) -> int:
        """A VEC3 accessor of `count` zeros with no buffer view, except at `indices`, which have `values`."""
        sparse = {
            "count": len(indices),
            "indices": {"bufferView": self.view(struct.pack(f"<{len(indices)}H", *indices)),
                        "componentType": UNSIGNED_SHORT},
            "values": {"bufferView": self.view(struct.pack(f"<{len(values)}f", *values))},
        }
        moved = [values[i:i + 3] for i in range(0, len(values), 3)] + [[0.0, 0.0, 0.0]]
        return self.add("accessors", {"componentType": FLOAT, "count": count, "type": "VEC3", "sparse": sparse,
                                      "min": [min(column) for column in zip(*moved)],
                                      "max": [max(column) for column in zip(*moved)]})

    def finish(self, uri: str | None) -> None:
        while len(self.binary) % 4 != 0:
            self.binary.append(0)
        buffer = {"byteLength": len(self.binary)}
        if uri is not None:
            buffer["uri"] = uri
        self.json["buffers"] = [buffer]

    def text(self) -> str:
        return json.dumps(self.json, indent=2) + "\n"


def flatten(items: list) -> list:
    return [value for item in items for value in item]


def cube_geometry() -> tuple[list, list, list, list]:
    """A unit cube: 4 vertices per face, outward normals, glTF UVs (u right, v down as seen from outside)."""
    faces = [((0, 0, 1), (1, 0, 0), (0, -1, 0)), ((0, 0, -1), (-1, 0, 0), (0, -1, 0)),
             ((1, 0, 0), (0, 0, -1), (0, -1, 0)), ((-1, 0, 0), (0, 0, 1), (0, -1, 0)),
             ((0, 1, 0), (1, 0, 0), (0, 0, 1)), ((0, -1, 0), (1, 0, 0), (0, 0, -1))]
    positions, normals, uvs, indices = [], [], [], []
    for normal, right, down in faces:
        base = len(positions)
        for v in (0, 1):
            for u in (0, 1):
                positions.append([0.5 * (normal[i] + right[i] * (2 * u - 1) + down[i] * (2 * v - 1)) for i in range(3)])
                normals.append(list(normal))
                uvs.append([float(u), float(v)])
        # Counter-clockwise seen from outside: (top-left, bottom-left, bottom-right), (top-left, bottom-right,
        # top-right).
        indices += [base, base + 2, base + 3, base, base + 3, base + 1]
    return positions, normals, uvs, indices


def quaternion_y(degrees: float) -> list[float]:
    half = math.radians(degrees) / 2.0
    return [0.0, math.sin(half), 0.0, math.cos(half)]


def textured_cube(output: Path) -> None:
    document = Document()
    gltf = document.json
    gltf["extensionsUsed"] = ["KHR_lights_punctual", "KHR_texture_transform"]

    positions, normals, uvs, indices = cube_geometry()
    attributes = {
        "POSITION": document.accessor(flatten(positions), FLOAT, "VEC3", bounds=True),
        "NORMAL": document.accessor(flatten(normals), FLOAT, "VEC3"),
        "TEXCOORD_0": document.accessor(flatten(uvs), FLOAT, "VEC2"),
    }
    index_accessor = document.accessor(indices, UNSIGNED_SHORT, "SCALAR", target=ELEMENT_ARRAY_BUFFER)
    document.add("meshes", {"name": "Cube", "primitives": [
        {"attributes": attributes, "indices": index_accessor, "material": 0, "mode": TRIANGLES}]})

    document.add("images", {"uri": "Checker.png", "name": "CheckerImage"})
    document.add("images", {"uri": "Bumps.png"})
    document.add("samplers", {"magFilter": LINEAR, "minFilter": LINEAR_MIPMAP_LINEAR, "wrapS": REPEAT, "wrapT": REPEAT})
    document.add("samplers", {"magFilter": NEAREST, "minFilter": NEAREST, "wrapS": CLAMP_TO_EDGE,
                              "wrapT": CLAMP_TO_EDGE})
    document.add("textures", {"name": "Checker", "source": 0, "sampler": 0})
    document.add("textures", {"source": 1, "sampler": 1})  # named after its image file: "Bumps.png"

    transform = {"KHR_texture_transform": {"offset": [0.25, 0.5], "scale": [2.0, 2.0]}}
    document.add("materials", {
        "name": "Painted",
        "pbrMetallicRoughness": {"baseColorFactor": [1.0, 0.9, 0.8, 1.0],
                                 "baseColorTexture": {"index": 0, "extensions": transform},
                                 "metallicFactor": 0.0, "roughnessFactor": 0.6},
        "normalTexture": {"index": 1, "scale": 0.8, "extensions": transform},
        "occlusionTexture": {"index": 0, "strength": 0.5, "extensions": transform},
    })

    gltf["extensions"] = {"KHR_lights_punctual": {"lights": [
        {"name": "Bulb", "type": "point", "color": [1.0, 0.9, 0.8], "intensity": 50.0, "range": 10.0}]}}
    document.add("cameras", {"name": "View", "type": "perspective",
                             "perspective": {"yfov": 0.8, "znear": 0.1, "zfar": 100.0, "aspectRatio": 1.5}})
    document.add("nodes", {"name": "Root", "translation": [0.0, 0.5, 0.0], "children": [1, 2, 3]})
    document.add("nodes", {"name": "Cube", "mesh": 0, "rotation": quaternion_y(30.0), "scale": [1.0, 1.0, 1.0]})
    document.add("nodes", {"name": "Lamp", "translation": [1.0, 2.0, 1.0],
                           "extensions": {"KHR_lights_punctual": {"light": 0}}})
    document.add("nodes", {"name": "Camera", "translation": [0.0, 1.0, 4.0], "camera": 0})
    gltf["scenes"] = [{"name": "Scene", "nodes": [0]}]
    gltf["scene"] = 0

    document.finish("TexturedCube.bin")
    (output / "TexturedCube.gltf").write_text(document.text(), newline="\n")
    (output / "TexturedCube.bin").write_bytes(bytes(document.binary))
    (output / "Checker.png").write_bytes(checker_png())
    (output / "Bumps.png").write_bytes(bumps_png())


def quad(z: float, size: float = 1.0) -> tuple[list, list, list]:
    """A quad in XY facing +Z as a strip order: top-left, bottom-left, top-right, bottom-right."""
    h = size / 2.0
    positions = [[-h, h, z], [-h, -h, z], [h, h, z], [h, -h, z]]
    normals = [[0.0, 0.0, 1.0]] * 4
    uvs = [[0.0, 0.0], [0.0, 1.0], [1.0, 0.0], [1.0, 1.0]]
    return positions, normals, uvs


def shapes(output: Path) -> None:
    document = Document()
    gltf = document.json
    gltf["extensionsUsed"] = ["KHR_lights_punctual", "KHR_materials_emissive_strength", "KHR_mesh_quantization"]
    gltf["extensionsRequired"] = ["KHR_mesh_quantization"]

    # Strip: a quad as a triangle strip without indices, with vertex colors (RGB).
    positions, normals, uvs = quad(0.0)
    strip = {"POSITION": document.accessor(flatten(positions), FLOAT, "VEC3", bounds=True),
             "NORMAL": document.accessor(flatten(normals), FLOAT, "VEC3"),
             "TEXCOORD_0": document.accessor(flatten(uvs), FLOAT, "VEC2"),
             "COLOR_0": document.accessor([1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0, 1.0, 1.0, 1.0], FLOAT, "VEC3")}
    document.add("meshes", {"name": "Strip", "primitives": [{"attributes": strip, "mode": TRIANGLE_STRIP}]})

    # Fan: a hexagon around its center with byte indices, and skinning attributes (no skin: they are kept as data).
    fan_positions = [[0.0, 0.0, 0.0]] + [[math.cos(math.radians(60 * i)), math.sin(math.radians(60 * i)), 0.0]
                                         for i in range(6)]
    fan = {"POSITION": document.accessor(flatten(fan_positions), FLOAT, "VEC3", bounds=True),
           "NORMAL": document.accessor(flatten([[0.0, 0.0, 1.0]] * 7), FLOAT, "VEC3"),
           "JOINTS_0": document.accessor(flatten([[0, 1, 0, 0]] * 7), UNSIGNED_BYTE, "VEC4"),
           "WEIGHTS_0": document.accessor(flatten([[1.0, 1.0, 0.0, 0.0]] * 7), FLOAT, "VEC4")}
    fan_indices = document.accessor([0, 1, 2, 3, 4, 5, 6, 1], UNSIGNED_BYTE, "SCALAR", target=ELEMENT_ARRAY_BUFFER)
    document.add("meshes", {"name": "Fan", "primitives": [
        {"attributes": fan, "indices": fan_indices, "mode": TRIANGLE_FAN}]})

    # Faceted: a tetrahedron without normals (flat normals are generated).
    tetra = [[0.0, 1.0, 0.0], [-1.0, -0.5, 0.8], [1.0, -0.5, 0.8], [0.0, -0.5, -1.0]]
    faceted = {"POSITION": document.accessor(flatten(tetra), FLOAT, "VEC3", bounds=True)}
    faceted_indices = document.accessor([0, 1, 2, 0, 2, 3, 0, 3, 1, 1, 3, 2], UNSIGNED_SHORT, "SCALAR",
                                        target=ELEMENT_ARRAY_BUFFER)
    document.add("meshes", {"name": "Faceted", "primitives": [{"attributes": faceted, "indices": faceted_indices}]})

    # Quantized: a quad with SHORT positions (the node scales them by 0.01), BYTE normals and USHORT UVs.
    quantized = {"POSITION": document.accessor([-100, 100, 0, -100, -100, 0, 100, 100, 0, 100, -100, 0], SHORT, "VEC3",
                                               bounds=True),
                 "NORMAL": document.accessor([0, 0, 127] * 4, BYTE, "VEC3", normalized=True),
                 "TEXCOORD_0": document.accessor([0, 0, 0, 65535, 65535, 0, 65535, 65535], UNSIGNED_SHORT, "VEC2",
                                                 normalized=True)}
    quantized_indices = document.accessor([0, 1, 3, 0, 3, 2], UNSIGNED_SHORT, "SCALAR", target=ELEMENT_ARRAY_BUFFER)
    document.add("meshes", {"name": "Quantized", "primitives": [
        {"attributes": quantized, "indices": quantized_indices}]})

    # TwoMaterials: two quads, one per material.
    primitives = []
    for material, z in ((0, 0.0), (1, 0.5)):
        positions, normals, uvs = quad(z)
        attributes = {"POSITION": document.accessor(flatten(positions), FLOAT, "VEC3", bounds=True),
                      "NORMAL": document.accessor(flatten(normals), FLOAT, "VEC3"),
                      "TEXCOORD_0": document.accessor(flatten(uvs), FLOAT, "VEC2")}
        primitive_indices = document.accessor([0, 1, 3, 0, 3, 2], UNSIGNED_SHORT, "SCALAR",
                                              target=ELEMENT_ARRAY_BUFFER)
        primitives.append({"attributes": attributes, "indices": primitive_indices, "material": material})
    document.add("meshes", {"name": "TwoMaterials", "primitives": primitives})

    # Points: nothing to import (a warning says so).
    points = {"POSITION": document.accessor([0.0, 0.0, 0.0, 1.0, 1.0, 1.0], FLOAT, "VEC3", bounds=True)}
    document.add("meshes", {"name": "Points", "primitives": [{"attributes": points, "mode": POINTS}]})

    document.add("images", {"name": "Leaf", "mimeType": "image/png", "bufferView": document.view(leaf_png())})
    document.add("textures", {"source": 0})
    document.add("materials", {"name": "Leaf", "alphaMode": "MASK", "alphaCutoff": 0.4, "doubleSided": True,
                               "pbrMetallicRoughness": {"baseColorTexture": {"index": 0}, "metallicFactor": 0.0}})
    document.add("materials", {"name": "Glow", "alphaMode": "BLEND", "emissiveFactor": [1.0, 0.5, 0.0],
                               "extensions": {"KHR_materials_emissive_strength": {"emissiveStrength": 4.0}},
                               "pbrMetallicRoughness": {"baseColorFactor": [0.2, 0.2, 0.2, 0.5],
                                                        "metallicFactor": 0.25, "roughnessFactor": 0.75}})

    gltf["extensions"] = {"KHR_lights_punctual": {"lights": [
        {"name": "Sun", "type": "directional", "color": [1.0, 1.0, 0.9], "intensity": 1000.0},
        {"name": "Torch", "type": "spot", "intensity": 10.0,
         "spot": {"innerConeAngle": 0.25, "outerConeAngle": 0.5}}]}}
    document.add("cameras", {"type": "orthographic", "orthographic": {"xmag": 3.0, "ymag": 2.0, "znear": 0.5,
                                                                      "zfar": 50.0}})

    # Strip uses a column-major matrix: rotation of 90 degrees about Y, then a translation of (2, 0, 0).
    document.add("nodes", {"name": "Strip", "mesh": 0, "children": [1],
                           "matrix": [0.0, 0.0, -1.0, 0.0, 0.0, 1.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 2.0, 0.0, 0.0, 1.0]})
    document.add("nodes", {"name": "Fan", "mesh": 1, "translation": [0.0, 1.0, 0.0]})
    document.add("nodes", {"name": "Faceted", "mesh": 2})
    document.add("nodes", {"name": "Quantized", "mesh": 3, "scale": [0.01, 0.01, 0.01]})
    document.add("nodes", {"name": "TwoMaterials", "mesh": 4})
    document.add("nodes", {"name": "Points", "mesh": 5})
    document.add("nodes", {"children": [7, 8, 9]})
    document.add("nodes", {"name": "Sun", "rotation": [-0.7071068, 0.0, 0.0, 0.7071068],
                           "extensions": {"KHR_lights_punctual": {"light": 0}}})
    document.add("nodes", {"name": "Torch", "translation": [0.0, 3.0, 0.0],
                           "extensions": {"KHR_lights_punctual": {"light": 1}}})
    document.add("nodes", {"name": "TopView", "camera": 0, "translation": [0.0, 10.0, 0.0],
                           "rotation": [-0.7071068, 0.0, 0.0, 0.7071068]})
    gltf["scenes"] = [{"nodes": [0, 2, 3, 4, 5, 6]}]
    gltf["scene"] = 0

    document.finish(None)
    write_glb(document, output / "Shapes.glb")


# ---- The skinned test rig (T14) ----

# Joints in parent-first order: name, parent, position in the space of the armature in the rest pose (a T-pose facing
# +Z, Y up, meters).
RIG_JOINTS = [
    ("Hips", None, (0.0, 1.0, 0.0)), ("Spine", "Hips", (0.0, 1.15, 0.0)), ("Chest", "Spine", (0.0, 1.3, 0.0)),
    ("Neck", "Chest", (0.0, 1.55, 0.0)), ("Head", "Neck", (0.0, 1.65, 0.0)),
    ("Shoulder.L", "Chest", (0.08, 1.45, 0.0)), ("UpperArm.L", "Shoulder.L", (0.2, 1.45, 0.0)),
    ("LowerArm.L", "UpperArm.L", (0.48, 1.45, 0.0)), ("Hand.L", "LowerArm.L", (0.74, 1.45, 0.0)),
    ("Shoulder.R", "Chest", (-0.08, 1.45, 0.0)), ("UpperArm.R", "Shoulder.R", (-0.2, 1.45, 0.0)),
    ("LowerArm.R", "UpperArm.R", (-0.48, 1.45, 0.0)), ("Hand.R", "LowerArm.R", (-0.74, 1.45, 0.0)),
    ("UpperLeg.L", "Hips", (0.1, 0.95, 0.0)), ("LowerLeg.L", "UpperLeg.L", (0.1, 0.52, 0.0)),
    ("Foot.L", "LowerLeg.L", (0.1, 0.09, 0.0)), ("Toe.L", "Foot.L", (0.1, 0.04, 0.13)),
    ("UpperLeg.R", "Hips", (-0.1, 0.95, 0.0)), ("LowerLeg.R", "UpperLeg.R", (-0.1, 0.52, 0.0)),
    ("Foot.R", "LowerLeg.R", (-0.1, 0.09, 0.0)), ("Toe.R", "Foot.R", (-0.1, 0.04, 0.13)),
]

# The boxes of the body: joint, where the box ends, half thickness, material (0 skin, 1 cloth).
RIG_SEGMENTS = [
    ("Hips", (0.0, 1.15, 0.0), 0.12, 1), ("Spine", (0.0, 1.3, 0.0), 0.11, 1), ("Chest", (0.0, 1.55, 0.0), 0.13, 1),
    ("Neck", (0.0, 1.65, 0.0), 0.04, 0), ("Head", (0.0, 1.85, 0.0), 0.09, 0),
    ("Shoulder.L", (0.2, 1.45, 0.0), 0.05, 1), ("UpperArm.L", (0.48, 1.45, 0.0), 0.05, 1),
    ("LowerArm.L", (0.74, 1.45, 0.0), 0.04, 0), ("Hand.L", (0.86, 1.45, 0.0), 0.04, 0),
    ("Shoulder.R", (-0.2, 1.45, 0.0), 0.05, 1), ("UpperArm.R", (-0.48, 1.45, 0.0), 0.05, 1),
    ("LowerArm.R", (-0.74, 1.45, 0.0), 0.04, 0), ("Hand.R", (-0.86, 1.45, 0.0), 0.04, 0),
    ("UpperLeg.L", (0.1, 0.52, 0.0), 0.07, 1), ("LowerLeg.L", (0.1, 0.09, 0.0), 0.055, 1),
    ("Foot.L", (0.1, 0.04, 0.13), 0.045, 0), ("Toe.L", (0.1, 0.04, 0.2), 0.035, 0),
    ("UpperLeg.R", (-0.1, 0.52, 0.0), 0.07, 1), ("LowerLeg.R", (-0.1, 0.09, 0.0), 0.055, 1),
    ("Foot.R", (-0.1, 0.04, 0.13), 0.045, 0), ("Toe.R", (-0.1, 0.04, 0.2), 0.035, 0),
]


def quaternion(axis: tuple, degrees: float) -> list[float]:
    """x, y, z, w of a rotation about a unit axis."""
    half = math.radians(degrees) / 2.0
    return [axis[0] * math.sin(half), axis[1] * math.sin(half), axis[2] * math.sin(half), math.cos(half)]


def quaternion_multiply(a: list, b: list) -> list[float]:
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    return [aw * bx + ax * bw + ay * bz - az * by, aw * by - ax * bz + ay * bw + az * bx,
            aw * bz + ax * by - ay * bx + az * bw, aw * bw - ax * bx - ay * by - az * bz]


def subtract(a: tuple, b: tuple) -> list[float]:
    return [a[i] - b[i] for i in range(3)]


def cross(a: list, b: list) -> list[float]:
    return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]


def normalized(a: list) -> list[float]:
    length = math.sqrt(sum(c * c for c in a))
    return [c / length for c in a]


def segment_geometry(start: tuple, end: tuple, half: float, rings: int) -> tuple[list, list, list, list]:
    """A box from start to end with `rings` rings of quads along it: positions, normals, indices and, per vertex, how
    far along the segment it is (0 at start, 1 at end)."""
    axis = subtract(end, start)
    forward = normalized(axis)
    helper = [0.0, 0.0, 1.0] if abs(forward[2]) < 0.9 else [0.0, 1.0, 0.0]
    side = normalized(cross(helper, forward))
    up = cross(forward, side)
    corners = [[-side[i] - up[i] for i in range(3)], [side[i] - up[i] for i in range(3)],
               [side[i] + up[i] for i in range(3)], [-side[i] + up[i] for i in range(3)]]
    positions, normals, indices, along = [], [], [], []

    def point(t: float, corner: list) -> list[float]:
        return [start[i] + axis[i] * t + corner[i] * half for i in range(3)]

    def quad_of(points: list, normal: list, ts: list) -> None:
        base = len(positions)
        positions.extend(points)
        normals.extend([normal] * 4)
        along.extend(ts)
        indices.extend([base, base + 1, base + 2, base, base + 2, base + 3])

    for face in range(4):
        a, b = corners[face], corners[(face + 1) % 4]
        normal = normalized([a[i] + b[i] for i in range(3)])
        for ring in range(rings):
            t0, t1 = ring / rings, (ring + 1) / rings
            quad_of([point(t0, a), point(t0, b), point(t1, b), point(t1, a)], normal, [t0, t0, t1, t1])
    quad_of([point(0.0, corners[i]) for i in (0, 3, 2, 1)], [-c for c in forward], [0.0] * 4)
    quad_of([point(1.0, corners[i]) for i in (0, 1, 2, 3)], forward, [1.0] * 4)
    return positions, normals, indices, along


def sample_times(duration: float, keys: int) -> list[float]:
    return [duration * k / (keys - 1) for k in range(keys)]


def rig(output: Path) -> None:
    document = Document()
    gltf = document.json
    names = [name for name, _, _ in RIG_JOINTS]
    world = {name: position for name, _, position in RIG_JOINTS}
    parent_of = {name: parent for name, parent, _ in RIG_JOINTS}
    # The skin lists its joints children first, as some exporters do; node indices follow RIG_JOINTS.
    skin_order = list(reversed(names))
    armature, body, torch, spinner = len(names), len(names) + 1, len(names) + 2, len(names) + 3

    for name, parent, position in RIG_JOINTS:
        base = world[parent] if parent else (0.0, 0.0, 0.0)
        node = {"name": name, "translation": subtract(position, base)}
        children = [names.index(child) for child, child_parent, _ in RIG_JOINTS if child_parent == name]
        if name == "Hand.R":
            children.append(torch)
        if children:
            node["children"] = children
        document.add("nodes", node)

    # The skinned body: one primitive per material. A vertex near the start of a segment shares its weight with the
    # parent joint, half each at the start itself.
    primitives = []
    for material in (0, 1):
        positions, normals, indices, joints, weights = [], [], [], [], []
        for joint, end, half, segment_material in RIG_SEGMENTS:
            if segment_material != material:
                continue
            points, point_normals, triangles, along = segment_geometry(world[joint], end, half, 4)
            base = len(positions)
            indices += [base + index for index in triangles]
            positions += points
            normals += point_normals
            for t in along:
                parent = parent_of[joint]
                share = 0.0 if parent is None else max(0.0, 0.5 * (1.0 - t / 0.5))
                parent_byte = int(share * 255.0 + 0.5)
                if parent_byte == 0:
                    joints.append([skin_order.index(joint), 0, 0, 0])
                    weights.append([255, 0, 0, 0])
                else:
                    joints.append([skin_order.index(joint), skin_order.index(parent), 0, 0])
                    weights.append([255 - parent_byte, parent_byte, 0, 0])
        attributes = {
            "POSITION": document.accessor(flatten(positions), FLOAT, "VEC3", bounds=True),
            "NORMAL": document.accessor(flatten(normals), FLOAT, "VEC3"),
            "JOINTS_0": document.accessor(flatten(joints), UNSIGNED_BYTE, "VEC4"),
            "WEIGHTS_0": document.accessor(flatten(weights), UNSIGNED_BYTE, "VEC4", normalized=True),
        }
        primitives.append({"attributes": attributes, "material": material,
                           "indices": document.accessor(indices, UNSIGNED_SHORT, "SCALAR",
                                                        target=ELEMENT_ARRAY_BUFFER)})
    document.add("meshes", {"name": "Body", "primitives": primitives})

    positions, normals, uvs, indices = cube_geometry()
    document.add("meshes", {"name": "Torch", "primitives": [{
        "attributes": {"POSITION": document.accessor(flatten(positions), FLOAT, "VEC3", bounds=True),
                       "NORMAL": document.accessor(flatten(normals), FLOAT, "VEC3")},
        "indices": document.accessor(indices, UNSIGNED_SHORT, "SCALAR", target=ELEMENT_ARRAY_BUFFER),
        "material": 0}]})

    inverse_bind = []
    for name in skin_order:
        x, y, z = world[name]
        inverse_bind += [1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, -x, -y, -z, 1.0]
    document.add("skins", {"name": "Humanoid", "joints": [names.index(name) for name in skin_order],
                           "inverseBindMatrices": document.accessor(inverse_bind, FLOAT, "MAT4", target=None)})

    document.add("materials", {"name": "Skin", "pbrMetallicRoughness": {
        "baseColorFactor": [0.8, 0.55, 0.4, 1.0], "metallicFactor": 0.0, "roughnessFactor": 0.8}})
    document.add("materials", {"name": "Cloth", "pbrMetallicRoughness": {
        "baseColorFactor": [0.1, 0.25, 0.7, 1.0], "metallicFactor": 0.0, "roughnessFactor": 0.9}})

    document.add("nodes", {"name": "Armature", "children": [names.index("Hips"), body, spinner]})
    document.add("nodes", {"name": "Body", "mesh": 0, "skin": 0})
    document.add("nodes", {"name": "Torch", "mesh": 1, "translation": [-0.1, 0.0, 0.0], "scale": [0.05, 0.25, 0.05]})
    document.add("nodes", {"name": "Spinner", "mesh": 1, "translation": [0.0, 2.1, 0.0], "scale": [0.2, 0.05, 0.05]})
    gltf["scenes"] = [{"nodes": [armature]}]
    gltf["scene"] = 0

    # ---- Clips ----

    def rest(name: str) -> list[float]:
        parent = parent_of[name]
        return subtract(world[name], world[parent] if parent else (0.0, 0.0, 0.0))

    def animation(name: str, extras: dict | None = None) -> tuple[dict, list]:
        item = {"name": name, "samplers": [], "channels": []}
        if extras is not None:
            item["extras"] = extras
        times_of: dict = {}

        def channel(node: int, path: str, times: list, values: list, mode: str = "LINEAR",
                    component: int = FLOAT) -> None:
            key = tuple(times)
            if key not in times_of:
                times_of[key] = document.accessor(times, FLOAT, "SCALAR", bounds=True, target=None)
            kind = "VEC4" if path == "rotation" else "VEC3"
            data = flatten(values)
            if component == SHORT:
                data = [int(math.floor(v * 32767.0 + 0.5)) for v in data]
            sampler = {"input": times_of[key], "interpolation": mode,
                       "output": document.accessor(data, component, kind, normalized=component != FLOAT, target=None)}
            item["samplers"].append(sampler)
            item["channels"].append({"sampler": len(item["samplers"]) - 1, "target": {"node": node, "path": path}})

        document.add("animations", item)
        return item, channel

    x_axis, y_axis, z_axis = (1.0, 0.0, 0.0), (0.0, 1.0, 0.0), (0.0, 0.0, 1.0)

    def arm_down(side: int, swing: float) -> list[float]:
        # From the T-pose: down to the side (about Z), then swung about X.
        return quaternion_multiply(quaternion(x_axis, swing), quaternion(z_axis, -80.0 * side))

    # walk: one second per cycle, 1.2 m forward (+Z), root motion in the hips.
    times = sample_times(1.0, 17)
    _, channel = animation("walk", {"Events": [{"Time": 0.25, "Name": "FootstepL"},
                                                {"Time": 0.75, "Name": "FootstepR"}]})
    phase = [2.0 * math.pi * t for t in times]
    channel(names.index("Hips"), "translation", times,
            [[0.0, 1.0 + 0.03 * math.sin(2.0 * p), 1.2 * t] for t, p in zip(times, phase)])
    for side, suffix in ((1, "L"), (-1, "R")):
        channel(names.index("UpperLeg." + suffix), "rotation", times,
                [quaternion(x_axis, -30.0 * side * math.sin(p)) for p in phase])
        channel(names.index("LowerLeg." + suffix), "rotation", times,
                [quaternion(x_axis, 25.0 * (1.0 - math.cos(p + (0.0 if side > 0 else math.pi)))) for p in phase])
        channel(names.index("UpperArm." + suffix), "rotation", times,
                [arm_down(side, 25.0 * side * math.sin(p)) for p in phase])

    # idle: two seconds of breathing with cubic splines, and the spinner above the head turns once.
    times = sample_times(2.0, 5)
    _, channel = animation("idle")
    zero = [0.0, 0.0, 0.0, 0.0]
    channel(names.index("Chest"), "rotation", times,
            [v for t in times for v in (zero, quaternion(x_axis, 3.0 * math.sin(math.pi * t)), zero)], "CUBICSPLINE")
    channel(names.index("Head"), "translation", times,
            [v for t in times for v in ([0.0, 0.0, 0.0], [0.0, 0.1 + 0.01 * math.sin(math.pi * t), 0.0],
                                        [0.0, 0.0, 0.0])], "CUBICSPLINE")
    for side, suffix in ((1, "L"), (-1, "R")):
        channel(names.index("UpperArm." + suffix), "rotation", [0.0], [arm_down(side, 0.0)])
    channel(spinner, "rotation", times, [quaternion(y_axis, 180.0 * t) for t in times])

    # wave: the right arm only, rotations as normalized shorts; its event is in Rig.ganim.
    times = sample_times(1.0, 9)
    _, channel = animation("wave")
    channel(names.index("UpperArm.R"), "rotation", times, [quaternion(z_axis, -30.0)] * len(times), component=SHORT)
    channel(names.index("LowerArm.R"), "rotation", times,
            [quaternion(z_axis, -60.0 - 30.0 * math.sin(4.0 * math.pi * t)) for t in times], component=SHORT)
    channel(names.index("Hand.R"), "rotation", times,
            [quaternion(z_axis, -15.0 * math.sin(4.0 * math.pi * t)) for t in times], component=SHORT)

    # turn: one second, 1 m forward along +Z while turning 90 degrees to the left.
    times = sample_times(1.0, 5)
    _, channel = animation("turn")
    channel(names.index("Hips"), "translation", times, [[0.0, 1.0, t] for t in times])
    channel(names.index("Hips"), "rotation", times, [quaternion(y_axis, 90.0 * t) for t in times])

    # bow: an additive clip (relative to its first frame): the spine bends 20 degrees and returns.
    times = sample_times(1.0, 3)
    _, channel = animation("bow")
    channel(names.index("Spine"), "rotation", times,
            [quaternion(x_axis, 0.0), quaternion(x_axis, 20.0), quaternion(x_axis, 0.0)])

    document.finish(None)
    write_glb(document, output / "Rig.glb")
    sidecar = {"Clips": {"wave": {"Events": [{"Time": 0.5, "Name": "WavePeak"}]}}}
    (output / "Rig.ganim").write_text(json.dumps(sidecar, indent=2) + "\n", newline="\n")


def write_glb(document: Document, path: Path) -> None:
    content = document.text().encode("utf-8")
    while len(content) % 4 != 0:
        content += b" "
    binary = bytes(document.binary)
    glb = struct.pack("<III", 0x46546C67, 2, 12 + 8 + len(content) + 8 + len(binary))
    glb += struct.pack("<II", len(content), 0x4E4F534A) + content
    glb += struct.pack("<II", len(binary), 0x004E4942) + binary
    path.write_bytes(glb)


def embedded(output: Path) -> None:
    document = Document()
    gltf = document.json
    for z in (0.0, 1.0):
        positions, normals, uvs = quad(z)
        attributes = {"POSITION": document.accessor(flatten(positions), FLOAT, "VEC3", bounds=True),
                      "NORMAL": document.accessor(flatten(normals), FLOAT, "VEC3"),
                      "TEXCOORD_0": document.accessor(flatten(uvs), FLOAT, "VEC2")}
        indices = document.accessor([0, 1, 3, 0, 3, 2], UNSIGNED_SHORT, "SCALAR", target=ELEMENT_ARRAY_BUFFER)
        document.add("meshes", {"name": "Dup", "primitives": [
            {"attributes": attributes, "indices": indices, "material": 0}]})
    png = base64.b64encode(checker_png()).decode("ascii")
    document.add("images", {"uri": "data:image/png;base64," + png})
    document.add("textures", {"source": 0})
    document.add("materials", {"name": "Sticker", "pbrMetallicRoughness": {"baseColorTexture": {"index": 0}}})
    document.add("nodes", {"name": "First", "mesh": 0})
    document.add("nodes", {"name": "Second", "mesh": 1})
    gltf["scenes"] = [{"nodes": [0, 1]}]
    document.finish(None)
    gltf["buffers"][0]["uri"] = "data:application/octet-stream;base64," + base64.b64encode(
        bytes(document.binary)).decode("ascii")
    (output / "Embedded.gltf").write_text(document.text(), newline="\n")


def morph(output: Path) -> None:
    document = Document()
    gltf = document.json
    document.add("materials", {"name": "Clay", "pbrMetallicRoughness": {
        "baseColorFactor": [0.75, 0.45, 0.3, 1.0], "metallicFactor": 0.0, "roughnessFactor": 0.7}})

    # Face: a flat square of 8 x 8 cells with three targets: a bulge with normals, a stretch of positions only and a
    # pull of one corner, stored sparsely.
    cells = 8
    positions, normals, bulge, bulge_normals, wide = [], [], [], [], []
    corner_indices, corner_values = [], []
    for row in range(cells + 1):
        for column in range(cells + 1):
            x, y = column / cells - 0.5, row / cells - 0.5
            positions.append([x, y, 0.0])
            normals.append([0.0, 0.0, 1.0])
            height, slope_x, slope_y = 0.0, 0.0, 0.0
            if abs(x) < 0.5 and abs(y) < 0.5:
                height = 0.3 * math.cos(math.pi * x) * math.cos(math.pi * y)
                slope_x = -0.3 * math.pi * math.sin(math.pi * x) * math.cos(math.pi * y)
                slope_y = -0.3 * math.pi * math.cos(math.pi * x) * math.sin(math.pi * y)
            bulge.append([0.0, 0.0, height])
            bulge_normals.append(subtract(normalized([-slope_x, -slope_y, 1.0]), (0.0, 0.0, 1.0)))
            wide.append([0.5 * x, 0.0, 0.0])
            if x > 0.2 and y > 0.2:
                corner_indices.append(len(positions) - 1)
                share = (x - 0.2) * (y - 0.2) / 0.09
                corner_values += [0.3 * share, 0.3 * share, 0.0]
    indices = []
    for row in range(cells):
        for column in range(cells):
            a = row * (cells + 1) + column
            b, c, d = a + 1, a + cells + 2, a + cells + 1
            indices += [a, b, c, a, c, d]

    def vec3(values: list, bounds: bool = True) -> int:
        return document.accessor(flatten(values), FLOAT, "VEC3", bounds=bounds)

    document.add("meshes", {"name": "Face", "extras": {"targetNames": ["Bulge", "Wide", "Corner"]},
                            "weights": [0.0, 0.0, 0.0], "primitives": [{
        "attributes": {"POSITION": vec3(positions), "NORMAL": vec3(normals)},
        "indices": document.accessor(indices, UNSIGNED_SHORT, "SCALAR", target=ELEMENT_ARRAY_BUFFER),
        "material": 0,
        "targets": [{"POSITION": vec3(bulge), "NORMAL": vec3(bulge_normals)}, {"POSITION": vec3(wide)},
                    {"POSITION": document.sparse_accessor(len(positions), corner_indices, corner_values)}]}]})

    # Pillar: a skinned column of two joints whose middle one target swells.
    points, point_normals, triangles, along = segment_geometry((-1.5, 0.0, 0.0), (-1.5, 1.6, 0.0), 0.15, 8)
    joints, weights, swell = [], [], []
    for point, normal, t in zip(points, point_normals, along):
        tip = min(1.0, max(0.0, (t - 0.25) * 2.0))
        tip_byte = int(tip * 255.0 + 0.5)
        joints.append([0, 1 if tip_byte else 0, 0, 0])
        weights.append([255 - tip_byte, tip_byte, 0, 0])
        share = math.sin(math.pi * t)
        swell.append([(point[0] + 1.5) * share, 0.0, point[2] * share])
    document.add("meshes", {"name": "Pillar", "extras": {"targetNames": ["Swell"]}, "primitives": [{
        "attributes": {"POSITION": vec3(points), "NORMAL": vec3(point_normals),
                       "JOINTS_0": document.accessor(flatten(joints), UNSIGNED_BYTE, "VEC4"),
                       "WEIGHTS_0": document.accessor(flatten(weights), UNSIGNED_BYTE, "VEC4", normalized=True)},
        "indices": document.accessor(triangles, UNSIGNED_SHORT, "SCALAR", target=ELEMENT_ARRAY_BUFFER),
        "material": 0,
        "targets": [{"POSITION": vec3(swell)}]}]})

    inverse_bind = []
    for x, y in ((-1.5, 0.0), (-1.5, 0.8)):
        inverse_bind += [1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, -x, -y, 0.0, 1.0]
    document.add("skins", {"joints": [3, 4],
                           "inverseBindMatrices": document.accessor(inverse_bind, FLOAT, "MAT4", target=None)})

    document.add("nodes", {"name": "Face", "mesh": 0})
    document.add("nodes", {"name": "Twin", "mesh": 0, "weights": [1.0, 0.0, 0.0], "translation": [1.5, 0.0, 0.0]})
    document.add("nodes", {"name": "Frame", "children": [3, 5]})
    document.add("nodes", {"name": "Root", "translation": [-1.5, 0.0, 0.0], "children": [4]})
    document.add("nodes", {"name": "Tip", "translation": [0.0, 0.8, 0.0]})
    document.add("nodes", {"name": "Pillar", "mesh": 1, "skin": 0})
    gltf["scenes"] = [{"nodes": [0, 1, 2]}]
    gltf["scene"] = 0

    def animation(name: str, channels: list) -> None:
        item = {"name": name, "samplers": [], "channels": []}
        for node, path, times, values, mode in channels:
            kind = "VEC4" if path == "rotation" else "SCALAR"
            item["samplers"].append({
                "input": document.accessor(times, FLOAT, "SCALAR", bounds=True, target=None), "interpolation": mode,
                "output": document.accessor(flatten(values), FLOAT, kind, target=None)})
            item["channels"].append({"sampler": len(item["samplers"]) - 1, "target": {"node": node, "path": path}})
        document.add("animations", item)

    times = [0.0, 0.5, 1.0]
    keys = [[0.0, 0.0, 0.0], [1.0, 0.0, 0.5], [0.0, 0.0, 0.0]]
    animation("smile", [(0, "weights", times, keys, "LINEAR")])
    animation("jump", [(0, "weights", times, keys, "STEP")])
    zero = [0.0, 0.0, 0.0]
    animation("ease", [(0, "weights", times, [part for key in keys for part in (zero, key, zero)], "CUBICSPLINE")])
    z_axis = (0.0, 0.0, 1.0)
    animation("bend", [(4, "rotation", times, [quaternion(z_axis, a) for a in (0.0, 60.0, 0.0)], "LINEAR"),
                       (5, "weights", times, [[0.0], [1.0], [0.0]], "LINEAR")])

    document.finish(None)
    write_glb(document, output / "Morph.glb")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--output", type=Path, default=REPO_ROOT / "GambitTests" / "Assets" / "Models",
                        help="directory for the generated files")
    arguments = parser.parse_args()
    arguments.output.mkdir(parents=True, exist_ok=True)
    textured_cube(arguments.output)
    shapes(arguments.output)
    embedded(arguments.output)
    rig(arguments.output)
    morph(arguments.output)
    print(f"gen_test_gltf: wrote the test models to {arguments.output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
