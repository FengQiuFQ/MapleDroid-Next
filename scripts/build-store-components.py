#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build the pinned public SAP service; never fetch or package Apple assets."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tarfile
import tempfile

ONEIOS = "8e4f942efdbedd21ca0b25b6224dae0656f706f8"
UNICORN_SHA256 = "ea8863f095a0136388694e5a6063afd9bb7650e30243dd6251af59c5ce5601f4"
HTTP_PATCH = Path(__file__).resolve().parent / "store-components/sapd-reject-incomplete-body.patch"
SOURCE_PATCHES = (HTTP_PATCH, HTTP_PATCH.with_name("sapd-next-native-dns.patch"))
COMPONENT_NOTICES = ("LICENSE.BSD-2-Clause-Patent", "NOTICE.AppleID")


def run(*args, **kwargs):
    return subprocess.run([str(a) for a in args], check=True, text=True,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE, **kwargs).stdout.strip()


def source_check(source, archive):
    if run("git", "-C", source, "rev-parse", "HEAD") != ONEIOS:
        raise ValueError("OneiOS source revision differs from the pinned revision")
    if run("git", "-C", source, "status", "--porcelain", "--", "tools/sapd", "LICENSE"):
        raise ValueError("OneiOS sapd source has local changes")
    if hashlib.sha256(archive.read_bytes()).hexdigest() != UNICORN_SHA256:
        raise ValueError("Unicorn 2.1.4 source archive digest mismatch")


def export_source(source, destination):
    """Build and package from one immutable checkout snapshot."""
    archive = destination.parent / "oneios-source.tar"
    with archive.open("wb") as output:
        subprocess.run(["git", "-C", str(source), "archive", ONEIOS,
                        "tools/sapd", "LICENSE"], check=True, stdout=output)
    destination.mkdir()
    with tarfile.open(archive) as bundle:
        bundle.extractall(destination, filter="data")
    return archive


def snapshot_archive(archive, destination):
    contents = archive.read_bytes()
    if hashlib.sha256(contents).hexdigest() != UNICORN_SHA256:
        raise ValueError("Unicorn 2.1.4 source archive digest mismatch")
    destination.write_bytes(contents)


def signed_record(binary, architecture="arm64"):
    if binary.is_symlink() or not binary.is_file():
        raise ValueError("missing regular component output")
    if run("xcrun", "lipo", "-archs", binary) != architecture:
        raise ValueError(f"component must be a thin {architecture} iOS image")
    run("codesign", "--verify", "--strict", binary)
    info = subprocess.run(["codesign", "-d", "--verbose=4", str(binary)],
                          check=True, text=True, capture_output=True)
    cdhash = re.search(r"^CDHash=([0-9a-fA-F]{40})$", info.stderr, re.MULTILINE)
    if not cdhash:
        raise ValueError("verified output has no CodeDirectory hash")
    return {"file": binary.name, "sha256": hashlib.sha256(binary.read_bytes()).hexdigest(),
            "cdhash": cdhash.group(1).lower(), "architecture": architecture,
            "intended_guest_path": "/usr/libexec/" + binary.name}


def build_appleid(source, output):
    """Build the pinned, licensed consumer rather than renaming another shim."""
    binary = output / "liboneios-appleid.dylib"
    run("xcrun", "--sdk", "iphoneos", "clang++", "-arch", "arm64e",
        "-miphoneos-version-min=16.5", "-std=c++17", "-O2", "-fobjc-arc", "-fblocks",
        "-dynamiclib", "-framework", "Foundation", "-framework", "CoreFoundation",
        "-framework", "Security", "-lz", source / "tools/sapd/compat/OneiOSAppleID.mm",
        "-install_name", "/usr/libexec/liboneios-appleid.dylib", "-o", binary)
    # Keep the constructor: it registers for the real framework image loads.
    commands = run("xcrun", "otool", "-l", binary)
    initializer = None
    for section in commands.split("Section"):
        name = re.search(r"sectname\s+(__mod_init_func|__init_offsets)\b", section)
        size = re.search(r"\bsize\s+(0x[0-9a-fA-F]+)", section)
        if name and size and int(size.group(1), 16) > 0:
            initializer = name.group(1)
            break
    if not initializer:
        sections = re.findall(r"sectname\s+(\S+)", commands)
        raise ValueError("Apple ID consumer has no load constructor: " + ", ".join(sections))
    exports = run("xcrun", "nm", "-gU", binary)
    for name in ("oneios_appleid_roles_for_process", "oneios_appleid_activate_store_signing"):
        if name not in exports:
            raise ValueError(f"Apple ID consumer is missing {name}")
    run("codesign", "--force", "--sign", "-", "--identifier",
        "org.mapledroid.appleid-compat", binary)
    return dict(signed_record(binary, "arm64e"), transport="sap-http-8099",
                next_unix_relay_compatible=False, account_login_verified=False,
                catalogue_verified=False, initializer_section=initializer,
                source="tools/sapd/compat/OneiOSAppleID.mm")


def build(source, archive, output):
    source_check(source, archive)
    if output.exists():
        raise ValueError("output already exists; choose a new output directory")
    sdk = run("xcrun", "--sdk", "iphoneos", "--show-sdk-path")
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="sapd-build-", dir=output.parent) as temporary:
        work = Path(temporary)
        source_snapshot = work / "oneios"
        source_archive = export_source(source, source_snapshot)
        applied_patches = []
        for patch in SOURCE_PATCHES:
            copied = work / patch.name
            shutil.copy2(patch, copied)
            run("patch", "--batch", "--fuzz=0", "-d", source_snapshot, "-p1", "-i", copied)
            applied_patches.append(copied)
        archive_snapshot = work / "unicorn-2.1.4.tar.gz"
        snapshot_archive(archive, archive_snapshot)
        with tarfile.open(archive_snapshot) as bundle:
            bundle.extractall(work / "source", filter="data")
        unicorn = work / "source/unicorn-2.1.4"
        patch = source_snapshot / "tools/sapd/patches/unicorn-ios.patch"
        with patch.open() as patch_input:
            run("patch", "-d", unicorn, "-p1", stdin=patch_input)
        native = work / "unicorn"
        run("cmake", "-S", unicorn, "-B", native, "-G", "Ninja",
            "-DCMAKE_BUILD_TYPE=Release", "-DBUILD_SHARED_LIBS=OFF", "-DUNICORN_ARCH=x86",
            "-DUNICORN_BUILD_TESTS=OFF", "-DUNICORN_INSTALL=OFF", "-DCMAKE_SYSTEM_NAME=iOS",
            "-DCMAKE_OSX_ARCHITECTURES=arm64", f"-DCMAKE_OSX_SYSROOT={sdk}",
            "-DCMAKE_OSX_DEPLOYMENT_TARGET=16.5")
        run("cmake", "--build", native, "--parallel", "3")
        environment = dict(os.environ, SDKROOT=sdk, IPHONEOS_DEPLOYMENT_TARGET="16.5",
                           SAPD_UNICORN_LIB=str(native / "libunicorn.a"),
                           CARGO_TARGET_DIR=str(work / "target"))
        manifest = source_snapshot / "tools/sapd/Cargo.toml"
        run("cargo", "build", "--release", "--locked", "--manifest-path", manifest,
            "--target", "aarch64-apple-ios", "-j", "3", env=environment)
        kit = work / "kit"
        kit.mkdir()
        binary = kit / "sapd-ios"
        shutil.copy2(work / "target/aarch64-apple-ios/release/sapd", binary)
        run("codesign", "--force", "--sign", "-", "--identifier", "org.mapledroid.sapd",
            "--entitlements", source_snapshot / "tools/sapd/sapd-ent.plist", binary)
        records = [dict(signed_record(binary), transport="sap-http-8099",
                        resolver="net.idroid.resolve4")]
        companion = kit / "liboneios-fairplay.dylib"
        run("xcrun", "--sdk", "iphoneos", "clang", "-arch", "arm64e",
            "-miphoneos-version-min=16.5", "-O2", "-fblocks", "-dynamiclib",
            "-framework", "CoreFoundation", "-framework", "IOKit",
            source_snapshot / "tools/sapd/fairplay_serve.c", "-install_name",
            "/usr/libexec/liboneios-fairplay.dylib", "-o", companion)
        run("codesign", "--force", "--sign", "-", "--identifier",
            "org.mapledroid.fairplay-companion", companion)
        records.append(dict(signed_record(companion, "arm64e"), transport="oneios-iokit-relay",
                            next_unix_relay_compatible=False, selector_handler="not-implemented"))
        records.append(build_appleid(source_snapshot, kit))
        # The statically linked Unicorn has GPL-2.0 obligations. Keep the exact
        # public source, patches, locked Rust dependencies and build recipe.
        corresponding = work / "corresponding-source"
        corresponding.mkdir()
        original = corresponding / "oneios.tar"
        shutil.copy2(source_archive, original)
        shutil.copy2(archive_snapshot, corresponding / "unicorn-2.1.4.tar.gz")
        shutil.copy2(Path(__file__), corresponding / "build-store-components.py")
        (corresponding / "store-components").mkdir()
        for patch in applied_patches:
            shutil.copy2(patch, corresponding / "store-components" / patch.name)
        for name in COMPONENT_NOTICES:
            shutil.copy2(HTTP_PATCH.parent / name, corresponding / "store-components" / name)
            shutil.copy2(HTTP_PATCH.parent / name, kit / name)
        vendor_config = run("cargo", "vendor", "--locked", "--manifest-path", manifest,
                            corresponding / "vendor")
        (corresponding / "vendor-config.toml").write_text(
            vendor_config.replace(str(corresponding / "vendor"), "vendor") + "\n")
        with tarfile.open(kit / "corresponding-source.tar.gz", "w:gz") as destination:
            destination.add(corresponding, arcname="source")
        shutil.copy2(source_snapshot / "LICENSE", kit / "LICENSE.OneiOS")
        shutil.copy2(unicorn / "COPYING", kit / "COPYING.Unicorn")
        (kit / "manifest.json").write_text(json.dumps({
            "schema": 1, "oneios_commit": ONEIOS, "unicorn_archive_sha256": UNICORN_SHA256,
            "oneios_patches": [{"file": "store-components/" + patch.name,
                                "sha256": hashlib.sha256(patch.read_bytes()).hexdigest()}
                               for patch in applied_patches],
            "artifacts": records, "apple_assets_included": False,
            "runtime_enabled": False, "apk_ready": False,
            "remaining_dependencies": ["guest validation of the built Apple ID consumer",
                                       "request-triggered bounded service lifecycle",
                                       "native FairPlay selector handler and transport adapter"],
        }, indent=2) + "\n")
        # Publish only a complete signed kit, never a stub or a half-built file.
        kit.rename(output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--oneios", type=Path, required=True)
    parser.add_argument("--unicorn-archive", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        build(args.oneios.resolve(), args.unicorn_archive.resolve(), args.output.resolve())
    except (ValueError, OSError, subprocess.CalledProcessError) as error:
        if isinstance(error, subprocess.CalledProcessError):
            print(error.stderr or "build command failed", file=__import__("sys").stderr)
        parser.exit(1, f"store-components: {error}\n")


if __name__ == "__main__":
    main()
