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
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import tomllib

HERE = Path(__file__).resolve().parent

# The shared networking trees are staged from the solaros-reticulum
# checkout, so the two checkouts track the same pinned revisions.
SIBLING_RETICULUM = HERE.parent / "solaros-reticulum"
RETICULUM_VENDOR_TREES = ("microreticulum", "rrcp", "dacar", "crypto")

# Per-package translation units. The job and library glue are bring-up
# skeletons: the vendored C++ custody set (MicroFlo, microReticulum, RRCP,
# Dacar) is staged beside them but not linked yet, and each package README
# records what is missing. The app compiles the portable core from the
# vendored host layer; VOLVELLE_NO_AUDIO omits the Audio device, the
# platform DEFAULT for constrained boards.
SOURCES = {
    "volvelle": [
        "src/volvelle_app.c",
        "src/volvelle_fs.c",
        "src/volvelle_hal.c",
        "src/volvelle_plumb.c",
        "vendor/volvelle/host/core/uxn2_core.c",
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
    ],
    "volvelle-spool": [
        "src",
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


def stage(package: str, staging: Path) -> None:
    shutil.copy2(HERE / "packages" / package / "module.toml",
                 staging / "module.toml")
    for relative in SOURCES[package]:
        source = HERE / relative
        target = staging / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, target)
    stage_tree(HERE / "vendor" / "volvelle" / "host", staging / "vendor" / "volvelle" / "host")
    if package != "volvelle" and SIBLING_RETICULUM.is_dir():
        for tree in RETICULUM_VENDOR_TREES:
            stage_tree(SIBLING_RETICULUM / "vendor" / tree,
                       staging / "vendor" / tree)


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
        includes = ["-I" + str(staging / relative) for relative in INCLUDE_DIRS[package]]
        includes.append("-I" + str(sdk))
        includes.extend(f"-D{define}" for define in DEFINES.get(package, []))
        compiles = []
        for index, relative in enumerate(SOURCES[package]):
            obj = staging / f"{index}-{Path(relative).stem}.o"
            # The vendored trees carry their own warning policy; only the
            # glue compiles with -Wall -Wextra -Werror.
            strict = relative.startswith("src/")
            flags = common if strict else common[:2] + ["-w"]
            compiles.append(([str(cc), *flags, *includes, "-c",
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
            "-Wl,--start-group", "-lm", "-lc", "-lgcc", "-Wl,--end-group", "-o", bundle)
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
