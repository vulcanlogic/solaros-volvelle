# volvelle-spool — the SolarOS job module

The resident background job that owns RRCP store-and-forward, microReticulum
custody, the radio claims, and the host graph runtime. The interface to the
`volvelle` app is the filesystem, with no IPC.

## Implemented in this slice

- The job ABI 1 registration with the scheduler name `volvelle-spool`.
- The power-mapped cadence: charging drains continuously, discharging
  paces (1000 ms, 60 s, 600 s intervals by power profile).
- The `spool/out/` drain with the §7.6 message completeness rule:
  incomplete files reject and delete, never retry.
- The `spool/ctl` materialization with the honest degradation vocabulary.
- The optional `inbox` service lookup for device-level attention.

## Not yet implemented (bring-up slices)

- The microReticulum custody: identity load, propagation-node fetch
  windows, TCP-side RRCP, and the courier sneakernet imports.
- The exclusive radio claims and the one-stack-one-radio-owner rule
  against the `reticulum` worker.
- The host graph runtime (E7) on the vendored MicroFlo.
- The contact mirror and message projection through `messaging-volvelle`.
- The `sys/rns/state`, `sys/radio/state`, and `sys/power/stat` writers.
- The quiet-hours schedule from `sys/clock/ctl` and grade-0 handling.

The vendored C++ engine set (MicroFlo, microReticulum, RRCP, Dacar) is
staged beside the glue at build time from the `solaros-reticulum` checkout,
but not linked into this artifact yet.
