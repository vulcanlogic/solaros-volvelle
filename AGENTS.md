# Agent instructions for solaros-volvelle

This checkout is the SolarOS module family for Volvelle: the `volvelle` app,
the `volvelle-spool` job, and the `messaging-volvelle` provider library. The
platform plan is `../volvelle/docs/platform_solaros.md`; that document stays
normative, never a copy here.

- Agents may make commits here. Each commit must be atomic, keep the tree
  self-consistent, and carry a short clear single-line message.
- Never release: no version bumps in `packages/*/module.toml`, no tags, no
  catalog submission. Version changes are a user decision.
- Sibling checkouts are build-time dependencies, pinned by their own git
  history: `../solar_os` (firmware), `../solaros-uxn` (the Uxn module and
  core prior art), `../solaros-reticulum` (the shared vendored networking
  trees). Never edit files inside a sibling checkout from here; record a
  needed change as a note in the matching vendoring note under `vendor/`.
- Vendoring is a deliberate act. Re-sync a vendored tree only with a fresh
  explicit instruction, and record provenance in the tree's
  `README.solaros.md`.
- Documentation follows the ASD-STE100 guide in
  `~/.pi/agent/context/documentation.md`: active voice, short sentences, one
  topic per sentence, no hard-wrapped prose.
