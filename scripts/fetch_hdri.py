#!/usr/bin/env python3
"""Downloads a CC0 HDRI from Poly Haven (D-080) through its public API.

    python3 scripts/fetch_hdri.py <polyhaven_name> [--res 1k|2k|4k] [--output <directory>]

The file is checked against the size and MD5 the API states before it is put into place. Powered by Poly Haven
(https://polyhaven.com): the API's terms require a user agent naming the program and a visible credit.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import sys
import tempfile
import urllib.error
import urllib.parse
import urllib.request
from collections.abc import Callable
from pathlib import Path

API_URL = "https://api.polyhaven.com/files/"
USER_AGENT = "gambit-engine-fetch-hdri/1.0"
RESOLUTIONS = ("1k", "2k", "4k")
NAME_PATTERN = re.compile(r"[a-z0-9_]+")
# The hosts Poly Haven serves files from.
DOWNLOAD_HOSTS = ("dl.polyhaven.org",)
MAX_LISTING_BYTES = 4 * 1024 * 1024
MAX_FILE_BYTES = 256 * 1024 * 1024
TIMEOUT_SECONDS = 60
DEFAULT_OUTPUT = Path(__file__).resolve().parent.parent / "Projects" / "Shared" / "Environments"


class FetchError(Exception):
    """A download that cannot be completed; the message says why."""


def download(url: str, limit: int) -> bytes:
    """The body of `url`, at most `limit` bytes."""
    request = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    try:
        with urllib.request.urlopen(request, timeout=TIMEOUT_SECONDS) as response:
            body = response.read(limit + 1)
    except (urllib.error.URLError, OSError) as error:
        raise FetchError(f"cannot download {url}: {error}") from error
    if len(body) > limit:
        raise FetchError(f"{url} is larger than {limit} bytes")
    return body


def find_file(listing: bytes, name: str, resolution: str) -> tuple[str, int, str]:
    """The URL, size and MD5 of the .hdr of `resolution` in the API's file listing of an asset."""
    try:
        files = json.loads(listing)["hdri"]
        entry = files[resolution]["hdr"]
        url, size, md5 = str(entry["url"]), int(entry["size"]), str(entry["md5"]).lower()
    except (ValueError, KeyError, TypeError) as error:
        raise FetchError(f"'{name}' has no {resolution} .hdr file (is it an HDRI?)") from error
    address = urllib.parse.urlsplit(url)
    if address.scheme != "https" or address.hostname not in DOWNLOAD_HOSTS:
        raise FetchError(f"refusing to download from {url}: not a Poly Haven file server")
    if not 0 < size <= MAX_FILE_BYTES:
        raise FetchError(f"the listing states an unusable size of {size} bytes")
    return url, size, md5


def fetch(name: str, resolution: str, output: Path, get: Callable[[str, int], bytes] = download) -> Path:
    """Downloads the HDRI into `output` and returns its path."""
    if not NAME_PATTERN.fullmatch(name):
        raise FetchError(f"'{name}' is not a Poly Haven asset name (lower case letters, digits and underscores)")
    if resolution not in RESOLUTIONS:
        raise FetchError(f"the resolution must be one of {', '.join(RESOLUTIONS)}")
    url, size, md5 = find_file(get(API_URL + name, MAX_LISTING_BYTES), name, resolution)
    data = get(url, size)
    if len(data) != size or hashlib.md5(data, usedforsecurity=False).hexdigest() != md5:
        raise FetchError(f"{url} did not arrive intact (size or MD5 differ from the listing)")
    if not data.startswith(b"#?"):
        raise FetchError(f"{url} is not a Radiance .hdr file")
    target = output / f"{name}_{resolution}.hdr"
    output.mkdir(parents=True, exist_ok=True)
    # Written beside the target and renamed: no half-written asset is ever seen.
    handle, temporary = tempfile.mkstemp(dir=output, suffix=".part")
    try:
        with os.fdopen(handle, "wb") as file:
            file.write(data)
        os.replace(temporary, target)
    finally:
        Path(temporary).unlink(missing_ok=True)
    return target


def main(arguments: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Download a CC0 HDRI from Poly Haven.")
    parser.add_argument("name", help="the asset's name, as in polyhaven.com/a/<name>")
    parser.add_argument("--res", choices=RESOLUTIONS, default="1k", help="resolution (default: 1k)")
    parser.add_argument("--output", type=Path, default=DEFAULT_OUTPUT, help="directory (default: the shared one)")
    options = parser.parse_args(arguments)
    try:
        target = fetch(options.name, options.res, options.output)
    except (FetchError, OSError) as error:
        print(f"fetch_hdri: FAILED: {error}", file=sys.stderr)
        return 1
    print(f"fetch_hdri: OK {target} (Powered by Poly Haven, CC0: https://polyhaven.com/a/{options.name})")
    print("fetch_hdri: a committed file needs a line in ATTRIBUTION.md (D-080)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
