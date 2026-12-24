# Bring-up

This document records the device bring-up plan, the experiments, and the platform limitations for the Volvelle SolarOS modules. The platform plan states the normative duties. This document records where we stand on the device. Update it as you retire each item.

## Bring-up order

Do the experiments in this order. Each one retires an implementation risk before later work builds on it.

1. **Service-table admission for job executions.** The `radio` and `stream.tcp` tables are public ABI, but the runtime grants decide what an execution can call. Write one hello-job that claims a radio, opens a TCP stream, and publishes to the inbox. Verify all three. Record whether the `stream.tcp` endpoint limit is per execution or firmware global.
2. **Provider-library lease and projection deltas.** Extend the hello-job with the `messaging-volvelle` shape. Load the library from the worker, register the class, allocate the instance, upsert one discovered contact, publish one inbound message, and drain one outbox send. Confirm the struct minima at or above the `messaging-reticulum` values. Record what `upsert_discovered` writes over a user-renamed contact.
3. **ELF and PSRAM budgets.** The load cap is 2 MiB into executable PSRAM. Measure the three artifacts and the guest state on the smallest target. The current manifest minima are estimates: the app declares 512 KiB PSRAM, the job declares none yet. Measure, then correct the manifest.
4. **`stream.tcp` runtime semantics.** The E1 mapping classifies an unresolvable host as `0x01`, a refused dial as `0x02`, and a slow dial through a 3 s connect window. Exercise a round-trip on QEMU before the corpus adapter depends on it. The app glue re-claims the stream by endpoint name today. Verify the open-versus-connect separation on the real ABI.
5. **E-paper refresh fidelity.** The presenter owns refresh modes. Confirm the presenter diffs submitted frames. If it does not, record the full-frame submit cost.

## QEMU conformance adapter

The SD31 driver contract maps onto the SolarOS QEMU targets:

| Driver clause | SolarOS-QEMU equivalent |
| --- | --- |
| `--root <dir>` | QEMU hostfs bound to the data root |
| `--headless` | `qemu_esp32s3` headless target |
| `--single-rom <path>` | `volvelle <path>` over the QEMU serial console |
| Input injection | the QEMU input protocol |
| Assertions | hostfs file state and serial output |

The host adapter test in `tests/` covers the same shape on the host today. The corpus ROMs run unchanged. The runner installs AgentTest, and stock hosts never implement it.

## Recorded platform limitations

- **No radio wake source.** SolarOS wakes from deep sleep on KEY, armed RTC, or RESET only. A grade-0 arrival surfaces at the next wake. It never wakes the device.
- **Coalesced wakes.** A suspended session executes nothing. The job keeps the state files fresh, so a wake renders current content. The update latency, not the content, degrades.
- **Path bound.** The firmware path limit is 160 bytes against the Volvelle 256-byte limit. A ROM-visible name whose resolved path exceeds the limit fails as the missing-path behavior.
- **Read-session pinning.** The `fs` table has no stream primitive. The module emulates the pin with a stat identity check per chunk. A file replaced without size or mtime movement can slip past the check. This is narrower than the spec guarantee and is recorded.
- **Coexistence flash cost.** The `uxn` module and this module carry separate copies of a Uxn core. The cost is flash only. Runtime coexistence is gated by the radio-claim and opener-precedence rules.

## Continuous integration

The CI workflow runs the host tests and the static checks on every push and pull request. It checks out the upstream firmware headers shallowly and passes the path through `SOLAROS_FIRMWARE_PROJECT_DIR`.

The device-build job lands with the release planning: it needs the ESP32-S3 toolchain in CI and a matching firmware environment, and it decides how the artifacts reach a signed catalog.

## The app artifact's import-closure blocker

The app artifact does not build through the component builder yet. Two
layers block it:

1. **The C library set.** The spool job and the library close their
   imports through `volvelle_libc.cpp` (the heap over the memory
   service, stdio over the fs service) and `volvelle_compat.h`
   (the string and search helpers). The app layer needs the same
   treatment for the remaining set: the vendored host files (context.c,
   rom_meta.c, status_vm.c) still call fopen/fgets/qsort/strtok and the
   like; the shim TU now covers them but the build needs the manifest
   sources extended and the string set moved into the shim.

2. **The C++ runtime.** The Factotum agent (`factotum.cpp`) uses
   std::string, std::map, try/catch, and the C++ exception machinery.
   The component builder rejects the C++ imports at the raw-object
   stage. The livescript module solves this by compiling with
   `-fno-exceptions` and defining its own C++ runtime (new/delete, the
   __cxa_* hooks) over the services. The Factotum layer needs the same
   treatment: the std::string and std::map usage becomes bounded char
   buffers and open-addressed maps, the try/catch becomes error
   returns, and the RNGClass global (the one remaining .ctors source)
   becomes a lazy local. This is the recorded design decision: the
   Factotum C++ layer ports to the embedded subset before the app
   artifact builds.

The app artifact does not build through the component builder yet: the
builder closes the component's imports to the SolarOS host ABI plus the
mem and str set, and the app layer still calls the C library directly
(stdio in the seam implementation and the vendored host files, qsort,
localtime, clock_gettime, getenv). The spool job and the library build
and verify through the same builder (the spool glue moved onto the
`volvelle_compat.h` helpers, and the core's stdio went through the
`uxn_platform_*` seam). The app needs the same treatment: the vendored
host layer's file, time, and sort calls route through the services
(fs, time, and hand-rolled bounded sorts) or compile out. Recorded as
the first item of the next session; the experiments follow it.

## Known regression, under tracing

The seam port (the core's filesystem layer onto the `uxn_platform_*`
calls) broke the launcher's File-read capture path in the smoke-app
scenario: the context ring stays empty after the launch-contract swap,
and the context store does not write. The single-ROM smoke scenario,
the bare adapter, and the full suite otherwise pass. The suspect is the
per-device directory cursor and the read-ahead interaction in the app's
`uxn_platform_file_read`/`dir_entry`; the next session re-traces with
the seam tracing guards and fixes the capture before the context slice
is trusted on device.

## Recorded platform decisions

- **One Reticulum stack per install.** The volvelle-spool job carries no RNS identity of its own. It loads the `messaging-reticulum` provider library and drives the same engine the solaros-reticulum worker uses. The identity lives in the SolarOS Credentials record of the `reticulum` provider instance, load-or-minted by the engine. The `/flash/volvelle/host/` store keeps no RNS identity. Starting the `reticulum` worker and `volvelle-spool` together stays a resource-ownership conflict, one engine at a time.
- **The SolarOS plumb service is the dispatcher.** When the plumb service is present, ROM-originated `sys/plumb` messages post to it and the app registers as the `volvelle` target with the data root as its open directory. When the service is absent, the messages drop with a host-side log and the ROMs see the `[ NO PLUMB ]` degradation. The open-file contract also works standalone: any producer can stage `open` into the data root, and the delivery path is the same.



## Open items

These decisions belong to the user. Do not act on them unilaterally:

- The release flow: versioning, changelog, artifact publication, and the signed catalog. This needs planning before any release job enters the CI workflow.
- The T-Deck Max board profile upstream in SolarOS.
- The `.rom` opener precedence when both the `uxn` module and `volvelle` are installed.
- The signed-catalog entry for the module family.
- The rebase of the vendored core onto the `solaros-uxn` seam. See the vendoring note in `vendor/volvelle/README.solaros.md` for why this checkout keeps the portable core today.
