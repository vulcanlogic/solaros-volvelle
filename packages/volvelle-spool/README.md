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

## The shared engine

The job carries no RNS stack and no identity of its own. It loads the `messaging-reticulum` provider library — the same engine, and through it the same SolarOS Credentials identity, as the `solaros-reticulum` worker — and drives it through the control and RRCP tables. One Reticulum stack exists per install. Starting the `reticulum` worker and this job together is a resource-ownership conflict, an explicit error through SolarOS exclusive claims. The build compiles only this glue against the engine's public ABI headers from the sibling checkout; the engine ships in the installed library.

## Not implemented yet

- The §7.6-to-RRCP bridge: the route tables that carry `spool/out/<route>/` jobs into the engine's RRCP spool and stage deliveries into `spool/in/`.
- The propagation-node fetch windows, the TCP-side RRCP dials, and the courier sneakernet tray.
- The host graph runtime on the vendored MicroFlo.
- The contact mirror and the message projection through `messaging-volvelle`.
- The `sys/power/stat` writer; the `sys/rns/state` and `sys/radio/state` files bootstrap honestly until the engine feeds them. The metadata-only attention publish to the SolarOS inbox is live (mode-gated, rate-limited).
- The quiet-hours schedule from `sys/clock/ctl` and the grade-0 handling.

## Tests

The spool message grammar test covers the completeness rule. Run `make -C tests test` from the repository root.
