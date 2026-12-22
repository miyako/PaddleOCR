#!/usr/bin/env python3
"""Download the pinned PP-OCRv6 models from Hugging Face and write models.json.

Every file is addressed by commit and checked against the size and SHA-256 in
cli/deps/upstream.json. This is a build step: the shipped component never
downloads anything. Output is deterministic, so repeated runs are no-ops.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import sys
import tempfile
import time
import urllib.error
import urllib.request

import yaml

ROOT = Path(__file__).resolve().parents[1]
RUNTIME_FILES = ("inference.json", "inference.pdiparams")


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def write_atomic(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as stream:
        stream.write(data)
    os.chmod(stream.name, 0o644)
    os.replace(stream.name, path)


def download(url, size):
    for attempt in range(4):
        try:
            with urllib.request.urlopen(url, timeout=60) as response:
                return response.read(size + 1)
        except (urllib.error.URLError, TimeoutError, ConnectionError):
            if attempt == 3:
                raise
            time.sleep(2 ** attempt)


def obtain(entry, item, cache):
    """Return verified bytes from the cache or from Hugging Face."""
    path = cache / item["sha256"]
    if path.is_file():
        data = path.read_bytes()
        if sha256(data) == item["sha256"]:
            return data
    url = f"https://huggingface.co/{entry['repository']}/resolve/{entry['revision']}/{item['name']}"
    print(f"download {entry['repository']} {item['name']} ({item['size']} bytes)", file=sys.stderr)
    data = download(url, item["size"])
    if len(data) != item["size"] or sha256(data) != item["sha256"]:
        raise ValueError(f"{url}: content does not match its pinned size and SHA-256")
    write_atomic(path, data)
    return data


def dictionary(config):
    """The recognizer's alphabet, one entry per line, in class order."""
    characters = yaml.load(config, Loader=yaml.CSafeLoader if yaml.__with_libyaml__ else yaml.SafeLoader)[
        "PostProcess"]["character_dict"]
    if not all(isinstance(item, str) and item and "\n" not in item for item in characters):
        raise ValueError("unexpected recognizer dictionary entry")
    return ("\n".join(characters) + "\n").encode()


def install(entry, root, cache):
    contents = {item["name"]: obtain(entry, item, cache) for item in entry["files"]}
    outputs = {name: contents[name] for name in RUNTIME_FILES}
    if entry["path"].endswith("/rec"):
        outputs["dict.txt"] = dictionary(contents["inference.yml"])
    inventory = []
    for name, data in outputs.items():
        target = root / entry["path"] / name
        if not target.is_file() or target.read_bytes() != data:
            write_atomic(target, data)
        inventory.append({"path": f"{entry['path']}/{name}", "size": len(data), "sha256": sha256(data)})
    return inventory


def fetch(root=ROOT, destination=None, tiers=None):
    upstream = json.loads((root / "cli/deps/upstream.json").read_text())
    name = json.loads((root / "template.json").read_text())["repository"]
    destination = destination or root / "component" / name / "Resources/models"
    cache = Path(os.environ.get("PADDLE_OCR_MODEL_CACHE", root / "build/model-cache"))
    models = []
    for model in upstream["models"]:
        if tiers and model["tier"] not in tiers:
            continue
        files = install(model["detector"], destination, cache) + install(model["recognizer"], destination, cache)
        models.append({"tier": model["tier"], "detector": model["detector"]["path"],
                       "recognizer": model["recognizer"]["path"], "languages": model["languages"], "files": files})
    manifest = {"schema": 1, "models": models,
                "orientation": {"path": upstream["orientation"]["path"],
                                "files": install(upstream["orientation"], destination, cache)}}
    write_atomic(destination / "models.json", (json.dumps(manifest, indent=2, ensure_ascii=False) + "\n").encode())
    return destination


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=ROOT)
    parser.add_argument("--destination", type=Path, help="default: the component's Resources/models")
    parser.add_argument("--tier", action="append", choices=("tiny", "small", "medium"))
    arguments = parser.parse_args()
    print(fetch(arguments.root.resolve(), arguments.destination, arguments.tier))


if __name__ == "__main__":
    main()
