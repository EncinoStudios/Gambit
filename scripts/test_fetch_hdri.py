"""Unit tests of scripts/fetch_hdri.py. They use no network: the downloads are stand-ins.

    python3 -m unittest discover -s scripts -p "test_*.py"
"""

from __future__ import annotations

import hashlib
import json
import tempfile
import unittest
from pathlib import Path

import fetch_hdri

CONTENT = b"#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n"
FILE_URL = "https://dl.polyhaven.org/file/ph-assets/HDRIs/hdr/1k/sky_1k.hdr"


def listing(url: str = FILE_URL, content: bytes = CONTENT) -> bytes:
    entry = {"url": url, "size": len(content), "md5": hashlib.md5(content).hexdigest()}
    return json.dumps({"hdri": {"1k": {"hdr": entry}}}).encode()


def serve(files: dict[str, bytes]):
    def get(url: str, limit: int) -> bytes:
        if url not in files:
            raise fetch_hdri.FetchError(f"cannot download {url}: 404")
        return files[url][:limit]

    return get


class FetchTests(unittest.TestCase):
    def setUp(self) -> None:
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.output = Path(directory.name) / "Environments"

    def fetch(self, files: dict[str, bytes], name: str = "sky", resolution: str = "1k") -> Path:
        return fetch_hdri.fetch(name, resolution, self.output, serve(files))

    def test_downloads_the_listed_file(self) -> None:
        target = self.fetch({fetch_hdri.API_URL + "sky": listing(), FILE_URL: CONTENT})
        self.assertEqual(target, self.output / "sky_1k.hdr")
        self.assertEqual(target.read_bytes(), CONTENT)
        self.assertEqual(list(self.output.iterdir()), [target])

    def test_refuses_damaged_and_foreign_files(self) -> None:
        api = fetch_hdri.API_URL + "sky"
        cases = {
            "did not arrive intact": {api: listing(), FILE_URL: CONTENT[:-1] + b"?"},
            "not a Poly Haven file server": {api: listing("https://example.com/sky.hdr")},
            "not a Radiance": {api: listing(content=b"hello"), FILE_URL: b"hello"},
            "has no 1k .hdr file": {api: b'{"Diffuse": {}}'},
            "404": {},
        }
        for message, files in cases.items():
            with self.subTest(message), self.assertRaisesRegex(fetch_hdri.FetchError, message):
                self.fetch(files)
        self.assertFalse(self.output.exists())

    def test_refuses_names_and_resolutions_it_does_not_know(self) -> None:
        for name in ("../sky", "Sky", "", "a/b"):
            with self.subTest(name), self.assertRaises(fetch_hdri.FetchError):
                self.fetch({}, name)
        with self.assertRaises(fetch_hdri.FetchError):
            self.fetch({}, resolution="16k")

    def test_command_line_reports_failures(self) -> None:
        self.assertEqual(fetch_hdri.main(["Not A Name", "--output", str(self.output)]), 1)


if __name__ == "__main__":
    unittest.main()
