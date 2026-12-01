#!/usr/bin/env python3
"""Export an exact rollback source kit; prepare it on a Mac; package an unsigned IPA."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import plistlib
import re
import shutil
import struct
import subprocess
import tempfile
import zipfile


def git(repo, *args, env=None):
    return subprocess.check_output(["git", "-C", str(repo), *args], env=env)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def write_json(path, value):
    path.write_text(json.dumps(value, indent=2) + "\n", encoding="utf-8")


def patched_tree(repo, base, patch):
    # A private index avoids touching the user's checkout or staging area.
    with tempfile.TemporaryDirectory(prefix="rollback-ios-index-") as temp:
        env = dict(os.environ, GIT_INDEX_FILE=str(Path(temp) / "index"))
        git(repo, "read-tree", base, env=env)
        git(repo, "apply", "--cached", "--whitespace=nowarn", str(patch), env=env)
        return git(repo, "write-tree", env=env).decode().strip()


def export_kit(repo, revision, base, out):
    repo, out = repo.resolve(), out.resolve()
    revision = git(repo, "rev-parse", revision + "^{commit}").decode().strip()
    base = git(repo, "rev-parse", base + "^{commit}").decode().strip()
    git(repo, "merge-base", "--is-ancestor", base, revision)
    changes = git(repo, "diff", "--raw", "--no-abbrev", base, revision).decode().splitlines()
    modules = []
    for line in changes:
        meta, path = line.split("\t", 1)
        old_mode, new_mode, old, new, status = meta.lstrip(":").split()
        if "160000" in (old_mode, new_mode):
            if old_mode != new_mode or status != "M":
                raise ValueError("Added/deleted submodule needs explicit handling: " + path)
            modules.append({"path": path, "base": old, "revision": new})
    out.mkdir(parents=True, exist_ok=False)
    script_dir = Path(__file__).resolve().parent
    for name in ("ios_build.py", "build_on_mac.sh", "README.md"):
        shutil.copy2(script_dir / name, out / name)
    workflow = out / ".github/workflows/ios-rollback.yml"
    workflow.parent.mkdir(parents=True)
    shutil.copy2(script_dir / "workflow.yml", workflow)
    (out / ".gitattributes").write_bytes(b"* -text\n")
    (out / "LICENSE.TXT").write_bytes(git(repo, "show", revision + ":LICENSE.TXT"))
    patch = out / "rollback-main.patch"
    excludes = [":(exclude)" + item["path"] for item in modules]
    patch.write_bytes(git(repo, "diff", "--binary", "--full-index", base, revision,
                          "--", ".", *excludes))
    # Compute the expected main tree with gitlinks left at public baseline commits.
    with tempfile.TemporaryDirectory(prefix="rollback-ios-tree-") as temp:
        env = dict(os.environ, GIT_INDEX_FILE=str(Path(temp) / "index"))
        git(repo, "read-tree", revision, env=env)
        for item in modules:
            git(repo, "update-index", "--cacheinfo", "160000", item["base"],
                item["path"], env=env)
        expected = git(repo, "write-tree", env=env).decode().strip()
    if patched_tree(repo, base, patch) != expected:
        raise ValueError("Main patch does not reconstruct the expected source tree")
    for i, item in enumerate(modules):
        nested = repo / item["path"]
        item["patch"] = "rollback-submodule-" + str(i) + ".patch"
        item["tree"] = git(nested, "rev-parse", item["revision"] + "^{tree}").decode().strip()
        nested_patch = out / item["patch"]
        nested_patch.write_bytes(git(nested, "diff", "--binary", "--full-index",
                                    item["base"], item["revision"]))
        if patched_tree(nested, item["base"], nested_patch) != item["tree"]:
            raise ValueError("Submodule patch does not reconstruct " + item["path"])
    manifest = {
        "format": 1, "upstream": "https://github.com/hrydgard/ppsspp.git",
        "base_commit": base, "source_commit": revision, "main_tree": expected,
        "submodules": modules, "bundle_id": "org.ppsspp.ppsspp.rollbacktest",
        "display_name": "T6RollbackPSP iOS Test 1", "version": "1.0", "build": "1",
        "url_scheme": "t6rollbackpsp", "signing": "unsigned",
        "cpu_policy": "IOS_APP_STORE=ON; native JIT unavailable on stock iOS",
        "validation": {"exact_source_patch_reconstruction": "passed",
                       "ios_compile": "not_run", "device_test": "not_run"},
        "files": {},
    }
    for path in sorted(out.rglob("*")):
        if path.is_file():
            manifest["files"][path.relative_to(out).as_posix()] = digest(path)
    write_json(out / "source-manifest.json", manifest)
    print("Source kit exported and exact patch reconstruction verified:", out)


def verify_kit(kit):
    manifest = json.loads((kit / "source-manifest.json").read_text(encoding="utf-8"))
    if manifest["format"] != 1:
        raise ValueError("Unknown source kit format")
    for name, expected in manifest["files"].items():
        path = (kit / name).resolve()
        if not path.is_relative_to(kit.resolve()) or digest(path) != expected:
            raise ValueError("Source kit integrity check failed: " + name)
    return manifest


def prepare_source(kit, source):
    manifest = verify_kit(kit)
    # No credentials, custom remotes, or unpublished submodule commits are needed.
    source.mkdir(parents=True, exist_ok=False)
    git(source, "init")
    git(source, "remote", "add", "origin", manifest["upstream"])
    git(source, "fetch", "--depth=1", "origin", manifest["base_commit"])
    git(source, "checkout", "--detach", "FETCH_HEAD")
    subprocess.run(["git", "-C", str(source), "submodule", "update", "--init",
                    "--recursive", "--depth=1"], check=True)
    git(source, "apply", "--index", "--whitespace=nowarn", str(kit / "rollback-main.patch"))
    if git(source, "write-tree").decode().strip() != manifest["main_tree"]:
        raise ValueError("Prepared main source tree differs from the exported source")
    for item in manifest["submodules"]:
        nested = source / item["path"]
        if git(nested, "rev-parse", "HEAD").decode().strip() != item["base"]:
            raise ValueError("Unexpected baseline submodule: " + item["path"])
        git(nested, "apply", "--index", "--whitespace=nowarn", str(kit / item["patch"]))
        if git(nested, "write-tree").decode().strip() != item["tree"]:
            raise ValueError("Prepared submodule differs: " + item["path"])
    version = "v1.20.4-rollback-ios1-" + manifest["source_commit"][:7]
    (source / "git-version.cpp").write_text(
        'const char *PPSSPP_GIT_VERSION = "' + version + '";\n'
        '#define PPSSPP_GIT_VERSION_NO_UPDATE 1\n', encoding="utf-8")
    write_json(source / "rollback-ios-source.json", manifest)
    print("Verified rollback source prepared:", manifest["source_commit"])


def verify_source(kit, source):
    manifest = verify_kit(kit)
    if json.loads((source / "rollback-ios-source.json").read_text()) != manifest:
        raise ValueError("Source provenance differs from the kit")
    if git(source, "write-tree").decode().strip() != manifest["main_tree"]:
        raise ValueError("Source index differs from the kit")
    git(source, "diff", "--exit-code", "--ignore-submodules=all")
    for item in manifest["submodules"]:
        nested = source / item["path"]
        if git(nested, "write-tree").decode().strip() != item["tree"]:
            raise ValueError("Submodule index differs: " + item["path"])
        git(nested, "diff", "--exit-code")
    print("Prepared source and submodule trees verified")


def package_app(app, kit, out):
    manifest = verify_kit(kit)
    info = plistlib.loads((app / "Info.plist").read_bytes())
    executable = info["CFBundleExecutable"]
    if Path(executable).name != executable:
        raise ValueError("Invalid bundle executable name")
    # Device-only build: reject simulator/x86 binaries before offering an IPA.
    with (app / executable).open("rb") as stream:
        header = stream.read(8)
    if len(header) != 8 or struct.unpack("<II", header) != (0xFEEDFACF, 0x0100000C):
        raise ValueError("Expected a thin ARM64 Mach-O device executable")
    if not (app / "assets").is_dir() or not any((app / "assets").iterdir()):
        raise ValueError("Built app has no PPSSPP assets")
    if (app / "embedded.mobileprovision").exists() or (app / "_CodeSignature").exists():
        raise ValueError("This packager accepts unsigned builds only")
    if not re.fullmatch(r"[A-Za-z0-9.-]+", manifest["bundle_id"]):
        raise ValueError("Invalid test bundle identifier")
    out.mkdir(parents=True, exist_ok=False)
    staged = out / "Payload/PPSSPP.app"
    shutil.copytree(app, staged, symlinks=True)
    info.update(CFBundleIdentifier=manifest["bundle_id"],
                CFBundleDisplayName=manifest["display_name"],
                CFBundleName="T6RollbackPSP", CFBundleShortVersionString=manifest["version"],
                CFBundleVersion=manifest["build"],
                CFBundleURLTypes=[{"CFBundleURLName": manifest["bundle_id"],
                                   "CFBundleURLSchemes": [manifest["url_scheme"]]}])
    (staged / "Info.plist").write_bytes(plistlib.dumps(info))
    shutil.copy2(kit / "source-manifest.json", staged / "RollbackSource.json")
    ipa = out / "T6RollbackPSP-iOS-Test-1-UNSIGNED.ipa"
    with zipfile.ZipFile(ipa, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        for path in sorted((out / "Payload").rglob("*")):
            if path.is_symlink():
                raise ValueError("Unexpected symlink in device app: " + str(path))
            if path.is_file():
                archive.write(path, path.relative_to(out).as_posix())
    with zipfile.ZipFile(ipa) as archive:
        if archive.testzip() is not None:
            raise ValueError("IPA archive failed integrity validation")
    write_json(out / "build-report.json", {
        "source_commit": manifest["source_commit"], "bundle_id": manifest["bundle_id"],
        "signing": "unsigned; must be signed before device installation",
        "device_test": "not_run", "ipa_sha256": digest(ipa),
    })
    # Payload is deliberately retained for direct Xcode signing and inspection.
    print("Unsigned ARM64 IPA packaged (not device-tested):", ipa)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    export = commands.add_parser("export")
    export.add_argument("--repo", type=Path, required=True)
    export.add_argument("--revision", required=True)
    export.add_argument("--base", required=True)
    export.add_argument("--out", type=Path, required=True)
    for command in ("verify", "prepare", "verify-source", "package"):
        sub = commands.add_parser(command)
        sub.add_argument("--kit", type=Path, required=True)
        if command in ("prepare", "verify-source"):
            sub.add_argument("--source", type=Path, required=True)
        if command == "package":
            sub.add_argument("--app", type=Path, required=True)
            sub.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    if args.command == "export":
        export_kit(args.repo, args.revision, args.base, args.out)
    elif args.command == "verify":
        verify_kit(args.kit.resolve())
        print("Source kit checksums verified")
    elif args.command == "prepare":
        prepare_source(args.kit.resolve(), args.source.resolve())
    elif args.command == "verify-source":
        verify_source(args.kit.resolve(), args.source.resolve())
    else:
        package_app(args.app.resolve(), args.kit.resolve(), args.out.resolve())


if __name__ == "__main__":
    main()
