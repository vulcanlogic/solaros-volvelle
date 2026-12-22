# Volvelle for SolarOS

This repository carries the SolarOS module family for Volvelle. You build it beside a SolarOS firmware checkout and two sibling module checkouts. The module family installs with one `pkg install volvelle` command and gives SolarOS the Volvelle shell.

The platform plan is the normative document for the architecture. It lives in the Volvelle monorepo at `docs/platform_solaros.md`, on the Reticulum network at `rns://3ea5aad068a337670f5bb8073226adb4/public/volvelle`. Read it before you change this code. This README states what this repository gives, how you build it, and the current status.

## Terms

- **SolarOS**: the ESP32-S3 operating environment with a shell, sessions, background jobs, and signed native-module packaging.
- **app**: a resumable foreground module. The `volvelle` app carries the whole shell.
- **job**: a background module that stays loaded until you stop it. The `volvelle-spool` job owns custody.
- **library**: code a worker loads. The `messaging-volvelle` library projects contacts and messages.
- **spool**: the RRCP job and notice queue: `spool/out/`, `spool/in/`, and `spool/ctl`.
- **custody**: the background RRCP and RNS store-and-forward service.
- **VM**: the Uxn virtual machine. The app hosts two VMs.

## The modules

| Module | Type | Purpose |
| --- | --- | --- |
| `volvelle` | app, lifecycle ABI 2 | The resumable GUI app. It hosts the two VMs, the File device, the `sys/` tree, and the E1 TCP transports. It opens `.rom` files. |
| `volvelle-spool` | job, lifecycle ABI 1 | The background worker. It owns RRCP store-and-forward, microReticulum custody, the radio claims, and the host graph runtime. |
| `messaging-volvelle` | library, lifecycle ABI 1 | The provider library the spool worker loads. It writes into the SolarOS contacts and messages stores. The projection is opt-in at runtime. |

The app and the job talk through the filesystem. They send no inter-process messages. The job drains `spool/out/` and fills `spool/in/`. The app and the ROMs read the state files the job writes.

One Reticulum engine exists per install: the spool job and the `reticulum` worker of the solaros-reticulum module drive the same `messaging-reticulum` library and the same identity. Starting both at once is a resource-ownership conflict, an explicit error through SolarOS exclusive claims, never a silent second stack.

## Install

You sideload the artifacts, or you install from a matching catalog:

1. Install the three artifacts into `/modules`.
2. Run `pkg install volvelle` on the device.
3. Launch the shell by name, or open a `.rom` file in `Files`, or run `session create volvelle display0 [args]`.
4. Put a `job start volvelle-spool` line into `/.shell/startup`. Custody then restarts after a deep-sleep reboot.

See [docs/build.md](docs/build.md) for the artifact paths and the catalog build.

## Build

You need the sibling checkouts and the ESP32-S3 toolchain:

- `../solar_os`: the firmware checkout. The build discovers it there and accepts `SOLAROS_FIRMWARE_PROJECT_DIR` as an override.
- `../solaros-uxn`: [the Uxn module](https://github.com/vulcanlogic/solaros-uxn). This checkout follows its seam shape and its test conventions.
- `../solaros-reticulum`: [the networking module](https://github.com/vulcanlogic/solaros-reticulum). It owns the one Reticulum engine and identity (the SolarOS Credentials record of the `reticulum` provider instance); the spool job builds against the engine's public ABI headers from this checkout and drives the installed library at runtime.

Build the packages:

1. Put `xtensa-esp32s3-elf-gcc` on `PATH`.
2. Run `cmake -B build/volvelle packages/volvelle`.
3. Build the `elf` target.
4. Repeat steps 2 and 3 for `packages/volvelle-spool` and the `typed_elf` target.
5. Repeat steps 2 and 3 for `packages/messaging-volvelle` and the `typed_elf` target.

Each build verifies the ELF relocations and imports through the firmware component builder. The system chrome ROMs (status, launcher) assemble on the host with the vendored stock `uxnasm` and embed into the app ELF.

See [docs/build.md](docs/build.md) for the detailed procedure and the troubleshooting notes.

## Tests

The tests run on the host before any device bring-up:

1. Change into `tests/`.
2. Run `make test`.

The suite covers the app adapter, the HAL key mapping, the path sandbox, the plumb grammar, and the spool message grammar. The app adapter compiles the real module against the public firmware headers, boots a test ROM, and drives the event loop to a bounded close.

## Status

The module family is a work in progress. Each package README records what is implemented and what the next bring-up slice adds:

- [packages/volvelle/README.md](packages/volvelle/README.md)
- [packages/volvelle-spool/README.md](packages/volvelle-spool/README.md)
- [packages/messaging-volvelle/README.md](packages/messaging-volvelle/README.md)

The device bring-up plan, the recorded experiments, and the recorded platform limitations are in [docs/bring-up.md](docs/bring-up.md).

## Vendoring

The vendored trees live under `vendor/` and keep their upstream licenses. Each tree records its provenance and every local change in a `README.solaros.md`. Re-syncing a vendored tree is a deliberate re-vendoring act with a fresh commit from the monorepo. Agents never edit vendored sources in place. See `AGENTS.md`.

## License

The module sources carry the European Union Public Licence 1.2 (EUPL-1.2). The modules are separate dynamically-loaded artifacts that speak versioned SolarOS service tables. No SolarOS source is aggregated into them. See [LICENSE.md](LICENSE.md).
