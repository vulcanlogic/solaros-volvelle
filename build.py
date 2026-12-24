#!/usr/bin/env python3
"""Build the Volvelle native modules for SolarOS: the volvelle app, the
volvelle-spool job, and the messaging-volvelle library.

    python3 build.py --package volvelle --firmware PATH/TO/solar_os \
        [--cc xtensa-esp32s3-elf-gcc] [--output build/volvelle]

The ELF links newlib for the pure parts of the C library and defines the
stateful parts on the SolarOS services, so it imports only what the firmware
exports. The firmware's own ELF validator checks each artifact.
"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import tomllib

HERE = Path(__file__).resolve().parent

# The spool job builds against the public ABI headers of the shared
# Reticulum engine, staged from the sibling checkout (the engine itself
# lives in the installed messaging-reticulum library at runtime).
SIBLING_RETICULUM = HERE.parent / "solaros-reticulum"
RETICULUM_ENGINE_HEADERS = (
    "reticulum_control.h", "reticulum_rrcp.h", "reticulum_client.h")

# The Factotum SolarOS adaptation: applied over the vendored sources at
# stage time (the RNS identity left the keystore; see the vendoring note).
FACTOTUM_PATCH = HERE / "patches" / "factotum-solaros.patch"
CRYPTO_SOURCES = (
    "Crypto.cpp", "Hash.cpp", "GCM.cpp", "GHASH.cpp", "GF128.cpp",
    "AESCommon.cpp", "AES128.cpp", "AES256.cpp", "AES192.cpp",
    "BlockCipher.cpp", "AuthenticatedCipher.cpp", "SHA256.cpp",
    "HKDF.cpp", "RNG.cpp", "Ed25519.cpp", "SHA512.cpp",
    "BigNumberUtil.cpp", "ChaCha.cpp", "ChaChaPoly.cpp", "Poly1305.cpp",
    "Cipher.cpp", "Curve25519.cpp")

# Per-package translation units. The app compiles the portable core from
# the vendored host layer, with the Audio device live through the
# foreground synth (the solaros-uxn audio-device design). The spool job compiles only
# its glue: the custody engine lives in the installed messaging-reticulum
# library, and the job drives it through the ABI tables.
# Per-source extra defines (the second, prefixed core instance for the
# status strip; see vendor/volvelle/host/core/instance.h). A source with
# an @variant suffix compiles once per variant.
# The second, prefixed core instance for the status strip. instance.h
# maps the exported surface, but three globals leak through the map
# (screen_wmar2, screen_hmar2, datetime_seconds); the compiler defines
# rename them per instance, so the two VMs never share state.
ST_INSTANCE_DEFINES = [
    "VOLVELLE_INSTANCE_PREFIX=st_",
    "screen_wmar2=st_screen_wmar2",
    "screen_hmar2=st_screen_hmar2",
    "datetime_seconds=st_datetime_seconds",
]

SOURCE_DEFINES = {
    "vendor/volvelle/host/core/uxn2_core.c@st": ST_INSTANCE_DEFINES,
    "vendor/volvelle/host/status_vm.c": ST_INSTANCE_DEFINES,
    "src/volvelle_strip.c": ST_INSTANCE_DEFINES,
}

SOURCES = {
    "volvelle": [
        "src/volvelle_app.c",
        "src/volvelle_fs.c",
        "src/volvelle_hal.c",
        "src/volvelle_plumb.c",
        "src/volvelle_screen.c",
        "vendor/volvelle/host/core/uxn2_core.c",
        "vendor/volvelle/host/core/uxn2_core.c@st",
        "vendor/volvelle/host/status_vm.c",
        "vendor/volvelle/host/rom_meta.c",
        "vendor/volvelle/host/context.c",
        "src/volvelle_libc.cpp",
        "src/volvelle_compat.c",
        "src/volvelle_env.c",
        "src/volvelle_shared.c",
        "src/volvelle_compat.c",
        "src/volvelle_strip.c",
    ],
    "volvelle-spool": [
        "src/volvelle_spool.c",
        "src/volvelle_fs.c",
        "src/volvelle_shared.c",
        "src/volvelle_compat.c",
    ],
    "messaging-volvelle": [
        "src/volvelle_messaging.c",
    ],
}

INCLUDE_DIRS = {
    "volvelle": [
        "src",
        "vendor/volvelle/host",
        "vendor/volvelle/host/core",
        "vendor/volvelle/crypto",
    ],
    "volvelle-spool": [
        "src",
        "engine",
    ],
    "messaging-volvelle": [
        "src",
    ],
}

DEFINES = {
    "volvelle": [],
}


def stage_tree(source: Path, target: Path) -> None:
    if source.is_dir():
        shutil.copytree(source, target, dirs_exist_ok=True)


def assemble_system_roms(output: Path) -> list[tuple[str, bytes]]:
    """Assembles the system chrome ROMs on the host with the vendored stock
    uxnasm when the sources are newer than the artifacts (or the artifacts
    are missing). Returns the embedded (name, bytes) pairs."""
    rom_dir = output / "roms"
    rom_dir.mkdir(parents=True, exist_ok=True)
    uxnasm = HERE / "vendor" / "volvelle" / "uxnasm" / "uxnasm"
    if not uxnasm.exists():
        subprocess.run(["cc", "-std=c11", "-O2", "-o", str(uxnasm),
                        str(uxnasm) + ".c"], check=True)
    roms = []
    for source in ("status/status", "launcher/launcher"):
        name = source.split("/")[1]
        tal = HERE / "vendor" / "volvelle" / "apps" / f"{source}.tal"
        rom = rom_dir / f"{name}.rom"
        if not tal.exists():
            continue
        if not rom.exists() or rom.stat().st_mtime < tal.stat().st_mtime:
            subprocess.run([str(uxnasm), str(tal), str(rom)],
                           stdout=subprocess.DEVNULL, check=True)
        roms.append((name, rom.read_bytes()))
    return roms


def roms_source(roms: list[tuple[str, bytes]], staging: Path) -> str:
    """Generates the embedded-ROM translation unit for one build."""
    source = """/* Generated by build.py; do not edit. The system chrome ROMs,
 * assembled on the host with the vendored stock uxnasm (the
 * stock-tooling invariant: assembly happens upstream of the device). */
#include "volvelle_roms.h"
"""
    tables = []
    pointers = []
    for name, data in roms:
        body = ",".join(f"0x{byte:02x}" for byte in data)
        tables.append(
            f"static const unsigned char volvelle_rom_{name}_bytes[] = {{{body}}};")
        pointers.append(
            f'{{"{name}", volvelle_rom_{name}_bytes, {len(data)}}}')
    source += "\n".join(tables) + "\n"
    source += "static const volvelle_embedded_rom_t volvelle_rom_table[] = {\n"
    source += ",\n".join(pointers) + "\n};\n"
    source += "const volvelle_embedded_rom_t *volvelle_embedded_roms = volvelle_rom_table;\n"
    source += f"const size_t volvelle_embedded_rom_count = {len(roms)};\n"
    path = staging / "src" / "volvelle_roms.c"
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(source)
    return "src/volvelle_roms.c"


def stage(package: str, staging: Path, cc) -> dict:
    manifest = tomllib.loads((HERE / "packages" / package / "module.toml").read_text())
    shutil.copy2(HERE / "packages" / package / "module.toml",
                 staging / "module.toml")
    for relative in SOURCES[package]:
        relative = relative.split("@", 1)[0]
        source = HERE / relative
        target = staging / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, target)
    # the headers the sources include: stage the whole src tree beside them
    stage_tree(HERE / "src", staging / "src")
    stage_tree(HERE / "vendor" / "volvelle" / "host", staging / "vendor" / "volvelle" / "host")
    if(package == "volvelle"):
        # The Factotum SolarOS adaptation, applied over the vendored
        # sources (recorded in the vendoring note; never edited in place).
        applied = subprocess.run(["patch", "-p1"],
            cwd=staging / "vendor" / "volvelle" / "host",
            input=FACTOTUM_PATCH.read_text(),
            capture_output=True, text=True)
        if applied.returncode != 0:
            sys.stderr.write(applied.stdout + applied.stderr)
            raise SystemExit("the Factotum adaptation failed to apply")
        crypto_src = HERE / "vendor" / "volvelle" / "crypto"
        crypto = staging / "vendor" / "volvelle" / "crypto"
        crypto.mkdir(parents=True, exist_ok=True)
        for source in CRYPTO_SOURCES:
            shutil.copy2(crypto_src / source, crypto / source)
        for header in crypto_src.glob("*.h"):
            shutil.copy2(header, crypto / header.name)
        for header in crypto_src.glob("utility/*.h"):
            (crypto / "utility").mkdir(exist_ok=True)
            shutil.copy2(header, crypto / "utility" / header.name)
        # The exception-using C++ layer (the Factotum agent's try/catch and
        # the Crypto lib) compiles here with -fexceptions and archives; the
        # builder's own C++ flags omit exceptions for its manifest sources.
        cxx = str(cc).removesuffix("gcc") + "g++"
        ar = str(cc).removesuffix("gcc") + "ar"
        archive = staging / "volvelle-cxx.a"
        objects = []
        cxx_sources = [staging / "vendor/volvelle/host/factotum.cpp"] + [
            staging / "vendor/volvelle/crypto" / name for name in CRYPTO_SOURCES]
        objcopy = str(cc).removesuffix("gcc") + "objcopy"
        for source in cxx_sources:
            obj = source.with_suffix(".o")
            subprocess.run([cxx, "-std=gnu++17", "-Os", "-g0", "-fPIC",
                "-fvisibility=hidden", "-ffunction-sections", "-fdata-sections",
                "-fno-common", "-fexceptions",
                "-I" + str(staging / "vendor/volvelle/host"),
                "-I" + str(staging / "vendor/volvelle/host/core"),
                "-I" + str(crypto), "-c", str(source), "-o", str(obj)], check=True)
            # strip the C++ lifecycle sections: the component builder rejects
            # raw.o with explicit constructors/destructors (the archive's
            # objects are pure function definitions)
            stripped = obj.with_suffix(".s.o")
            # The Xtensa objcopy fails on a missing --remove-section target.
            # Discover the lifecycle sections first, then strip only those.
            sections = subprocess.run([str(cc).removesuffix("gcc") + "objdump",
                "-h", str(obj)], capture_output=True, text=True).stdout
            removals = []
            for line in sections.splitlines():
                fields = line.split()
                if len(fields) >= 3 and fields[1].startswith(
                    ('.ctors', '.dtors', '.init_array', '.fini_array')):
                    removals.extend(["--remove-section", fields[1]])
            if removals:
                # Two passes: remove the lifecycle sections, then strip the
                # now-unreferenced symbols. The Xtensa objcopy requires the
                # removed section's symbols to be gone too; if the strip
                # fails, keep the original (the builder's final link keeps
                # the ctor sections via layout.ld).
                result = subprocess.run([objcopy, *removals,
                    "--strip-unneeded", str(obj), str(stripped)],
                    capture_output=True)
                if stripped.exists(): objects.append(stripped)
            else:
                objects.append(obj)
        subprocess.run([ar, "rcs", str(archive)] + [str(o) for o in objects],
            check=True)
    if(package == "volvelle-spool"):
        engine_include = staging / "engine"
        engine_include.mkdir(parents=True, exist_ok=True)
        for header in RETICULUM_ENGINE_HEADERS:
            source = SIBLING_RETICULUM / "include" / header
            if(source.exists()):
                shutil.copy2(source, engine_include / header)
            else:
                raise SystemExit(
                    f"missing {source}: the solaros-reticulum sibling checkout "
                    "is required to build volvelle-spool")
    build_table = {
        "entry": "main" if package == "volvelle" else "app_main",
        "sources": [relative.split("@", 1)[0] for relative in SOURCES[package]],
        "include_dirs": INCLUDE_DIRS[package],
    }
    if package == "volvelle":
        roms = assemble_system_roms(output)
        build_table["sources"].append(roms_source(roms, staging))
        build_table["archives"] = ["volvelle-cxx.a"]
    for key in ("sources", "include_dirs"):
        seen, deduped = set(), []
        for name in build_table[key]:
            if name not in seen:
                seen.add(name)
                deduped.append(name)
        build_table[key] = deduped
    defines = dict(DEFINES.get(package, {}))
    for relative, extra in SOURCE_DEFINES.items():
        if not any(r.split("@", 1)[0] == relative for r in SOURCES[package]):
            continue
        for define in extra:
            key, _, value = define.partition("=")
            defines.setdefault(key, value)
    if defines:
        build_table["defines"] = defines
    return build_table


def build(package: str, firmware: Path, output: Path, cc: Path, jobs: int) -> None:
    """Stages the component tree and invokes the firmware's own native
    component builder in external mode: the builder owns the entry
    symbol, the import closure, and the ELF verification."""
    manifest = tomllib.loads((HERE / "packages" / package / "module.toml").read_text())
    output.mkdir(parents=True, exist_ok=True)
    staging_name = tempfile.mkdtemp(prefix=f"volvelle-{package}-", dir=output.parent)
    staging = Path(staging_name)
    component = staging / "component"
    component.mkdir()
    build_table = stage(package, component, cc)
    seen, deduped = set(), []
    for source in build_table["sources"]:
        if source not in seen:
            seen.add(source)
            deduped.append(source)
    build_table["sources"] = deduped

    if package == "volvelle":
        build_table["archives"] = ["volvelle-cxx.a"]
    build_lines = ["\n[build]", f'entry = "{build_table["entry"]}"',
                   "sources = [" +
                   ", ".join(f'"{s}"' for s in build_table["sources"]) + "]",
                   "include_dirs = [" +
                   ", ".join(f'"{s}"' for s in build_table["include_dirs"]) + "]"]
    if build_table.get("defines"):
        build_lines.append("defines = { " + ", ".join(
            f'{k} = "{v}"' for k, v in build_table["defines"].items()) + " }")
    if build_table.get("archives"):
        build_lines.append("archives = [" +
                           ", ".join(f'"{s}"' for s in build_table["archives"]) + "]")
    source_manifest = (HERE / "packages" / package / "module.toml").read_text()
    (component / "module.toml").write_text(source_manifest + "\n".join(build_lines) + "\n")
    subprocess.run([sys.executable,
                    str(firmware / "scripts" / "build_native_component.py"),
                    "--manifest", str(component / "module.toml"),
                    "--target", manifest.get("target", "esp32s3"),
                    "--mode", "external", "--cc", str(cc),
                    "--output", str(output)], check=True)
    size = (output / manifest["artifact"]).stat().st_size
    print("%s: %d bytes" % (output / manifest["artifact"], size))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--package", required=True, choices=sorted(SOURCES))
    parser.add_argument("--firmware", type=Path,
                        default=HERE.parent / "solar_os",
                        help="a SolarOS checkout (nilseuropa/solar_os)")
    parser.add_argument("--cc",
                        default=str(Path.home() / ".platformio/packages/toolchain-xtensa-esp-elf/bin/xtensa-esp32s3-elf-gcc"))
    parser.add_argument("--output", type=Path, default=None)
    args = parser.parse_args()
    output = args.output or HERE / "build" / args.package
    build(args.package, args.firmware.resolve(), output.resolve(), Path(args.cc), 8)
