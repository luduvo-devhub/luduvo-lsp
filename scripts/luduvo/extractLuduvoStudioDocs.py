"""Read the embedded apidocs tree from the Windows Luduvo Editor."""

from __future__ import annotations

import re
import struct
import zlib

from dumpLuduvoResources import PortableExecutable, ResourceCatalogError


# Windows x64 Qt resource initializers load the tree, name, and payload pointers
# into rdx, r8, and r9 before calling qRegisterResourceData.
RIP_LEA = rb"(?:\x48\x8d\x15|\x4c\x8d[\x05\x0d]).{4}"
VERSION = rb"\xb9([\x01-\x03])\x00\x00\x00"
REGISTER_RESOURCE = re.compile(
    rb"(?:" + VERSION + rb")?((?:" + RIP_LEA + rb"){3})(?:" + VERSION + rb")?(?:\xe8|\xff\x15)",
    re.DOTALL,
)
TREE_REGISTER = b"\x48\x8d\x15"
NAMES_REGISTER = b"\x4c\x8d\x05"
DATA_REGISTER = b"\x4c\x8d\x0d"
DIRECTORY = 2
COMPRESSED_ZLIB = 1
COMPRESSED_ZSTD = 4
MAX_DOCUMENT_SIZE = 16 * 1024 * 1024


class StudioDocsError(ResourceCatalogError):
    """Studio's embedded documentation is missing or malformed."""


def document_text(payload: bytes, flags: int) -> str:
    if flags == COMPRESSED_ZLIB:
        (length,) = struct.unpack_from(">I", payload)
        inflater = zlib.decompressobj()
        payload = inflater.decompress(payload[4:], MAX_DOCUMENT_SIZE + 1)
        if len(payload) != length or not inflater.eof:
            raise StudioDocsError("invalid compressed Studio documentation")
    elif flags == COMPRESSED_ZSTD:
        try:
            from compression.zstd import ZstdDecompressor, ZstdError
        except ImportError as error:
            raise StudioDocsError("Zstandard-compressed Studio docs require Python 3.14 or later") from error
        try:
            inflater = ZstdDecompressor()
            payload = inflater.decompress(payload, max_length=MAX_DOCUMENT_SIZE + 1)
        except ZstdError as error:
            raise StudioDocsError("invalid Zstandard-compressed Studio documentation") from error
        if not inflater.eof:
            raise StudioDocsError("incomplete or oversized Studio documentation")
    elif flags != 0:
        raise StudioDocsError(f"unknown Qt resource flags {flags}")
    if len(payload) > MAX_DOCUMENT_SIZE:
        raise StudioDocsError("Studio documentation exceeds the size limit")
    return payload.decode("utf-8")


def read_docs(binary: bytes, start: int, end: int, tree: int, names: int, data: int, version: int) -> dict[str, str]:
    node_size = 14 if version == 1 else 22

    def read(offset: int, size: int) -> bytes:
        if offset < start or offset + size > end:
            raise StudioDocsError("Qt resource offset is outside the editor data section")
        return binary[offset : offset + size]

    def node(index: int) -> tuple[int, int, int, int]:
        return struct.unpack(">IHII", read(tree + index * node_size, 14))

    def children(count: int, first: int) -> range:
        if first < 1 or tree + (first + count) * node_size > end:
            raise StudioDocsError("Qt resource directory has an invalid child range")
        return range(first, first + count)

    def name(offset: int) -> str:
        (length,) = struct.unpack(">H", read(names + offset, 2))
        return read(names + offset + 6, length * 2).decode("utf-16-be")

    docs = {}
    visited = set()

    def visit(index: int, path: str, depth: int) -> None:
        if index in visited or depth > 32:
            raise StudioDocsError("Qt resource tree has an invalid directory structure")
        visited.add(index)
        _, flags, count, offset = node(index)
        if flags == DIRECTORY:
            for child in children(count, offset):
                child_name = name(node(child)[0])
                if child_name in {"", ".", ".."} or "/" in child_name or "\\" in child_name:
                    raise StudioDocsError("Qt resource tree has an invalid name")
                visit(child, f"{path}/{child_name}", depth + 1)
        elif path.endswith(".md"):
            if path in docs:
                raise StudioDocsError(f"duplicate Studio documentation resource {path}")
            (length,) = struct.unpack(">I", read(data + offset, 4))
            docs[path] = document_text(read(data + offset + 4, length), flags)

    root_name, flags, count, first = node(0)
    if root_name != 0 or flags != DIRECTORY or first != 1:
        return docs
    for child in children(count, first):
        name_offset, child_flags, _, _ = node(child)
        if child_flags == DIRECTORY and name(name_offset) == "apidocs":
            visit(child, "apidocs", 0)
    return docs


def extract_studio_docs(editor: bytes) -> dict[str, str]:
    pe = PortableExecutable(editor)
    code, code_size = pe.section(".text")
    start, size = pe.section(".rdata")
    end = min(start + size, len(editor))
    candidates = set()
    errors = []
    for match in REGISTER_RESOURCE.finditer(editor, code, code + code_size):
        version_byte = match[1] or match[3]
        if not version_byte:
            continue
        offsets = {}
        for position in range(match.start(2), match.end(2), 7):
            address = pe.offset_to_address(position + 7)
            if address is None:
                continue
            displacement = struct.unpack_from("<i", editor, position + 3)[0]
            offset = pe.address_to_offset(address + displacement)
            if offset is not None and start <= offset < end:
                offsets[editor[position : position + 3]] = offset
        if len(offsets) != 3:
            continue
        candidate = (offsets[TREE_REGISTER], offsets[NAMES_REGISTER], offsets[DATA_REGISTER], version_byte[0])
        if candidate in candidates:
            continue
        candidates.add(candidate)
        try:
            docs = read_docs(editor, start, end, *candidate)
        except (StudioDocsError, UnicodeError, zlib.error, struct.error) as error:
            errors.append(str(error))
            continue
        if docs:
            return docs
    reason = f": {errors[0]}" if errors else ""
    raise StudioDocsError(f"could not extract Studio's embedded apidocs from LuduvoEditor.exe{reason}")
