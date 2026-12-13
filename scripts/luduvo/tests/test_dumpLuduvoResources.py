from __future__ import annotations

import base64
import importlib.util
import io
import json
import struct
import sys
import tempfile
import unittest
import zipfile
import zlib
from pathlib import Path
from unittest import mock


SCRIPT_DIR = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(SCRIPT_DIR))
MODULE_PATH = SCRIPT_DIR / "dumpLuduvoResources.py"
SPEC = importlib.util.spec_from_file_location("dumpLuduvoResources", MODULE_PATH)
assert SPEC is not None and SPEC.loader is not None
resources_dump = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(resources_dump)


def component_editor_fixture(name: str, description: str) -> bytes:
    image_base = 0x140000000
    pe_offset = 0x80
    optional_size = 0xF0
    raw_offset = 0x400
    virtual_address = 0x1000
    data = bytearray(raw_offset + 0x1000)
    data[:2] = b"MZ"
    struct.pack_into("<I", data, 0x3C, pe_offset)
    data[pe_offset : pe_offset + 4] = b"PE\0\0"
    struct.pack_into("<H", data, pe_offset + 6, 1)
    struct.pack_into("<H", data, pe_offset + 20, optional_size)
    optional_offset = pe_offset + 24
    struct.pack_into("<H", data, optional_offset, 0x20B)
    struct.pack_into("<Q", data, optional_offset + 24, image_base)
    section_offset = optional_offset + optional_size
    data[section_offset : section_offset + 8] = b".rdata\0\0"
    struct.pack_into("<IIII", data, section_offset + 8, 0x1000, virtual_address, 0x1000, raw_offset)

    def add_string(relative: int, value: str) -> int:
        encoded = value.encode("utf-8") + b"\0"
        data[raw_offset + relative : raw_offset + relative + len(encoded)] = encoded
        return image_base + virtual_address + relative

    name_address = add_string(0x100, name)
    category_address = add_string(0x140, "Gameplay")
    description_address = add_string(0x180, description)
    struct.pack_into(
        "<7Q",
        data,
        raw_offset + 0x200,
        name_address,
        category_address,
        0,
        0,
        description_address,
        0,
        0,
    )
    return bytes(data)


def studio_docs_editor_fixture(*, malformed_payload: bool = False) -> bytes:
    editor = bytearray(component_editor_fixture("Sample", "A component."))
    text_offset = len(editor)
    editor.extend(bytes(0x200))
    pe_offset, optional_size = 0x80, 0xF0
    struct.pack_into("<H", editor, pe_offset + 6, 2)
    section_offset = pe_offset + 24 + optional_size + 40
    editor[section_offset : section_offset + 8] = b".text\0\0\0"
    struct.pack_into("<IIII", editor, section_offset + 8, 0x200, 0x2000, 0x200, text_offset)

    tree, names, data = 0x700, 0x800, 0x900
    offsets = {}
    for name in ("apidocs", "About.md", "Query.md"):
        encoded = name.encode("utf-16-be")
        offsets[name] = names - 0x800
        struct.pack_into(">HI", editor, names, len(name), 0)
        editor[names + 6 : names + 6 + len(encoded)] = encoded
        names += 6 + len(encoded)

    summary = b"## Query\nReturns matching entities.\n"
    payload = struct.pack(">I", len(summary)) + zlib.compress(summary)
    struct.pack_into(">I", editor, data, len(payload))
    editor[data + 4 : data + 4 + len(payload)] = payload

    directory = struct.Struct(">IHIIQ")
    file = struct.Struct(">IHHHIQ")
    directory.pack_into(editor, tree, 0, 2, 2, 1, 0)
    directory.pack_into(editor, tree + 22, offsets["apidocs"], 2, 1, 3, 0)
    file.pack_into(editor, tree + 44, offsets["About.md"], 0, 0, 1, 0xFFFF, 0)
    file.pack_into(editor, tree + 66, offsets["Query.md"], 1, 0, 1, 0xFFFF if malformed_payload else 0, 0)

    for instruction, (register, target) in enumerate((
        (b"\x48\x8d\x15", tree),
        (b"\x4c\x8d\x05", 0x800),
        (b"\x4c\x8d\x0d", data),
    )):
        offset = text_offset + instruction * 7
        editor[offset : offset + 3] = register
        displacement = 0x1000 + target - 0x400 - (0x2000 + instruction * 7 + 7)
        struct.pack_into("<i", editor, offset + 3, displacement)
    editor[text_offset + 21 : text_offset + 27] = b"\xb9\x03\0\0\0\xe8"
    return bytes(editor)


class StudioDocsTests(unittest.TestCase):
    def test_reads_zlib_documentation_from_the_embedded_qt_tree(self):
        from extractLuduvoStudioDocs import extract_studio_docs

        self.assertEqual(
            {"apidocs/Query.md": "## Query\nReturns matching entities.\n"},
            extract_studio_docs(studio_docs_editor_fixture()),
        )

    def test_rejects_a_payload_pointer_outside_the_qt_data_section(self):
        from extractLuduvoStudioDocs import StudioDocsError, extract_studio_docs

        with self.assertRaisesRegex(StudioDocsError, "outside the editor data section"):
            extract_studio_docs(studio_docs_editor_fixture(malformed_payload=True))


class ResourceCatalogTests(unittest.TestCase):
    def test_extracts_only_flat_prefab_ldv_entries_from_manifest(self):
        version, names = resources_dump.prefab_names_from_manifest(
            {
                "version": 47,
                "files": [
                    {"name": "prefabs/Wedge.ldv"},
                    {"name": "prefabs/Character.LDV"},
                    {"name": "prefabs/nested/Hidden.ldv"},
                    {"name": "animations/rig.ldv"},
                    {"name": "prefabs/readme.txt"},
                ],
            }
        )

        self.assertEqual("47", version)
        self.assertEqual(["Character", "Wedge"], names)

    def test_reads_an_existing_empty_prefab_directory_as_empty(self):
        with tempfile.TemporaryDirectory() as temporary:
            content_root = Path(temporary)
            (content_root / "current").write_text("42\n", encoding="utf-8")
            (content_root / "versions" / "42" / "prefabs").mkdir(parents=True)

            version, names = resources_dump.prefab_names_from_content_root(content_root)

        self.assertEqual("42", version)
        self.assertEqual([], names)

    def test_local_prefabs_are_sorted_and_deduplicated_by_exact_name(self):
        with tempfile.TemporaryDirectory() as temporary:
            content_root = Path(temporary)
            directory = content_root / "versions" / "42" / "prefabs"
            directory.mkdir(parents=True)
            (content_root / "current").write_text("42", encoding="utf-8")
            (directory / "Wedge.ldv").write_bytes(b"")
            (directory / "character.LDV").write_bytes(b"")
            (directory / "ignore.txt").write_bytes(b"")

            _, names = resources_dump.prefab_names_from_content_root(content_root)

        self.assertEqual(["character", "Wedge"], names)

    def test_component_snapshot_and_overrides_are_merged_deterministically(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            components = root / "components.json"
            overrides = root / "overrides.json"
            components.write_text(json.dumps(["Position", "Anchored"]), encoding="utf-8")
            overrides.write_text(json.dumps(["Tool", "Position"]), encoding="utf-8")

            names = resources_dump.load_component_names(components, overrides, ())

        self.assertEqual(["Anchored", "Position", "Tool"], names)

    def test_component_snapshot_includes_instance_component_fields(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            components = root / "components.json"
            overrides = root / "overrides.json"
            server = root / "server.luau"
            client = root / "client.luau"
            components.write_text(json.dumps(["Position"]), encoding="utf-8")
            overrides.write_text(json.dumps(["CameraLens"]), encoding="utf-8")
            server.write_text(
                """
declare extern type Other with
    Ignored: IgnoredComponent
end
declare extern type Instance with
    read Tool: ToolComponent
    read ToolState: ToolStateComponent
end
""",
                encoding="utf-8",
            )
            client.write_text(
                """
declare extern type Instance with
    read Tool: ToolComponent
    SomethingElse: string
end
declare extern type ComponentNamespace with
    read Anchored: ComponentHandle
    read Body: DataComponentHandle
    read Box: BoxComponent
    read Ignored: string
end
""",
                encoding="utf-8",
            )

            names = resources_dump.load_component_names(
                components, overrides, (server, client)
            )

        self.assertEqual(
            ["Anchored", "Body", "Box", "CameraLens", "Position", "Tool", "ToolState"], names
        )

    def test_catalog_uses_singular_kind_ids(self):
        catalog = resources_dump.build_catalog("10", ["Part"], ["Position"], {"Position": "World-space position"})

        self.assertEqual(2, catalog["formatVersion"])
        self.assertEqual("10", catalog["luduvoContentVersion"])
        self.assertEqual({"component", "prefab"}, set(catalog["resources"]))
        self.assertEqual(
            [{"name": "Position", "documentation": "World-space position"}],
            catalog["resources"]["component"],
        )

    def test_extracts_component_descriptions_from_editor_metadata(self):
        descriptions = resources_dump.extract_component_descriptions(
            component_editor_fixture("Position", "World-space position"),
            ["Position"],
        )

        self.assertEqual({"Position": "World-space position"}, descriptions)

    def test_ignores_empty_descriptions_from_duplicate_metadata_candidates(self):
        editor = bytearray(component_editor_fixture("Position", "World-space position"))
        name_address, category_address, _, _, _, _, _ = struct.unpack_from("<7Q", editor, 0x600)
        struct.pack_into(
            "<7Q", editor, 0x680, name_address, category_address, 0, 0, 0, 0, 0
        )

        descriptions = resources_dump.extract_component_descriptions(
            bytes(editor), ["Position"]
        )

        self.assertEqual({"Position": "World-space position"}, descriptions)

    def test_downloads_editor_from_release_channel_bundle(self):
        editor = component_editor_fixture("Position", "World-space position")
        archive = io.BytesIO()
        with zipfile.ZipFile(archive, "w") as bundle:
            bundle.writestr("LuduvoEditor.exe", editor)
        manifest = {
            "platforms": {
                "windows-x86_64": {
                    "bundle": {"url": "https://example.invalid/luduvo.zip"}
                }
            }
        }
        channel = b"\n".join(
            (
                b"LDV1",
                base64.b64encode(b"signature"),
                base64.b64encode(json.dumps(manifest).encode("utf-8")),
            )
        )

        with mock.patch.object(
            resources_dump,
            "fetch_bytes",
            side_effect=[channel, archive.getvalue()],
        ):
            result = resources_dump.remote_editor_binary(
                "https://example.invalid/channel"
            )

        self.assertEqual(editor, result)

    def test_remote_manifest_writes_component_names_when_description_extraction_fails(self):
        manifest = json.dumps(
            {
                "version": 51,
                "files": [
                    {"name": "prefabs/Sphere.ldv"},
                    {"name": "defs/luduvo.d.luau"},
                ],
            }
        ).encode()
        with tempfile.TemporaryDirectory() as temporary:
            output = Path(temporary) / "resources.luduvo.json"
            with mock.patch.object(resources_dump, "fetch_bytes", return_value=manifest), mock.patch.object(
                resources_dump, "load_component_names", return_value=["Position"]
            ), mock.patch.object(
                resources_dump, "remote_editor_binary", return_value=b"editor"
            ), mock.patch.object(
                resources_dump,
                "extract_component_descriptions",
                side_effect=resources_dump.ResourceCatalogError("metadata layout changed"),
            ):
                resources_dump.generate_from_manifest("https://example.invalid/manifest", output)

            generated = json.loads(output.read_text(encoding="utf-8"))

        self.assertEqual(
            [{"name": "Position"}], generated["resources"]["component"]
        )

    def test_remote_manifest_prefabs_are_written_to_the_generated_artifact(self):
        manifest = json.dumps(
            {
                "version": 51,
                "files": [
                    {"name": "prefabs/Sphere.ldv"},
                    {"name": "defs/luduvo.d.luau"},
                ],
            }
        ).encode()
        with tempfile.TemporaryDirectory() as temporary:
            output = Path(temporary) / "resources.luduvo.json"
            with mock.patch.object(resources_dump, "fetch_bytes", return_value=manifest), mock.patch.object(
                resources_dump, "load_component_names", return_value=["Position"]
            ), mock.patch.object(
                resources_dump,
                "remote_editor_binary",
                return_value=component_editor_fixture("Position", "World-space position"),
            ):
                resources_dump.generate_from_manifest("https://example.invalid/manifest", output)

            generated = json.loads(output.read_text(encoding="utf-8"))

        self.assertEqual("51", generated["luduvoContentVersion"])
        self.assertEqual(["Sphere"], generated["resources"]["prefab"])
        self.assertEqual(
            [{"name": "Position", "documentation": "World-space position"}],
            generated["resources"]["component"],
        )


if __name__ == "__main__":
    unittest.main()
