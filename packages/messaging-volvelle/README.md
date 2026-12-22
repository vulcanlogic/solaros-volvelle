# messaging-volvelle — the SolarOS provider library

The provider library the `volvelle-spool` worker loads. It registers the
`volvelle` class through `messages.provider`, allocates one instance per
install, and holds the lease through shutdown.

## Implemented in this slice

- The library ABI 1 registration with the discovery table.
- Discovery: the class registers through `register_library_class` and
  closes at shutdown, releasing the image pin.
- The grant shape mirrors `messaging-reticulum`: `contacts` (ABI 1),
  `messages` (ABI 1), `messages.provider` (ABI 1), `fs`, and `libc`. The
  library never claims `credentials`.

## Not yet implemented (bring-up slices)

- The contact mirror: `upsert_discovered` batch mode with one contact per
  peer, the 16-byte destination hash, and the one-way trust mapping.
- The inbound message projection: `conversation_upsert` plus
  `publish_inbound` with the honest security flags.
- The outbound drain: outbox peek and update, validation against the
  spool message grammar, provenance attachment, and forwarding.
- The runtime switch in `sys/config/` (DEFAULT off).
