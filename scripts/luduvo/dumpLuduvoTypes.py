"""Copy Luduvo Studio's current Luau declarations into the LSP snapshots.

Luduvo's local content store or official content service is authoritative for
API types. The website catalog is deliberately not consulted here; it remains
a documentation-only source.
"""

from __future__ import annotations

import argparse
import json
import os
import platform
import re
import tempfile
import urllib.parse
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent
CONTENT_MANIFEST_URL = "https://api.luduvo.com/content/manifest"
CONTENT_BASE_URL = "https://assets.luduvo.com/content/"
USER_AGENT = "luduvo-lsp definitions dumper"
API_DOCS = ROOT / "api-docs"
SURFACE_FILES = {
    "server": "defs/luduvo.d.luau",
    "client": "defs/luduvo.client.d.luau",
    "plugin": "defs/luduvo.plugin.d.luau",
}
DEFINITION_FILENAMES = {surface: f"globalTypes.luduvo.{surface}.d.luau" for surface in SURFACE_FILES}
VERSION_NAME = re.compile(r"[A-Za-z0-9._-]+\Z")
CONTENT_HASH = re.compile(r"[0-9a-fA-F]{64}\Z")


class DefinitionsError(RuntimeError):
    """Raised when an installed declaration snapshot cannot be read."""


def latest_snapshot(*required_files: str) -> Path:
    levels = (
        (int(path.name), path)
        for path in API_DOCS.iterdir()
        if re.fullmatch(r"[1-9][0-9]*", path.name) and all((path / name).is_file() for name in required_files)
    )
    latest = max(levels, default=None)
    if latest is None:
        raise DefinitionsError(f"no snapshot contains {', '.join(required_files)} in {API_DOCS}")
    return latest[1]


def declaration_api_level(text: str) -> int | None:
    header = text.partition("\n")[0]
    if header.startswith("-- Luduvo script API definitions ("):
        return 54
    match = re.match(r"-- Luduvo level ([1-9][0-9]{0,9}) script API definitions \(", header)
    if match and int(match[1]) <= 0xFFFFFFFF:
        return int(match[1])
    return None


def snapshot_api_level(sources: dict[str, tuple[str | Path, str, str | None]]) -> int:
    levels = set()
    for surface, (label, text, _) in sources.items():
        level = declaration_api_level(text)
        if level is None and surface != "plugin":
            raise DefinitionsError(f"could not identify the script API level of {surface} declarations at {label}")
        if level is not None:
            levels.add(level)
    if len(levels) != 1:
        raise DefinitionsError("the declarations must identify the same script API level")
    return levels.pop()


def default_data_directory() -> Path:
    override = os.environ.get("LUDUVO_DATA_DIRECTORY")
    if override:
        return Path(override)

    system = platform.system()
    if system == "Windows":
        roaming = os.environ.get("APPDATA")
        if not roaming:
            raise DefinitionsError("APPDATA is not set; pass --data-directory")
        return Path(roaming) / "Luduvo" / "Client"
    if system == "Darwin":
        return Path.home() / "Library" / "Application Support" / "Luduvo" / "Client"

    data_home = os.environ.get("XDG_DATA_HOME")
    base = Path(data_home) if data_home else Path.home() / ".local" / "share"
    return base / "Luduvo" / "Client"


def current_version(content_root: Path) -> str:
    path = content_root / "current"
    try:
        version = path.read_text(encoding="utf-8").strip()
    except OSError as error:
        raise DefinitionsError(
            f"could not read the current content pointer at {path}: {error}"
        ) from error

    if not version or not VERSION_NAME.fullmatch(version) or version in {".", ".."}:
        raise DefinitionsError(f"invalid current content version {version!r}")
    return version


def installed_definitions(
    content_root: Path, surface: str, *, optional: bool = False
) -> tuple[Path, str, str] | None:
    version = current_version(content_root)
    path = content_root / "versions" / version / SURFACE_FILES[surface]
    try:
        return path, path.read_text(encoding="utf-8"), version
    except OSError as error:
        if optional and isinstance(error, FileNotFoundError):
            return None
        raise DefinitionsError(
            f"could not read the {surface} declarations at {path}: {error}"
        ) from error


def explicit_definitions(path: Path) -> tuple[Path, str, None]:
    resolved = path.expanduser().resolve()
    try:
        return resolved, resolved.read_text(encoding="utf-8"), None
    except OSError as error:
        raise DefinitionsError(
            f"could not read the declaration file at {resolved}: {error}"
        ) from error


def fetch_bytes(url: str) -> bytes:
    request = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    try:
        with urllib.request.urlopen(request, timeout=30) as response:
            return response.read()
    except OSError as error:
        raise DefinitionsError(f"could not download {url}: {error}") from error


def remote_definitions(
    manifest_url: str, content_base_url: str = CONTENT_BASE_URL,
    surfaces: tuple[str, ...] | None = None,
) -> dict[str, tuple[str, str, str]]:
    """Download declaration surfaces named by Luduvo's content manifest."""
    try:
        manifest = json.loads(fetch_bytes(manifest_url))
        version = str(manifest["version"])
        files = manifest["files"]
    except (KeyError, TypeError, UnicodeError, json.JSONDecodeError) as error:
        raise DefinitionsError(
            f"content manifest at {manifest_url} has an invalid shape"
        ) from error

    if not isinstance(files, list):
        raise DefinitionsError(
            f"content manifest at {manifest_url} has no files array"
        )

    by_name: dict[str, list[dict]] = {}
    for entry in files:
        if isinstance(entry, dict) and isinstance(entry.get("name"), str):
            by_name.setdefault(entry["name"], []).append(entry)

    result = {}
    base_url = content_base_url.rstrip("/") + "/"
    for surface in SURFACE_FILES if surfaces is None else surfaces:
        logical_name = SURFACE_FILES[surface]
        matches = by_name.get(logical_name, [])
        if not matches and surface == "plugin" and surfaces is None:
            continue
        if len(matches) != 1:
            raise DefinitionsError(
                f"content manifest must contain exactly one {logical_name}; "
                f"found {len(matches)}"
            )
        digest = matches[0].get("sha256")
        if not isinstance(digest, str) or not CONTENT_HASH.fullmatch(digest):
            raise DefinitionsError(
                f"content manifest entry {logical_name} has an invalid sha256"
            )
        url = urllib.parse.urljoin(base_url, digest.lower())
        try:
            source = fetch_bytes(url).decode("utf-8")
        except UnicodeError as error:
            raise DefinitionsError(f"declarations at {url} are not UTF-8") from error
        result[surface] = (url, source, version)
    return result


def write_text(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    text = text.rstrip("\r\n") + "\n"
    with tempfile.NamedTemporaryFile(
        "w", encoding="utf-8", newline="\n", dir=path.parent, delete=False
    ) as output:
        temporary = Path(output.name)
        output.write(text)
    temporary.replace(path)


def parse_arguments() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Copy Luduvo Studio's installed global types into the LSP snapshots."
    )
    source = parser.add_mutually_exclusive_group()
    source.add_argument(
        "--definitions",
        type=Path,
        help="copy one declaration file; requires --surface server, client, or plugin",
    )
    source.add_argument(
        "--content-root",
        type=Path,
        help="Luduvo content root containing current and versions/",
    )
    source.add_argument(
        "--data-directory",
        type=Path,
        help="Luduvo Client data directory containing content/",
    )
    source.add_argument(
        "--content-manifest-url",
        help="download declarations named by Luduvo's official content manifest",
    )
    parser.add_argument(
        "--content-base-url",
        default=CONTENT_BASE_URL,
        help="base URL for content objects referenced by --content-manifest-url",
    )
    parser.add_argument(
        "--surface",
        action="append",
        choices=tuple(SURFACE_FILES),
        help="declaration surface to copy; repeat to select several (default: all available surfaces)",
    )
    parser.add_argument(
        "--output",
        type=Path,
        help="destination when exactly one surface is selected",
    )
    return parser.parse_args()


def main() -> int:
    arguments = parse_arguments()
    try:
        requested_surfaces = tuple(dict.fromkeys(arguments.surface)) if arguments.surface else None
        surfaces = requested_surfaces or tuple(SURFACE_FILES)
        if len(surfaces) > 1 and (arguments.definitions or arguments.output):
            raise DefinitionsError("--definitions and --output require a single surface")
        remote = None
        if arguments.content_manifest_url:
            remote_surfaces = requested_surfaces
            if remote_surfaces == ("plugin",) and not arguments.output:
                remote_surfaces = ("server", "plugin")
            remote = remote_definitions(
                arguments.content_manifest_url, arguments.content_base_url, remote_surfaces
            )
            content_root = None
        elif arguments.content_root:
            content_root = arguments.content_root.expanduser().resolve()
        elif arguments.data_directory:
            content_root = arguments.data_directory.expanduser().resolve() / "content"
        else:
            content_root = default_data_directory().expanduser().resolve() / "content"

        declarations = {}
        for surface in surfaces:
            if arguments.definitions:
                source, text, version = explicit_definitions(arguments.definitions)
            elif remote is not None:
                definition = remote.get(surface)
                if definition is None:
                    continue
                source, text, version = definition
            else:
                assert content_root is not None
                definition = installed_definitions(
                    content_root, surface, optional=requested_surfaces is None and surface == "plugin"
                )
                if definition is None:
                    continue
                source, text, version = definition

            declarations[surface] = (source, text, version)

        if not arguments.output:
            level_sources = declarations
            if tuple(declarations) == ("plugin",) and declaration_api_level(declarations["plugin"][1]) is None:
                if arguments.definitions:
                    raise DefinitionsError("use --output to copy a plugin declaration file without a script API header")
                server = remote["server"] if remote is not None else installed_definitions(content_root, "server")
                level_sources = {"server": server, **declarations}
            snapshot = API_DOCS / str(snapshot_api_level(level_sources))

        messages = []
        for surface, (source, text, version) in declarations.items():
            output = arguments.output.expanduser().resolve() if arguments.output else snapshot / DEFINITION_FILENAMES[surface]
            write_text(output, text)
            version_text = f" from content version {version}" if version else ""
            messages.append(
                f"Copied {surface} declarations{version_text}: {source} -> {output}"
            )
    except (DefinitionsError, UnicodeError) as error:
        print(f"error: {error}")
        return 1

    print("\n".join(messages))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
