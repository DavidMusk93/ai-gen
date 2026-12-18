"""Shared source identity for cross-engine suite receipts."""

from __future__ import annotations

import hashlib
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SOURCE_GLOBS = (
    "include/*.h",
    "src/*.c",
    "scripts/*.py",
    "tests/*.c",
    "tests/*.py",
    "Makefile",
)


def sha_file(path: Path) -> str:
    digest = hashlib.sha256()
    with Path(path).open("rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def repository_identity(root: Path = ROOT) -> dict:
    root = Path(root)
    paths = sorted({path for pattern in SOURCE_GLOBS for path in root.glob(pattern)})
    files = {str(path.relative_to(root)): sha_file(path) for path in paths}
    manifest = "\n".join(f"{name} {digest}" for name, digest in sorted(files.items()))
    try:
        head = subprocess.check_output(
            ["git", "rev-parse", "HEAD"], cwd=root, text=True
        ).strip()
    except (OSError, subprocess.CalledProcessError):
        head = "unknown"
    return {
        "git_head": head,
        "repo_digest": hashlib.sha256(manifest.encode()).hexdigest(),
        "files_sha256": files,
    }
