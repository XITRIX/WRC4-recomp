#!/usr/bin/env python3
"""Inspect the user's PE32 modules without executing or copying game data."""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import struct
import sys


class PEError(ValueError):
    pass


class PE32:
    """Small, bounds-checked PE inventory reader; RVAs never index raw bytes."""

    def __init__(self, data: bytes):
        self.data = data
        if self.read(0, 2) != b"MZ":
            raise PEError("missing DOS signature")
        pe = self.u32(0x3C)
        if self.read(pe, 4) != b"PE\0\0":
            raise PEError("missing PE signature")
        self.machine, nsec = self.unpack("HH", pe + 4)
        self.characteristics = self.u16(pe + 22)
        optional_size = self.u16(pe + 20)
        opt = pe + 24
        self.read(opt, optional_size)
        if optional_size < 96 or self.u16(opt) != 0x10B:
            raise PEError("expected a PE32 optional header")
        self.base = self.u32(opt + 28)
        self.size = self.u32(opt + 56)
        self.headers_size = self.u32(opt + 60)
        self.entry_rva = self.u32(opt + 16)
        if not self.size or self.base + self.size > 0x100000000:
            raise PEError("invalid 32-bit image extent")
        if self.headers_size > min(self.size, len(data)):
            raise PEError("headers exceed file or image")
        if self.entry_rva >= self.size:
            raise PEError("entry point is outside the image")
        count = self.u32(opt + 92)
        if count > (optional_size - 96) // 8:
            raise PEError("data directories exceed optional header")
        self.directories = [self.unpack("II", opt + 96 + i * 8) for i in range(count)]
        self.sections = []
        for i in range(nsec):
            pos = opt + optional_size + i * 40
            name = self.read(pos, 8).split(b"\0")[0].decode("ascii", "replace")
            virtual_size, rva, raw_size, raw_offset = self.unpack("IIII", pos + 8)
            flags = self.u32(pos + 36)
            if rva + max(virtual_size, raw_size) > self.size:
                raise PEError(f"section {name!r} exceeds image")
            if raw_size:
                self.read(raw_offset, raw_size)
            self.sections.append(dict(name=name, rva=rva, virtual_size=virtual_size,
                                      raw_size=raw_size, raw_offset=raw_offset,
                                      characteristics=flags))

    def read(self, pos: int, size: int) -> bytes:
        if pos < 0 or size < 0 or pos + size > len(self.data):
            raise PEError(f"file range is out of bounds: {pos:#x}+{size:#x}")
        return self.data[pos:pos + size]

    def unpack(self, fmt: str, pos: int):
        return struct.unpack("<" + fmt, self.read(pos, struct.calcsize("<" + fmt)))

    def u16(self, pos: int) -> int:
        return self.unpack("H", pos)[0]

    def u32(self, pos: int) -> int:
        return self.unpack("I", pos)[0]

    def offset(self, rva: int, size: int = 1) -> int:
        if rva < 0 or size < 0 or rva + size > self.size:
            raise PEError("RVA exceeds image")
        if rva + size <= self.headers_size:
            self.read(rva, size)
            return rva
        for section in self.sections:
            delta = rva - section["rva"]
            if delta >= 0 and delta + size <= section["raw_size"]:
                return section["raw_offset"] + delta
        raise PEError(f"RVA {rva:#x}+{size:#x} has no file backing")

    def r32(self, rva: int) -> int:
        return self.u32(self.offset(rva, 4))

    def r16(self, rva: int) -> int:
        return self.u16(self.offset(rva, 2))

    def string(self, rva: int) -> str:
        # Validate each byte's RVA, including the terminator; strings cannot
        # spill from a section into unrelated file bytes.
        value = bytearray()
        for i in range(65536):
            char = self.data[self.offset(rva + i)]
            if not char:
                return value.decode("ascii", "replace")
            value.append(char)
        raise PEError("unterminated or excessive PE string")

    def directory(self, index: int):
        return self.directories[index] if index < len(self.directories) else (0, 0)

    def imports(self):
        start, size = self.directory(1)
        if not start:
            return []
        if size < 20:
            raise PEError("truncated import directory")
        imports = []
        for descriptor in range(size // 20):
            rva = start + descriptor * 20
            lookup, timestamp, forward, name, iat = self.unpack("IIIII", self.offset(rva, 20))
            if not any((lookup, timestamp, forward, name, iat)):
                return imports
            dll = self.string(name)
            functions = []
            for i in range(65536):
                thunk = self.r32((lookup or iat) + i * 4)
                if not thunk:
                    break
                if thunk & 0x80000000:
                    symbol = {"ordinal": thunk & 0xFFFF, "name": None}
                else:
                    symbol = {"ordinal": None, "name": self.string(thunk + 2)}
                symbol["iat"] = self.base + iat + i * 4
                functions.append(symbol)
            else:
                raise PEError("unterminated import thunk table")
            imports.append({"dll": dll, "functions": functions})
        raise PEError("unterminated import descriptor table")

    def exports(self):
        start, size = self.directory(0)
        if not start:
            return []
        if size < 40:
            raise PEError("truncated export directory")
        fields = self.unpack("IIHHIIIIIII", self.offset(start, 40))
        ordinal_base, count, named_count, addresses, names, ordinals = fields[5:]
        if count > self.size // 4 or named_count > self.size // 4:
            raise PEError("excessive export table")
        aliases = {}
        for i in range(named_count):
            ordinal = self.r16(ordinals + i * 2)
            if ordinal >= count:
                raise PEError("export name ordinal exceeds function table")
            aliases.setdefault(ordinal, []).append(self.string(self.r32(names + i * 4)))
        result = []
        for i in range(count):
            rva = self.r32(addresses + i * 4)
            if not rva:
                continue
            if rva >= self.size:
                raise PEError("export target exceeds image")
            forwarder = self.string(rva) if start <= rva < start + size else None
            result.append({"ordinal": ordinal_base + i, "names": aliases.get(i, []),
                           "address": None if forwarder else self.base + rva,
                           "forwarder": forwarder})
        return result

    def tls(self):
        start, size = self.directory(9)
        if not start:
            return None
        if size < 24:
            raise PEError("truncated TLS directory")
        raw_start, raw_end, index, callbacks, zero_fill, flags = self.unpack("IIIIII", self.offset(start, 24))
        if raw_end < raw_start:
            raise PEError("reversed TLS template extent")
        if (raw_start or raw_end) and not self.base <= raw_start <= raw_end <= self.base + self.size:
            raise PEError("TLS template exceeds image")
        if index and not self.base <= index <= self.base + self.size - 4:
            raise PEError("TLS index exceeds image")
        values = []
        if callbacks:
            for i in range(65536):
                callback = self.r32(callbacks - self.base + i * 4)
                if not callback:
                    break
                if not self.base <= callback < self.base + self.size:
                    raise PEError("TLS callback exceeds image")
                values.append(callback)
            else:
                raise PEError("unterminated TLS callbacks")
        return dict(template_start=raw_start, template_end=raw_end, index_address=index,
                    zero_fill=zero_fill, characteristics=flags, callbacks=values)

    def inventory(self):
        return dict(machine=self.machine, format="PE32", is_dll=bool(self.characteristics & 0x2000),
                    image_base=self.base, image_size=self.size, entry=self.base + self.entry_rva,
                    sections=self.sections, imports=self.imports(), exports=self.exports(), tls=self.tls())


def inventory_game(game: Path):
    if not game.is_dir():
        raise PEError(f"game directory does not exist: {game}")
    modules = []
    for path in sorted(game.iterdir(), key=lambda p: p.name.lower()):
        if path.is_file() and path.suffix.lower() in (".exe", ".dll"):
            data = path.read_bytes()
            record = PE32(data).inventory()
            record.update(name=path.name, size=len(data), sha256=hashlib.sha256(data).hexdigest())
            modules.append(record)
    if not modules:
        raise PEError("no PE modules found in game directory")
    return {"schema_version": 1, "modules": modules}


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("game", nargs="?", type=Path, default=Path("WRC 4"))
    parser.add_argument("--out", type=Path, default=Path("build/inventory.json"))
    parser.add_argument("--check", type=Path, help="compare module hashes against a prior inventory")
    args = parser.parse_args(argv)
    try:
        result = inventory_game(args.game)
        if args.check:
            expected = {m["name"].lower(): m["sha256"] for m in json.loads(args.check.read_text())["modules"]}
            actual = {m["name"].lower(): m["sha256"] for m in result["modules"]}
            if expected != actual:
                raise PEError("module set or hashes differ from the supplied inventory")
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_text(json.dumps(result, indent=2) + "\n")
        for module in result["modules"]:
            print(f'{module["name"]}: {module["image_base"]:#010x}..'
                  f'{module["image_base"] + module["image_size"]:#010x}, '
                  f'{sum(len(i["functions"]) for i in module["imports"])} imports, '
                  f'{len(module["exports"])} exports, SHA-256 {module["sha256"]}')
        print(f"Inventory written to {args.out}")
        return 0
    except (OSError, PEError, KeyError, json.JSONDecodeError) as error:
        print(f"inventory: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
