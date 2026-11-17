#!/usr/bin/env python3
"""Reject proprietary game files from the Git index before a commit/export."""
from __future__ import annotations

import argparse
import hashlib
from pathlib import Path, PurePosixPath
import subprocess
import sys


BLOCKED_ROOTS = {"wrc 4", "wrc4", "game", "game-files", "generated", "build", "out"}
BLOCKED_SUFFIXES = {".exe", ".dll", ".mix", ".bik", ".wmv", ".xwm", ".nfs", ".pssg",
                    ".ipa", ".nro", ".nso", ".elf", ".dylib", ".so", ".o", ".a"}


def git(repo: Path, *args: str) -> bytes:
    return subprocess.check_output(["git", "-c", "core.fsmonitor=false", "-C", str(repo), *args],
                                   stderr=subprocess.PIPE)


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for block in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def staged_files(repo: Path):
    records = git(repo, "ls-files", "--stage", "-z")
    for record in records.split(b"\0"):
        if not record:
            continue
        metadata, raw_path = record.split(b"\t", 1)
        mode, oid, stage = metadata.decode("ascii").split()
        yield mode, oid, int(stage), raw_path.decode("utf-8", "surrogateescape")


def read_blobs(repo: Path, oids):
    """One Git process reads index objects; working-tree bytes are never used."""
    oids = list(dict.fromkeys(oids))
    if not oids:
        return {}
    output = subprocess.check_output(
        ["git", "-c", "core.fsmonitor=false", "-C", str(repo), "cat-file", "--batch"],
        input="".join(oid + "\n" for oid in oids).encode("ascii"), stderr=subprocess.PIPE)
    blobs, pos = {}, 0
    for expected in oids:
        end = output.index(b"\n", pos)
        fields = output[pos:end].decode("ascii").split()
        if len(fields) != 3 or fields[:2] != [expected, "blob"]:
            raise ValueError("Git returned an unavailable or non-blob index object")
        size = int(fields[2])
        pos = end + 1
        if pos + size >= len(output) or output[pos + size] != 10:
            raise ValueError("Git returned truncated blob content")
        blobs[expected] = output[pos:pos + size]
        pos += size + 1
    return blobs


def audit(repo: Path, game: Path):
    violations = []
    blobs = {}
    files = list(staged_files(repo))
    contents = read_blobs(repo, [oid for mode, oid, stage, _ in files if not stage and mode != "160000"])
    for mode, oid, stage, name in files:
        if stage:
            violations.append((name, "unmerged index entry"))
            continue
        path = PurePosixPath(name)
        if path.parts and path.parts[0].lower() in BLOCKED_ROOTS:
            violations.append((name, "game installation or local build/output path"))
        if path.suffix.lower() in BLOCKED_SUFFIXES:
            violations.append((name, "proprietary asset or compiled binary extension"))
        if mode == "160000":  # Pinned source dependencies contain no file bytes.
            continue
        data = contents[oid]
        if data.startswith((b"MZ", b"\x7fELF", b"BIK", b"KB2")):
            violations.append((name, "executable or Bink binary signature"))
        blobs.setdefault(len(data), []).append((name, hashlib.sha256(data).hexdigest()))

    # Size first avoids hashing gigabytes of installed archives when the index
    # contains only source. Hash every matching-size original, regardless of its
    # name or extension, to catch renamed/copied files such as Readme.txt.
    if game.is_dir():
        originals = {}
        for source in game.rglob("*"):
            if source.is_file() and source.stat().st_size in blobs:
                originals.setdefault(source.stat().st_size, set()).add(sha256_file(source))
        for size, entries in blobs.items():
            for name, digest in entries:
                if digest in originals.get(size, ()):
                    violations.append((name, "exact content of an installed game file"))
    return sorted(set(violations))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--repo", type=Path, default=Path(__file__).resolve().parents[2])
    parser.add_argument("--game", type=Path, help="original game directory for content-hash checks")
    parser.add_argument("--require-game", action="store_true", help="fail if the original copy is unavailable")
    args = parser.parse_args(argv)
    game = args.game if args.game is not None else args.repo / "WRC 4"
    try:
        if args.require_game and not game.is_dir():
            raise ValueError(f"original game copy is unavailable: {game}")
        violations = audit(args.repo, game)
        for name, reason in violations:
            print(f"REJECT {name}: {reason}", file=sys.stderr)
        if violations:
            print("Game-file audit failed. Remove these paths from the index with git rm --cached.", file=sys.stderr)
            return 1
        suffix = "including original-file content hashes" if game.is_dir() else "original copy unavailable; path/signature checks only"
        print(f"Game-file audit passed ({suffix}).")
        return 0
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        if isinstance(error, subprocess.CalledProcessError):
            detail = error.stderr.decode("utf-8", "replace").strip()
        else:
            detail = str(error)
        print(f"Game-file audit could not complete: {detail}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
