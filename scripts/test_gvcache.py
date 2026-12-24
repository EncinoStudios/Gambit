"""Unit tests of tools/gvcache.py and of the test files that tools/gen_test_vertex_cache.py makes with it.

    python3 -m unittest discover -s scripts -p "test_*.py"
"""

from __future__ import annotations

import json
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
ASSETS = REPO_ROOT / "GambitTests/Assets/VertexCache"


class VertexCacheTests(unittest.TestCase):
    def setUp(self) -> None:
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.directory = Path(directory.name)
        self.output = self.directory / "Out.gvcache"

    def run_tool(self, mesh: Path, rest: Path, frames: list[Path], *more: str) -> subprocess.CompletedProcess:
        return subprocess.run(
            [sys.executable, "-B", "-I", str(REPO_ROOT / "tools/gvcache.py"), "--mesh", str(mesh), "--rest", str(rest),
             "--rate", "2", "--output", str(self.output), *more, *map(str, frames)],
            capture_output=True, text=True, check=False)

    def write(self, name: str, text: str) -> Path:
        path = self.directory / name
        path.write_text(text, encoding="utf-8")
        return path

    def obj(self, name: str, positions: list) -> Path:
        return self.write(name, "".join(f"v {x} {y} {z}\n" for x, y, z in positions))

    def gltf(self, name: str, positions: list, indices: list, **accessor: object) -> Path:
        """A triangle mesh whose positions are `positions`; `accessor` changes their accessor."""
        vertices = b"".join(struct.pack("<3f", *position) for position in positions)
        (self.directory / f"{name}.bin").write_bytes(vertices + struct.pack(f"<{len(indices)}H", *indices))
        positions_accessor = {"bufferView": 0, "componentType": 5126, "count": len(positions), "type": "VEC3"}
        positions_accessor.update(accessor)
        return self.write(name, json.dumps({
            "asset": {"version": "2.0"},
            "buffers": [{"uri": f"{name}.bin", "byteLength": len(vertices) + 2 * len(indices)}],
            "bufferViews": [{"buffer": 0, "byteLength": len(vertices)},
                            {"buffer": 0, "byteOffset": len(vertices), "byteLength": 2 * len(indices)}],
            "accessors": [positions_accessor,
                          {"bufferView": 1, "componentType": 5123, "count": len(indices), "type": "SCALAR"}],
            "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "indices": 1}]}]}))

    def refused(self, result: subprocess.CompletedProcess, *expected: str) -> None:
        """An error of one line that says what is wrong with which file, and nothing written."""
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertEqual(len(result.stderr.splitlines()), 1, result.stderr)
        for text in expected:
            self.assertIn(text, result.stderr)
        self.assertFalse(self.output.exists())

    def test_makes_the_checked_in_cache(self) -> None:
        # The engine's tests read that file, so it has to be what the tool writes today.
        result = self.run_tool(ASSETS / "Square.gltf", ASSETS / "rest.obj", sorted(ASSETS.glob("frame_*.obj")),
                               "--scale", "0.01", "--up", "z")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.output.read_bytes(), (ASSETS / "Square.gvcache").read_bytes())

    def test_refuses_meshes_it_cannot_read(self) -> None:
        corners = [(0, 0, 0), (1, 0, 0), (0, 1, 0)]
        rest = self.obj("rest.obj", corners)
        for mesh, expected in (
                (self.write("text.gltf", "hello"), "not a valid glTF"),
                (self.write("list.gltf", "[1]"), "not a valid glTF"),
                (self.gltf("index.gltf", corners, [0, 1, 9]), "an index is beyond the vertices"),
                (self.gltf("long.gltf", corners, [0, 1, 2], count=1000), "not a valid glTF"),
                (self.gltf("short.gltf", corners, [0, 1, 2], componentType=5122), "quantized"),
                (self.gltf("sparse.gltf", corners, [0, 1, 2], sparse={}), "sparse"),
                (self.directory / "none.gltf", "No such file")):
            with self.subTest(mesh=mesh.name):
                self.refused(self.run_tool(mesh, rest, [rest]), mesh.name, expected)

    def test_refuses_frames_it_cannot_use(self) -> None:
        corners = [(0, 0, 0), (1, 0, 0), (0, 1, 0)]
        mesh = self.gltf("mesh.gltf", corners, [0, 1, 2])
        rest = self.obj("rest.obj", corners)
        for frame, expected in (
                (self.obj("few.obj", corners[:2]), "2 vertices, and the rest pose has 3"),
                (self.write("two.obj", "v 1 2\n"), "line 1 is no vertex"),
                (self.write("words.obj", "# a\nv a b c\n"), "line 2 is no vertex"),
                (self.obj("nan.obj", [(0, 0, "nan"), *corners[1:]]), "not finite"),
                (self.obj("far.obj", [(5e6, 0, 0), *corners[1:]]), "beyond a million"),
                (self.write("empty.obj", ""), "no vertices")):
            with self.subTest(frame=frame.name):
                self.refused(self.run_tool(mesh, rest, [rest, frame]), frame.name, expected)
        self.refused(self.run_tool(mesh, self.obj("cm.obj", [(100 * x, 100 * y, 0) for x, y, _ in corners]), [rest]),
                     "check --scale")
        self.refused(self.run_tool(mesh, rest, [rest], "--scale", "nan"), "--scale")

    def test_refuses_vertices_that_cannot_be_told_apart(self) -> None:
        # Two triangles that touch in the rest pose without being one: the glTF file does not say whose vertex is whose.
        corners = [(0, 0, 0), (1, 0, 0), (0, 1, 0)]
        mesh = self.gltf("mesh.gltf", corners + corners, [0, 1, 2, 3, 4, 5])
        rest = self.obj("rest.obj", corners + corners)
        together = self.obj("together.obj", [(x, y, 1) for x, y, _ in corners + corners])
        apart = self.obj("apart.obj", corners + [(x, y, 1) for x, y, _ in corners])
        self.refused(self.run_tool(mesh, rest, [together, apart]), "apart.obj", "vertices 1 and 4")
        result = self.run_tool(mesh, rest, [rest, together])
        self.assertEqual(result.returncode, 0, result.stderr)


if __name__ == "__main__":
    unittest.main()
