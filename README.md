# Volvelle for SolarOS

The ESP32-S3 module family packages the Volvelle shell for
[SolarOS](https://github.com/nilseuropa/solar_os). One `pkg install volvelle`
installs three artifacts:

- `volvelle` (app, lifecycle ABI 2): the resumable GUI app that carries the
  whole shell. It hosts the two Uxn virtual machines, the dual-viewport
  composite, the synthesized `sys/` tree, the File device, Factotum, and the
  E1 TCP transports. SolarOS sees one app named `volvelle` that opens `.rom`
  files.
- `volvelle-spool` (job, lifecycle ABI 1): the resident background worker
  that owns RRCP store-and-forward, microReticulum custody, the radio
  claims, and the host graph runtime. It drains `spool/out/`, fills
  `spool/in/`, and keeps the `sys/` state files fresh while the shell app is
  suspended or closed.
- `messaging-volvelle` (library, lifecycle ABI 1): the provider library the
  spool worker loads. It projects discovered peers and staged messages into
  the SolarOS contacts and messages stores. The projection is opt-in at
  runtime through `sys/config/`.

The interface between the app and the job is the filesystem. There is no
inter-process communication. Read the two-module split, the device mapping,
and the storage layout in the platform plan:
[Volvelle on SolarOS](https://github.com/vulcanlogic/volvelle/blob/main/docs/platform_solaros.md).

## Build

Place this checkout beside the sibling checkouts:

- `../solar_os` on a branch with the native module ABI, buildable for
  ESP32-S3 with ESP-IDF and the matching toolchain on `PATH`.
- `../solaros-uxn`, whose vendored Uxn core, tests, and adapter pattern this
  checkout follows for the app seam.
- `../solaros-reticulum`, whose vendored `microreticulum`, `rrcp`, `dacar`,
  and `crypto` trees this checkout reuses. The spool job shares those pinned
  trees, so the two checkouts track the same networking code.

The build discovers the firmware checkout at `../solar_os` and accepts
`SOLAROS_FIRMWARE_PROJECT_DIR` as an override. This checkout is never a build
target of the firmware tree, and it never edits upstream sources in place.

Configure and build each package with the matching SolarOS toolchain:

1. Set the ESP32-S3 cross compiler on `PATH`
   (`xtensa-esp32s3-elf-gcc`).
2. Run `cmake -B build/volvelle packages/volvelle` and build the `elf`
   target for the app package.
3. Run `cmake -B build/volvelle-spool packages/volvelle-spool` and build the
   `typed_elf` target for the job package.
4. Run `cmake -B build/messaging-volvelle packages/messaging-volvelle` and
   build the `typed_elf` target for the library package.

Each build verifies the ELF's relocations and imports through the firmware
component builder.

To include the signed bundle in a CID catalog build, pass
`--module-root ../solaros-volvelle/packages` beside
`../solaros-uxn/packages` and `../solaros-reticulum/packages`.

## Install

Sideload the artifacts, or install from a matching catalog. One
`pkg install volvelle` installs all three: the app declares
`bundle_members` for the spool worker, and both declare `dependencies` on
`messaging-volvelle`. After install, launch the shell by name, open a `.rom`
file in `Files`, or run `session create volvelle display0 [args]`. A
`job start volvelle-spool` line in `/.shell/startup` restarts custody after
deep sleep.

The app and the `reticulum` worker of solaros-reticulum must not run
concurrently over the same radio. SolarOS exclusive claims make the conflict
an explicit resource-ownership error.

## Source dependencies

The vendored set carries its own licenses under `vendor/`. Each vendored
tree records provenance and every local change in its `README.solaros.md`:

- `vendor/volvelle/`: the portable host layer, the system ROM sources, the
  fonts, and MicroFlo, vendored from the Volvelle monorepo.
- The networking set (`microreticulum`, `rrcp`, `dacar`, `crypto`) is not
  vendored here. The build stages it from `../solaros-reticulum/vendor/`, so
  the two checkouts track the same pinned trees. The Uxn core stays the
  Volvelle portable core (`uxn2_core.c`), the seam every Volvelle host
  compiles against; the recorded option to rebase it on the
  `solaros-uxn` seam stays a deliberate re-vendoring decision.

## Tests

Tests run on the host before device bring-up:

1. Change into `tests/`.
2. Run `make test`.

The suite asserts the app adapter (a test ROM boots and the event loop runs
to a bounded close), the HAL key mapping, the path sandbox, the plumb
re-serialization grammar, and the spool message grammar against the public
headers of the sibling firmware checkout.

## License

Module sources carry the European Union Public Licence 1.2; see
`LICENSE.md`. Vendored trees keep their upstream licenses under `vendor/`.
