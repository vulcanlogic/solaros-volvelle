# messaging-volvelle

The `messaging-volvelle` package builds the provider library. The `volvelle-spool` worker loads it. It registers the `volvelle` class through `messages.provider`, allocates one instance per install, and holds the lease through shutdown. The platform plan states the projection rules. This README records the implementation status.

## What this library does

SolarOS carries a provider-neutral messaging subsystem. Volvelle registers one provider class and projects its custody data into the contacts and messages stores. The substrate stays the spool grammar, the RRCP envelopes, and the `sys/` tree. The library is the one SolarOS-facing writer. The app never calls these service tables.

## Implemented

- The library ABI 1 registration with the discovery table.
- Discovery: the class registers through `register_library_class` and closes at shutdown, which releases the image pin.
- The grant shape mirrors `messaging-reticulum`: `contacts` (ABI 1), `messages` (ABI 1), `messages.provider` (ABI 1), `fs`, and `libc`. The library never claims `credentials`. No secret crosses into a foreign store.

## Not implemented yet

- The contact mirror: `upsert_discovered` in batch mode, one contact per peer, the 16-byte destination hash, and the one-way trust mapping.
- The inbound message projection: `conversation_upsert` plus `publish_inbound`, with the security flags mapped from stamp state, never inflated.
- The outbound drain: outbox peek and update, validation against the spool message grammar, provenance attachment, and forwarding.
- The runtime switch in `sys/config/`. The DEFAULT is off.

## Tests

The projection lands with the contact-mirror slice. The spool grammar test covers the message format the outbound drain must conform to. Run `make -C tests test` from the repository root.
