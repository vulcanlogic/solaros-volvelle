# Build

This guide gives the build procedure for the three artifacts in this repository. Read the README first. The build discovers the firmware checkout at `../solar_os` and accepts `SOLAROS_FIRMWARE_PROJECT_DIR` as an override.

## Terms

- **firmware checkout**: a `nilseuropa/solar_os` clone, buildable for ESP32-S3 with ESP-IDF and the matching toolchain.
- **artifact**: one ELF file the component builder produces: `volvelle.app.elf`, `volvelle-spool.job.elf`, or `messaging-volvelle.library.elf`.
- **component builder**: `scripts/build_native_component.py` from the firmware checkout. It assembles the ELF and verifies its imports and relocations.

## Prerequisites

You need these tools and checkouts:

1. A firmware checkout at `../solar_os`, or set `SOLAROS_FIRMWARE_PROJECT_DIR`.
2. The [`../solaros-uxn`](https://github.com/vulcanlogic/solaros-uxn) and [`../solaros-reticulum`](https://github.com/vulcanlogic/solaros-reticulum) checkouts beside this one.
3. ESP-IDF 6.1.1 or later with GCC 15.2.0.
4. `xtensa-esp32s3-elf-gcc` on `PATH`.
5. CMake 3.16 or later and a host C compiler.

The spool job and the library stage the vendored networking trees from `../solaros-reticulum/vendor/` at build time. The build fails with a clear message when a sibling checkout is missing.

## Build the app

The app artifact is `volvelle.app.elf`:

1. Run `cmake -B build/volvelle packages/volvelle`.
2. Run `cmake --build build/volvelle --target elf`.

The build assembles the system chrome ROMs first. The vendored stock `uxnasm` compiles on the host, then assembles `vendor/volvelle/apps/status/status.tal` and `launcher/launcher.tal` into `build/volvelle/roms/`. The build embeds the ROMs into the ELF and generates the ROM table.

## Build the job

The job artifact is `volvelle-spool.job.elf`:

1. Run `cmake -B build/volvelle-spool packages/volvelle-spool`.
2. Run `cmake --build build/volvelle-spool --target typed_elf`.

The job build stages the spool worker sources and the vendored trees from the sibling checkout. It links only the worker glue today. The custody engine set is staged but not linked. See the package README.

## Build the library

The library artifact is `messaging-volvelle.library.elf`:

1. Run `cmake -B build/messaging-volvelle packages/messaging-volvelle`.
2. Run `cmake --build build/messaging-volvelle --target typed_elf`.

## Build one package directly

CMake calls `build.py` for you. You can call it directly:

```
python3 build.py --package volvelle --firmware /path/to/solar_os \
    --output build/volvelle
```

Use `--package volvelle-spool` or `--package messaging-volvelle` for the other artifacts.

## Install the artifacts

The install paths follow the SolarOS module convention:

| Artifact | Install path |
| --- | --- |
| `volvelle.app.elf` | `/modules/apps/volvelle.elf` |
| `volvelle-spool.job.elf` | `/modules/jobs/volvelle-spool.elf` |
| `messaging-volvelle.library.elf` | beside the spool job as a library |

One `pkg install volvelle` installs all three when they come from a signed catalog. The app declares `bundle_members` for the spool job, and both the app and the job declare `dependencies` on the library. The install order follows the dependency graph the catalog records.

## Upgrade notes

A `pkg upgrade` needs a closed app session and a stopped spool job. The stop releases the provider library lease. The module persists ROM state on every mutation, so a close and reopen is safe.

## Troubleshooting

- The build says `xtensa-esp32s3-elf-gcc is required`. Put the toolchain on `PATH`, or run `build.py` with `--cc`.
- The build says it cannot find the firmware. Set `SOLAROS_FIRMWARE_PROJECT_DIR`.
- The app does not import `solar_os_native_host_v1`. The firmware checkout is too old for the module ABI. Rebase or update the firmware checkout.
- The app has no embedded ROMs. The `tools/assemble_roms.sh` step failed. Run it by hand and read the assembler output.
