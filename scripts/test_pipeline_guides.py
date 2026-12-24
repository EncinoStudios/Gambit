"""Runs the scripts and commands of docs/pipeline against stand-ins for Blender and Maya, which no test can run.

    python3 -m unittest discover -s scripts -p "test_*.py"

A stand-in knows the options that the guide's sources list and does what the tool's documentation says, no more: these
tests find mistakes in the guides' own logic, not in what they believe about the tools.
"""

from __future__ import annotations

import json
import re
import shlex
import struct
import subprocess
import sys
import tempfile
import types
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

REPO_ROOT = Path(__file__).resolve().parent.parent
FRAMES = range(1, 5)
CORNERS = [(0.0, 0.0, 0.0), (1.0, 0.0, 0.0), (0.0, 1.0, 0.0)]
GLTF_OPTIONS = {"filepath", "use_selection", "export_apply", "export_animations"}
OBJ_OPTIONS = {"filepath", "export_selected_objects", "apply_modifiers", "export_animation", "start_frame", "end_frame"}


def blocks(guide: str, language: str) -> list[str]:
    text = (REPO_ROOT / "docs/pipeline" / guide).read_text(encoding="utf-8")
    return re.findall(rf"^```{language}\n(.*?)^```$", text, re.MULTILINE | re.DOTALL)


def pose(frame: int, scale: float = 1.0) -> list:
    """The triangle at a frame: it rises by a tenth per frame, and frame 0 is the rest pose."""
    return [(scale * x, scale * y, scale * 0.1 * frame) for x, y, _ in CORNERS]


def write_obj(path: Path, positions: list) -> None:
    path.write_text("".join(f"v {x} {y} {z}\n" for x, y, z in positions) + "f 1 2 3\n", encoding="utf-8")


def write_glb(path: Path) -> None:
    binary = b"".join(struct.pack("<3f", *corner) for corner in CORNERS) + struct.pack("<3I", 0, 1, 2)
    document = json.dumps({
        "asset": {"version": "2.0"}, "buffers": [{"byteLength": len(binary)}],
        "bufferViews": [{"buffer": 0, "byteLength": 36}, {"buffer": 0, "byteOffset": 36, "byteLength": 12}],
        "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3"},
                      {"bufferView": 1, "componentType": 5125, "count": 3, "type": "SCALAR"}],
        "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "indices": 1}]}]}).encode()
    document += b" " * (-len(document) % 4)
    size = 28 + len(document) + len(binary)
    path.write_bytes(struct.pack("<4sII", b"glTF", 2, size) + struct.pack("<I4s", len(document), b"JSON") + document
                     + struct.pack("<I4s", len(binary), b"BIN\0") + binary)


class Cloth:
    """As much of a Blender object with a cloth modifier as the scripts use."""

    def __init__(self, scene: SimpleNamespace) -> None:
        self.scene = scene
        self.modifiers = ["Cloth"]
        self.keys: list | None = None
        self.weights: dict[tuple[str, int], float] = {}
        self.action = SimpleNamespace(name="KeyAction")
        self.data = self

    def copy(self) -> Cloth:
        return Cloth(self.scene)

    @property
    def shape_keys(self) -> SimpleNamespace:
        return SimpleNamespace(animation_data=SimpleNamespace(action=self.action))

    def animation_data_clear(self) -> None:
        self.weights.clear()

    def shape_key_clear(self) -> None:
        self.keys = []

    def shape_key_add(self, name: str, from_mix: bool) -> SimpleNamespace:
        assert self.keys is not None and not from_mix
        key = SimpleNamespace(name=name, value=0.0, data=[SimpleNamespace(co=corner) for corner in CORNERS])

        def insert(path: str, frame: int) -> None:
            self.weights[name, frame] = getattr(key, path)

        key.keyframe_insert = insert
        self.keys.append(key)
        return key

    def evaluated_get(self, _graph: object) -> SimpleNamespace:
        vertices = [SimpleNamespace(co=position) for position in pose(self.scene.current if self.modifiers else 0)]
        return SimpleNamespace(to_mesh=lambda: SimpleNamespace(vertices=vertices), to_mesh_clear=lambda: None)


class GuideTests(unittest.TestCase):
    def setUp(self) -> None:
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.folder = Path(directory.name) / "export"
        self.scene = SimpleNamespace(frame_start=FRAMES[0], frame_end=FRAMES[-1], current=0)
        self.linked: list[Cloth] = []
        self.scene.collection = SimpleNamespace(objects=SimpleNamespace(link=self.linked.append))
        self.scene.frame_set = lambda frame: setattr(self.scene, "current", frame)

    def export_gltf(self, **options: object) -> None:
        self.assertLessEqual(options.keys(), GLTF_OPTIONS)
        self.assertFalse(options["export_apply"])
        write_glb(Path(str(options["filepath"])))

    def export_obj(self, **options: object) -> None:
        self.assertLessEqual(options.keys(), OBJ_OPTIONS)
        path = Path(str(options["filepath"]))
        if not options.get("export_animation", False):
            write_obj(path, pose(self.scene.current if options.get("apply_modifiers", True) else 0))
            return
        for frame in range(options["start_frame"], options["end_frame"] + 1):
            write_obj(path.with_name(f"{path.stem}{frame:04d}.obj"), pose(frame))

    def run_script(self, script: str, modules: dict[str, types.ModuleType]) -> None:
        with mock.patch.dict(sys.modules, modules):
            exec(compile(script, "guide", "exec"), {"__name__": "__main__"})  # the repository's own guide

    def run_blender(self, script: str) -> None:
        bpy = types.ModuleType("bpy")
        bpy.context = SimpleNamespace(
            scene=self.scene, object=Cloth(self.scene), evaluated_depsgraph_get=lambda: None)
        bpy.path = SimpleNamespace(abspath=lambda path: str(self.folder.parent / path.removeprefix("//")))
        bpy.ops = SimpleNamespace(export_scene=SimpleNamespace(gltf=self.export_gltf),
                                  wm=SimpleNamespace(obj_export=self.export_obj))
        self.run_script(script, {"bpy": bpy})

    def convert(self, command: str) -> None:
        """Runs a guide's command where the files are and expects one cache frame per scene frame."""
        arguments = shlex.split(command)
        self.assertEqual(arguments[:2], ["python3", "tools/gvcache.py"])
        frames = sorted(self.folder.glob(arguments.pop()))
        self.assertEqual(len(frames), len(FRAMES))
        result = subprocess.run(
            [sys.executable, "-B", "-I", str(REPO_ROOT / "tools/gvcache.py"), *arguments[2:], *map(str, frames)],
            cwd=self.folder, capture_output=True, text=True, check=False)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn(f"Wrote {len(FRAMES)} frames of 3 vertices to Flag.gvcache", result.stdout)

    def test_blender_exports_what_a_vertex_cache_needs(self) -> None:
        self.run_blender(blocks("Blender.md", "python")[0])
        self.convert(blocks("Blender.md", "sh")[0])

    def test_blender_makes_a_shape_key_per_frame(self) -> None:
        script = blocks("Blender.md", "python")[1]
        for loop in (True, False):
            with self.subTest(loop=loop):
                self.linked.clear()
                self.assertEqual(script.count("loop = True"), 1)
                self.run_blender(script.replace("loop = True", f"loop = {loop}"))
                target, = self.linked
                self.assertEqual([key.name for key in target.keys], ["Basis", *(f"Frame {frame}" for frame in FRAMES)])
                for frame, key in zip(FRAMES, target.keys[1:], strict=True):
                    self.assertEqual([point.co for point in key.data], pose(frame))
                # At every key frame one shape alone, from the first frame on; a loop ends where it began.
                times = sorted({at for _, at in target.weights})
                self.assertEqual(times, list(range(FRAMES[0], FRAMES[-1] + 1 + loop)))
                for at in times:
                    shown = [name for (name, frame), weight in target.weights.items() if frame == at and weight == 1.0]
                    self.assertEqual(shown, [f"Frame {at if at in FRAMES else FRAMES[0]}"])
                    self.assertEqual(sum(weight for (_, frame), weight in target.weights.items() if frame == at), 1.0)

    def test_maya_exports_a_file_per_frame(self) -> None:
        cmds = types.ModuleType("maya.cmds")
        cmds.workspace = lambda q, rootDirectory: str(self.folder.parent)
        cmds.loadPlugin = lambda name, quiet: None
        cmds.playbackOptions = lambda q, minTime=False, maxTime=False: float(FRAMES[0] if minTime else FRAMES[-1])
        cmds.currentTime = self.scene.frame_set
        # In centimetres, as Maya has it; the guide's command makes metres of them.
        cmds.file = lambda path, **_: write_obj(Path(path), pose(self.scene.current, 100.0))
        maya = types.ModuleType("maya")
        maya.cmds = cmds
        self.run_script(blocks("Maya.md", "python")[0], {"maya": maya, "maya.cmds": cmds})
        write_glb(self.folder / "Flag.glb")
        write_obj(self.folder / "rest.obj", pose(0, 100.0))
        self.convert(blocks("Maya.md", "sh")[0])

    def test_other_commands_convert_too(self) -> None:
        (self.folder / "frames").mkdir(parents=True)
        write_glb(self.folder / "Flag.glb")
        write_obj(self.folder / "rest.obj", pose(0))
        for frame in FRAMES:
            write_obj(self.folder / f"frames/{frame:04d}.obj", pose(frame))
        for guide in ("Houdini.md", "README.md"):
            commands = [line for block in blocks(guide, "sh") for line in block.splitlines() if "gvcache.py" in line]
            self.assertTrue(commands)
            for command in commands:
                with self.subTest(guide=guide):
                    self.convert(command)


if __name__ == "__main__":
    unittest.main()
