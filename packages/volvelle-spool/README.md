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

- The transport-side custody: the propagation-node fetch windows, the TCP-side RRCP dials, and the courier sneakernet tray (the outbound jobs ride the share sync; the engine's envelope enqueue verifies at bring-up).
- The host graph runtime on the vendored MicroFlo.
- The contact mirror keyed on the engine's announces (the destination hash); the route-alias mirror exists.
- The `sys/power/stat` writer; the `sys/rns/state` and `sys/radio/state` files bootstrap honestly until the engine feeds them.
- The quiet-hours schedule from `sys/clock/ctl` and the grade-0 handling.

## Implemented in this slice

- The spool router (the mailbox/Watch and mailbox/Publish conventions, components.md §4): per-route sequence counters in the host-managed `.seq` dotfiles, staging plus rename into `spool/in/<route>/`, and the 32-pending bound.
- The inbound projection: staged deliveries publish through the provider channel with the security flags mapped from the stamp state (transport-secured, sender unverified until stamps land), and the attention publish rides an inserted message.
- The outbox drain: Chat sends validate against the §7.6 grammar and forward as ordinary spool jobs, failing the delivery state honestly on nonconformance.

## Tests

The spool message grammar test covers the completeness rule. Run `make -C tests test` from the repository root.
