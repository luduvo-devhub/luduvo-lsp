"""Refresh Luduvo API declarations and enrich them from the documentation index."""

from __future__ import annotations

import argparse
import json
import re
import sys
import tempfile
import urllib.parse
import urllib.request
from pathlib import Path

from dumpLuduvoTypes import (
    CONTENT_BASE_URL,
    CONTENT_MANIFEST_URL,
    API_DOCS,
    DEFINITION_FILENAMES,
    DefinitionsError,
    default_data_directory,
    installed_definitions,
    remote_definitions,
    snapshot_api_level,
    write_text,
)
from dumpLuduvoResources import (
    ResourceCatalogError,
    generate_from_content_root,
    generate_from_manifest,
    load_editor_binary,
    remote_editor_binary,
    write_catalog,
)
from dumpLuduvoDeclarationDocs import merge_surfaces, parse_declarations
from dumpLuduvoDocs import (
    WebsiteIndexError, build_documentation, enrich_from_mcp, enrich_from_studio_docs, enrich_from_website, object_resources, set_documentation_field,
)
from extractLuduvoStudioDocs import extract_studio_docs

REFERENCE_URL = "https://docs.luduvo.com/reference/"
ROOT = Path(__file__).resolve().parent
USER_AGENT = "luduvo-lsp catalog dumper"


class CatalogError(RuntimeError):
    """Raised when the generated catalog does not have the expected shape."""


def fetch_text(url: str) -> str:
    request = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    try:
        with urllib.request.urlopen(request, timeout=30) as response:
            charset = response.headers.get_content_charset() or "utf-8"
            return response.read().decode(charset)
    except OSError as error:
        raise CatalogError(f"could not download {url}: {error}") from error


def load_source(source: str | None, reference_url: str) -> tuple[str, str]:
    if source is None:
        source = urllib.parse.urljoin(reference_url.rstrip("/") + "/", "../search.json")
    if urllib.parse.urlparse(source).scheme in {"http", "https"}:
        return source, fetch_text(source)
    path = Path(source).expanduser().resolve()
    return str(path), path.read_text(encoding="utf-8")


def documentation_snapshot(value: str) -> tuple[int, str]:
    level, separator, source = value.partition("=")
    if not separator or not source or not re.fullmatch(r"[1-9][0-9]{0,9}", level) or int(level) > 0xFFFFFFFF:
        raise argparse.ArgumentTypeError("expected LEVEL=FILE_OR_URL")
    return int(level), source


def load_pinned_documentation(source: str) -> dict:
    name, contents = load_source(source, REFERENCE_URL)
    try:
        catalog = json.loads(contents)
    except json.JSONDecodeError as error:
        raise CatalogError(f"invalid hover catalog at {name}: {error}") from error
    if not isinstance(catalog, dict) or not catalog or not all(
        symbol.startswith("@luduvo/") and isinstance(entry, dict) for symbol, entry in catalog.items()
    ):
        raise CatalogError(f"expected a Luduvo hover catalog at {name}")
    return catalog


def write_json(path: Path, value: object) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    text = json.dumps(value, indent=2, ensure_ascii=False) + "\n"
    with tempfile.NamedTemporaryFile(
        "w", encoding="utf-8", newline="\n", dir=path.parent, delete=False
    ) as output:
        temporary = Path(output.name)
        output.write(text)
    temporary.replace(path)


def load_definition_sources(
    arguments: argparse.Namespace,
) -> dict[str, tuple[str, str, str | None]]:
    if arguments.content_manifest_url:
        return remote_definitions(
            arguments.content_manifest_url, arguments.content_base_url
        )

    result = {}
    for surface in ("server", "client", "plugin"):
        explicit_path = getattr(arguments, f"{surface}_definitions")
        if explicit_path:
            path = explicit_path.expanduser().resolve()
            result[surface] = (str(path), path.read_text(encoding="utf-8"), None)
        else:
            if surface == "plugin" and arguments.server_definitions and arguments.client_definitions:
                continue
            definition = installed_definitions(
                arguments.content_root, surface, optional=surface == "plugin"
            )
            if definition is not None:
                path, source, version = definition
                result[surface] = (str(path), source, version)
    return result


def load_local_api(sources: dict[str, tuple[str, str, str | None]]) -> list[dict]:
    parsed = {
        surface: parse_declarations(source, surface)
        for surface, (_, source, _) in sources.items()
    }
    for surface, records in parsed.items():
        if not records:
            raise CatalogError(
                f"{surface} declarations at {sources[surface][0]} contained no API records"
            )
    return merge_surfaces(*parsed.values())


def parse_arguments() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Dump Luduvo's declarations and website documentation as JSON."
    )
    parser.add_argument(
        "--reference-url",
        default=REFERENCE_URL,
        help="reference URL used to locate the search index and build documentation links",
    )
    parser.add_argument(
        "--source",
        help="read a Zensical search index JSON file or URL",
    )
    parser.add_argument(
        "--output-dir",
        type=Path,
        default=ROOT,
        help="directory in which to write api-docs/<level>/",
    )
    parser.add_argument(
        "--data-directory",
        type=Path,
        help="Luduvo Client data directory (defaults to the platform roaming location)",
    )
    parser.add_argument(
        "--content-root",
        type=Path,
        help="Luduvo content directory containing current and versions/",
    )
    parser.add_argument(
        "--content-manifest-url",
        help=(
            "download authoritative declarations from Luduvo's content manifest; "
            f"the official URL is {CONTENT_MANIFEST_URL}"
        ),
    )
    parser.add_argument(
        "--content-base-url",
        default=CONTENT_BASE_URL,
        help="base URL for content objects referenced by --content-manifest-url",
    )
    parser.add_argument("--server-definitions", type=Path)
    parser.add_argument("--client-definitions", type=Path)
    parser.add_argument("--plugin-definitions", type=Path)
    parser.add_argument(
        "--no-docs",
        action="store_true",
        help="skip website documentation and keep declaration comments",
    )
    studio_docs = parser.add_mutually_exclusive_group()
    studio_docs.add_argument(
        "--mcp-docs",
        type=Path,
        help="ZIP containing Studio's embedded apidocs/ reference files",
    )
    studio_docs.add_argument(
        "--studio-docs",
        action="store_true",
        help="extract documentation directly from the Windows Luduvo editor",
    )
    parser.add_argument(
        "--editor-binary",
        type=Path,
        help="Windows LuduvoEditor.exe to use with --studio-docs",
    )
    parser.add_argument(
        "--pinned-docs",
        type=documentation_snapshot,
        action="append",
        metavar="LEVEL=FILE_OR_URL",
        help="import archived hover documentation for another script API level (repeatable)",
    )
    parser.add_argument(
        "--generate",
        action="store_true",
        help="run the Luduvo type and documentation generators after updating the snapshots",
    )
    arguments = parser.parse_args()
    if arguments.pinned_docs and not arguments.generate:
        parser.error("--pinned-docs requires --generate")
    if arguments.editor_binary and not arguments.studio_docs:
        parser.error("--editor-binary requires --studio-docs")
    return arguments


def main() -> int:
    arguments = parse_arguments()
    try:
        output_dir = arguments.output_dir.expanduser().resolve()
        if arguments.content_manifest_url and any(
            (
                arguments.content_root,
                arguments.data_directory,
                arguments.server_definitions,
                arguments.client_definitions,
                arguments.plugin_definitions,
            )
        ):
            raise CatalogError(
                "--content-manifest-url cannot be combined with local definition sources"
            )

        if arguments.content_manifest_url:
            arguments.content_root = None
        elif arguments.content_root:
            arguments.content_root = arguments.content_root.expanduser().resolve()
        else:
            data_directory = (
                arguments.data_directory.expanduser().resolve()
                if arguments.data_directory
                else default_data_directory().expanduser().resolve()
            )
            arguments.content_root = data_directory / "content"

        definition_sources = load_definition_sources(arguments)
        level = snapshot_api_level(definition_sources)
        api = load_local_api(definition_sources)
        overrides_path = API_DOCS / "inputs" / "luduvo-api-overrides.json"
        overrides = json.loads(overrides_path.read_text(encoding="utf-8"))
        by_override = {(row.get("owner"), row["name"]): row["doc"].strip() for row in overrides}
        for record in api:
            key = (record["owner"], record["name"])
            if key in by_override and not record["documentation"]:
                set_documentation_field(record, "documentation", by_override[key], "override")
        source_name = None
        if not arguments.no_docs:
            source_name, source = load_source(arguments.source, arguments.reference_url)
            enrich_from_website(api, source, arguments.reference_url)
        editor = None
        if arguments.mcp_docs:
            matches = enrich_from_mcp(api, arguments.mcp_docs)
            print(f"Matched {matches} declarations to Studio documentation")
        elif arguments.studio_docs:
            if arguments.content_manifest_url and not arguments.editor_binary:
                editor = remote_editor_binary()
            else:
                editor = load_editor_binary(arguments.editor_binary)
            docs = extract_studio_docs(editor)
            matches = enrich_from_studio_docs(api, docs)
            if not matches:
                raise CatalogError("Studio's embedded reference did not match any API declarations")
            print(f"Matched {matches} declarations to Studio documentation from {len(docs)} embedded files")
        archive = output_dir / "api-docs"
        docs_directory = archive / str(level)
        if arguments.generate:
            pinned_sources = dict(arguments.pinned_docs or [])
            if level in pinned_sources:
                raise CatalogError(f"script API level {level} is both generated and pinned")
            pinned_docs = {level: load_pinned_documentation(source) for level, source in pinned_sources.items()}
        write_json(docs_directory / "luduvo-api.json", api)
        if arguments.generate:
            objects = object_resources(source, arguments.reference_url, fetch_text) if source_name else None
            for surface, (_, declaration_source, _) in definition_sources.items():
                write_text(docs_directory / DEFINITION_FILENAMES[surface], declaration_source)
            resource_output = docs_directory / "resources.luduvo.json"
            declaration_sources = tuple(definition_sources[side][1] for side in ("server", "client"))
            if arguments.content_manifest_url:
                resources = generate_from_manifest(
                    arguments.content_manifest_url, resource_output, editor=editor, declaration_sources=declaration_sources
                )
            else:
                resources = generate_from_content_root(
                    arguments.content_root, resource_output, arguments.editor_binary, editor=editor, declaration_sources=declaration_sources
                )
            if objects:
                resources["resources"]["object"] = objects
                write_catalog(resource_output, resources)
            write_json(docs_directory / "documentation.luduvo.json", build_documentation(api))
            for level, catalog in pinned_docs.items():
                write_json(archive / str(level) / "documentation.luduvo.json", catalog)
    except (CatalogError, DefinitionsError, ResourceCatalogError, WebsiteIndexError, OSError, UnicodeError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1

    message = f"Dumped {len(api)} API declarations"
    if source_name:
        message += f" and enriched them from {source_name}"
    print(message)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
