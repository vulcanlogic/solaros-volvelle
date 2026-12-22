# volvelle-spool

The `volvelle-spool` package builds the job module: the resident background worker that owns RRCP store-and-forward, microReticulum custody, the radio claims, and the host graph runtime. The interface to the `volvelle` app is the filesystem, with no inter-process messages. The platform plan states the architecture. This README records the implementation status.

## What this module does

The job runs while the shell is suspended, locked, or closed. It drains `spool/out/` and fills `spool/in/`. It materializes `spool/ctl` and the `sys/` state files. It syncs over both bearers: mesh radio with its exclusive claim, and TCP to the propagation and transport nodes. It dials on a schedule and drops the link, because store-and-forward has no immediacy.

## Implemented

- The job ABI 1 registration with the scheduler name `volvelle-spool`.
- The power-mapped cadence: charging drains continuously, discharging paces (1000 ms, 60 s, and 600 s intervals by power profile).
- The `spool/out/` drain with the message completeness rule. Incomplete files reject and delete, never retry.
- The `spool/ctl` materialization with the honest degradation vocabulary.
- The optional `inbox` service lookup for device-level attention.

## Not implemented yet

- The microReticulum custody: the identity load, the propagation-node fetch windows, the TCP-side RRCP, and the courier sneakernet imports.
- The exclusive radio claims and the one-stack-one-radio-owner rule against the `reticulum` worker.
- The host graph runtime on the vendored MicroFlo.
- The contact mirror and the message projection through `messaging-volvelle`.
- The `sys/rns/state`, `sys/radio/state`, and `sys/power/stat` writers.
- The quiet-hours schedule from `sys/clock/ctl` and the grade-0 handling.

The vendored C++ engine set (MicroFlo, microReticulum, RRCP, Dacar) is staged at build time from the `solaros-reticulum` checkout, but the build does not link it into this artifact yet.

## Tests

The spool message grammar test covers the completeness rule. Run `make -C tests test` from the repository root.
