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
# the vendored host layer; VOLVELLE_NO_AUDIO omits the Audio device, the
# platform DEFAULT for constrained boards. The spool job compiles only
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
        "src/volvelle_strip.c",
        "vendor/volvelle/host/factotum.cpp",
        "vendor/volvelle/crypto/Crypto.cpp",
        "vendor/volvelle/crypto/Hash.cpp",
        "vendor/volvelle/crypto/GCM.cpp",
        "vendor/volvelle/crypto/GHASH.cpp",
        "vendor/volvelle/crypto/GF128.cpp",
        "vendor/volvelle/crypto/AESCommon.cpp",
        "vendor/volvelle/crypto/AES128.cpp",
        "vendor/volvelle/crypto/AES256.cpp",
        "vendor/volvelle/crypto/AES192.cpp",
        "vendor/volvelle/crypto/BlockCipher.cpp",
        "vendor/volvelle/crypto/AuthenticatedCipher.cpp",
        "vendor/volvelle/crypto/SHA256.cpp",
        "vendor/volvelle/crypto/HKDF.cpp",
        "vendor/volvelle/crypto/RNG.cpp",
        "vendor/volvelle/crypto/Ed25519.cpp",
        "vendor/volvelle/crypto/SHA512.cpp",
        "vendor/volvelle/crypto/BigNumberUtil.cpp",
        "vendor/volvelle/crypto/ChaCha.cpp",
        "vendor/volvelle/crypto/ChaChaPoly.cpp",
        "vendor/volvelle/crypto/Poly1305.cpp",
        "vendor/volvelle/crypto/Cipher.cpp",
        "vendor/volvelle/crypto/Curve25519.cpp",
    ],
    "volvelle-spool": [
        "src/volvelle_spool.c",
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
    "volvelle": ["VOLVELLE_NO_AUDIO=1"],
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
    entries = []
    for name, data in roms:
        body = ",".join(f"0x{byte:02x}" for byte in data)
        entries.append(
            f'{{"{name}", (const unsigned char[]){{{body}}}, {len(data)}}}')
    source = """/* Generated by build.py; do not edit. The system chrome ROMs,
 * assembled on the host with the vendored stock uxnasm (the
 * stock-tooling invariant: assembly happens upstream of the device). */
#include "volvelle_roms.h"
"""
    source += "static const volvelle_embedded_rom_t volvelle_rom_table[] = {\n"
    source += "\n".join(entries) + "\n};\n"
    source += "const volvelle_embedded_rom_t *volvelle_embedded_roms = volvelle_rom_table;\n"
    source += f"const size_t volvelle_embedded_rom_count = {len(roms)};\n"
    path = staging / "src" / "volvelle_roms.c"
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(source)
    return "src/volvelle_roms.c"


def stage(package: str, staging: Path) -> None:
    shutil.copy2(HERE / "packages" / package / "module.toml",
                 staging / "module.toml")
    for relative in SOURCES[package]:
        relative = relative.split("@", 1)[0]
        source = HERE / relative
        target = staging / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, target)
    stage_tree(HERE / "vendor" / "volvelle" / "host", staging / "vendor" / "volvelle" / "host")
    if(package == "volvelle"):
        # The Factotum SolarOS adaptation, applied over the vendored
        # sources (recorded in the vendoring note; never edited in place).
        subprocess.run(["git", "apply", "--no-index", "--whitespace=error",
                        str(FACTOTUM_PATCH)], cwd=staging / "vendor" / "volvelle",
            env={**os.environ, "GIT_CEILING_DIRECTORIES": str(staging)},
            check=True)
        crypto = staging / "vendor" / "volvelle" / "crypto"
        crypto.mkdir(parents=True, exist_ok=True)
        for source in CRYPTO_SOURCES:
            shutil.copy2(HERE / "vendor" / "volvelle" / "crypto" / source,
                         crypto / source)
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


def build(package: str, firmware: Path, output: Path, cc: Path, jobs: int) -> None:
    sys.path.insert(0, str(firmware / "scripts"))
    from build_native_component import HOST_IMPORTS, support_module

    verify = support_module(f"{package}_elf_verify", firmware / "modules/espdl/verify.py")
    manifest = tomllib.loads((HERE / "packages" / package / "module.toml").read_text())
    sdk = firmware / "include"
    prefix = str(cc).removesuffix("gcc")
    common = [
        "-Os", "-g0", "-std=gnu11", "-fPIC", "-fvisibility=hidden",
        "-ffunction-sections", "-fdata-sections", "-fno-common",
        "-fno-unwind-tables", "-fno-asynchronous-unwind-tables",
        "-Wall", "-Wextra", "-Werror",
    ]
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=f".{package}-", dir=output) as staging_name:
        staging = Path(staging_name)
        stage(package, staging)
        sources = list(SOURCES[package])
        if package == "volvelle":
            # The system chrome ROMs assemble on the host and embed into
            # the ELF; the sys/roms tree serves them to the guests.
            roms = assemble_system_roms(output)
            sources.insert(0, roms_source(roms, staging))
        includes = ["-I" + str(staging / relative) for relative in INCLUDE_DIRS[package]]
        includes.append("-I" + str(sdk))
        includes.extend(f"-D{define}" for define in DEFINES.get(package, []))
        cxx = Path(str(cc).removesuffix("gcc") + "g++")
        compiles = []
        for index, relative in enumerate(sources):
            source_defines = []
            if "@" in relative:
                relative, variant = relative.split("@", 1)
                source_defines.extend(f"-D{define}"
                    for define in SOURCE_DEFINES.get(f"{relative}@{variant}", []))
            else:
                source_defines.extend(f"-D{define}"
                    for define in SOURCE_DEFINES.get(relative, []))
            obj = staging / f"{index}-{Path(relative).stem}.o"
            # The vendored trees carry their own warning policy; only the
            # glue compiles with -Wall -Wextra -Werror.
            strict = relative.startswith("src/")
            compiler = cxx if relative.endswith(".cpp") else cc
            language = ["-std=gnu++17", "-fno-exceptions", "-fno-rtti",
                        "-fno-threadsafe-statics"] if relative.endswith(".cpp") else []
            flags = common if strict else common[:2] + ["-w"]
            compiles.append(([str(compiler), *language, *flags, *includes,
                              *source_defines, "-c",
                              str(staging / relative), "-o", str(obj)], obj))
        pending = list(compiles)
        running = []
        while pending or running:
            while pending and len(running) < jobs:
                command, obj = pending.pop(0)
                running.append((subprocess.Popen(command), command))
            process, command = running.pop(0)
            if process.wait() != 0:
                raise SystemExit("compile failed: " + " ".join(command[:2]))
        objects = [obj for _, obj in compiles]

        bundle = staging / f"{package}.o"
        local = staging / f"{package}-local.o"
        run(cc, "-nostdlib", "-r", "-Wl,-u,main", *objects,
            "-Wl,--start-group", "-lm", "-lc", "-lgcc", "-Wl,--end-group",
            *(["-lstdc++", "-lgcc_s"] if package == "volvelle" else []),
            "-o", bundle)
        symbol = "main"
        run(prefix + "objcopy", f"--keep-global-symbol={symbol}",
            "--remove-section=.eh_frame*",
            "--set-section-flags", ".rodata*=alloc,load,data,contents", bundle, local)
        artifact = staging / manifest["artifact"]
        run(cc, "-nostdlib", "-nostartfiles", "-shared",
            "-Wl,-Bsymbolic,--gc-sections,-e,main",
            "-Wl,--export-dynamic-symbol=main",
            "-Wl,-T," + str(firmware / "modules/espdl/layout.ld"),
            local, "-o", artifact)
        run(prefix + "strip", "--strip-unneeded", artifact)
        verify.remove_noop_relocations(artifact)
        imports = verify.verify(artifact, HOST_IMPORTS)
        host_abi = ("solar_os_native_job_host_v1" if package == "volvelle-spool"
                    else "solar_os_native_library_host_v1" if package == "messaging-volvelle"
                    else "solar_os_native_host_v1")
        if host_abi not in imports:
            raise SystemExit(f"{package} did not import {host_abi}")

        check = staging / "elf-check"
        run("cc", "-std=c11", "-O2", "-include", "stdbool.h",
            "-I" + str(firmware / "tests/host"), "-I" + str(sdk),
            "-I" + str(firmware / "src/services"),
            firmware / "scripts/native_component_check.c",
            firmware / "src/services/solar_os_native_elf.c", "-o", check)
        run(check, artifact, manifest["id"], str(manifest["lifecycle_abi"]))
        artifact.replace(output / artifact.name)
    size = (output / manifest["artifact"]).stat().st_size
    print("%s: %d bytes, imports %s" % (output / manifest["artifact"], size,
                                        ", ".join(sorted(imports))))


def run(*args):
    subprocess.run([str(a) for a in args], check=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--package", required=True, choices=sorted(SOURCES))
    parser.add_argument("--firmware", type=Path, required=True,
                        help="a SolarOS checkout (nilseuropa/solar_os)")
    parser.add_argument("--cc",
                        default=shutil.which("xtensa-esp32s3-elf-gcc") or "xtensa-esp32s3-elf-gcc")
    parser.add_argument("--output", type=Path, default=None)
    parser.add_argument("--jobs", type=int, default=8)
    args = parser.parse_args()
    output = args.output or HERE / "build" / args.package
    build(args.package, args.firmware.resolve(), output.resolve(), Path(args.cc), args.jobs)
