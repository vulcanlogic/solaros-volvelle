# Volvelle vendoring provenance

Vendored from the Volvelle monorepo (`rns://3ea5aad068a337670f5bb8073226adb4/public/volvelle`, branch `main`) at commit `9fe2bb5` ("Plan SolarOS contacts and messaging
integration in the platform doc"), retrieved 2026-12-22. Module sources are
EUPL-1.2; vendored trees keep their upstream licenses.

This checkout never edits the vendored sources in place. A needed change is
one deliberate re-vendoring act with a fresh commit from the monorepo. The
matching vendoring notes for the shared networking set
(microReticulum, RRCP, Dacar, monocypher) live in the `solaros-reticulum`
checkout; its build stages those trees, so the two checkouts track the same
pinned revisions.

## Trees

- `host/`: the portable host layer from `platform/macos/src`: the
  platform-neutral VM lifecycle and service cadence (`host_core.c`), the
  synthetic `sys/` tree (`sys_tree.c`), the context engine (`context.c`),
  the policy layer, the ROM metadata and frame state helpers, the status
  chrome VM (`status_vm.c`), Factotum (`factotum.cpp`), the host graph
  runtime (`host_graph.cpp`), and the notification spool (`notify.c`). The
  POSIX file adapter (`fs_port_posix.c`) and clock port stay for the host
  tests. The core lives in `host/core/` (`uxn2_core.c`, `uxn2_core.h`,
  `instance.h`): the vendored uxn2 VM and devices with the SDL application
  layer removed. This is the seam every Volvelle host compiles against.
  Local changes so far: none; the bring-up port replaces the POSIX file and
  socket calls with the SolarOS `fs`, `stream`, and `stream.tcp` services
  through a new port file, never by editing these sources. The dual-VM
  build defines three extra per-instance symbol renames on the prefixed
  core instance (`screen_wmar2`, `screen_hmar2`, `datetime_seconds`),
  which the upstream `instance.h` map misses. Recorded observation: the
  macOS host links both instances and silently shares those three
  globals, so the second VM's screen geometry and the Datetime cache
  contaminate across instances there.
- `apps/`: the Volvelle application ROM sources (`launcher`, `status`,
  `notes`, and the test fixtures). The system chrome ROMs
  (`launcher.rom`, `status.rom`) assemble from these sources with the stock
  `uxnasm` before the module embeds them; assembly happens on the host,
  never on the device.
- `lib/`: the shared ROM-side component libraries (`theme.tal`,
  `ui/`, and the rest), vendored from the monorepo `lib/`. The system
  ROM sources include them through the `../../lib/` relative include.
- `fonts/`: the Atkinson and Ceva font sources (`fonts.md` licenses apply).
- `microflo/`: MicroFlo (`modernize` branch), the host graph runtime for the
  E7 contract, licensed MIT. Runs inside the spool worker.
- `uxnasm/`: the stock uxnasm assembler (MIT), used by the host-side
  assembly step only. Never modified.

## Relationship to the solaros-uxn core

The `solaros-uxn` checkout vendors the stock 79K console core
(`uxn_core.h`) behind its `uxn_platform.h` seam. This checkout keeps the
Volvelle portable core (`uxn2_core.c`) because the dual-VM instance scheme
(`instance.h`) and the whole host layer compile against its surface. The
platform plan records the rebase on the upstream seam as an open,
deliberate re-vendoring decision; until the user makes that decision, this
tree is the core.

## The Factotum SolarOS adaptation

`host/factotum.cpp` and `host/factotum.h` compile through
`patches/factotum-solaros.patch`, applied at build time over the vendored
sources. The adaptation records the shared-engine platform decision in
code: the RNS transport identity is gone from the keyring (it lives in
the SolarOS Credentials record of the `messaging-reticulum` engine), the
keyring mints a standalone Ed25519 signing seed for the stamp authority
(`state/keyring/owner.seed`), and the dacar proto — which needs the
Dacar stack that ships inside `messaging-reticulum` — answers
`err bad-proto` until it lands through the engine. The ed25519 and aead
protos, the keyring master chain, and the synthetic `factotum/` session
layer stay intact. The crypto stack comes from `crypto/` (attermann
CryptoLib, MIT).

## The Audio device adaptation

`host/core/uxn2_core.c` and `uxn2_core.h` compile through
`patches/core-audio-solaros.patch`, applied at build time. The patch
replaces the core's SDL audio-output section with the solaros-uxn
audio-device design (the four Varvara voices, Q8 rate LUT, ADSR stages,
one-shot and looping samples) behind the `uxn_platform_audio_*` seam:
the mixer renders on the platform's synth worker under the host mutex,
the synth session opens lazily on the first pitch write, and note-end
vectors marshal to the module event loop through `uxn_cli_audio`. The
patch also exports `core_dei`/`core_deo` (the device dispatch, weak in
prefixed instances) for the platform and the test harness. The fixtures
in `tests/audio_test.c` must match the solaros-uxn branch's audio
fixtures assertion for assertion.

## The filesystem layer seam

The core's filesystem layer routes through the `uxn_platform_*` seam
(the solaros-uxn seam shape): the ROM stream (`rom_open`/`rom_read`/
`rom_close`), stateful File-device calls carrying the device id
(`file_open_read`/`file_open_write`/`file_read`/`file_write`/`file_close`,
plus `dir_entry` with a platform-owned cursor), `file_stat`, `file_delete`,
`file_make_dirs`, and `file_resolve` — the resolved-path containment
(SD37): the platform resolves the joined path against the bound root and
contains it, so the core passes root-relative paths and gets the resolved
absolute path back. The debug tracing compiles out under
`SOLAR_OS_COMPONENT` (the component builder closes imports to the host ABI
plus the mem and str set). `tests/platform_posix.c` is the bare-runner
reference implementation of the seam over plain stdio, and the fixtures
in `tests/audio_test.c` (and the harness stack-leak checks) run against it.
