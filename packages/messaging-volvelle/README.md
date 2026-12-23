# messaging-volvelle

The `messaging-volvelle` package builds the provider library. The `volvelle-spool` worker loads it. It registers the `volvelle` class through `messages.provider`, allocates one instance per install, and holds the lease through shutdown. The platform plan states the projection rules. This README records the implementation status.

## What this library does

SolarOS carries a provider-neutral messaging subsystem. Volvelle registers one provider class and projects its custody data into the contacts and messages stores. The substrate stays the spool grammar, the RRCP envelopes, and the `sys/` tree. The library is the one SolarOS-facing writer. The app never calls these service tables.

## Implemented

- The library ABI 1 registration with the discovery table.
- Discovery: the class registers through `register_library_class` and closes at shutdown, which releases the image pin.
- The grant shape mirrors `messaging-reticulum`: `contacts` (ABI 1), `messages` (ABI 1), `messages.provider` (ABI 1), `fs`, and `libc`. The library never claims `credentials`. No secret crosses into a foreign store.

## Not implemented yet

- The contact mirror keyed on the engine's announces: `upsert_discovered` batch mode with one contact per peer, the 16-byte destination hash, and the one-way trust mapping.
- The runtime switch in `sys/config/`. The DEFAULT is off.

The projection lives in the volvelle-spool worker (the only SolarOS-facing writer): the inbound publish with the honest security flags and the outbox drain run there through this library's class registration.

## Tests

The projection lands with the contact-mirror slice. The spool grammar test covers the message format the outbound drain must conform to. Run `make -C tests test` from the repository root.
