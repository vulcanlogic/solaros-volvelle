# volvelle

The `volvelle` package builds the app module: the resumable GUI session that carries the Volvelle shell. The platform plan states the architecture. This README records the implementation status. Build and install instructions are in [docs/build.md](../../docs/build.md) at the repository root.

## What this module does

The app hosts two Uxn VMs as guest state inside one resumable session. VM #1 runs the status strip. VM #2 runs the foreground ROM: the launcher or an installed utility. The app composites both viewports and presents one frame. SolarOS suspends and resumes the session with zero CPU behind it, and the guest state survives.

## Implemented

- The lifecycle ABI 2 manifest: GUI class, resumable, pointer events, `.rom` opener, tick interval 20 ms.
- Single-ROM mode: `volvelle <path>` boots the ROM in the portable core, binds the ROM directory as the working root, and delivers argv through the Console stream framing.
- The File-device substrate over the `fs` service: per-ROM working roots, the sandbox, and the RAM-served synthetic `sys/` control-file instances.
- The HAL key table: the arrow keys and the Alt+H, Alt+J, Alt+K, Alt+L chords to the button bits, the pagination row, the softkeys, and the verbatim delivery of the rest. `KEY_APP_EXIT` is the host intercept.
- Frame presentation through the foreground video API with the module-derived RGB565 palette.
- The Audio device: the four Varvara voices render through the foreground synth (the solaros-uxn audio-device design; the lazy session open, the host-mutex mixer, and the note-end vectors). A failed synth degrades to silence.
- The E1 Console transport over `stream.tcp` for the allowlisted `nc <host> <port>` requests, with the one-stream-per-VM rule.
- The `sys/plumb` seam to the SolarOS plumb service, with the workspace-rooted path translation and the containment check.
- Factotum over the synthetic `factotum/` namespace: the per-VM session layer (clone, ctl, data) with the ed25519 and aead protos, and the keystore on internal flash (the aead master chain, the namespace salt, and the stamp-authority signing seed; no RNS identity — that lives in the shared engine's Credentials record).
- The suspend and resume duty: transport close, held-input clear, full frame submit.
- The system chrome ROMs assembled on the host with the vendored stock `uxnasm`, embedded in the ELF, and served through the `sys/roms/` tree paths.
- VM #1, the status strip, and the dual-viewport composite, sized from the host display surface.
- Full-shell launch mode: the launcher as VM #2, the M1 index (apps.txt, apps.meta) written from the install scan, the `launch` contract swap, and the per-slug working roots.
- The per-ROM `sys/` views: the private control slots (sys/plumb, sys/ctl, sys/buzz, sys/fs/mv), the granted ui subtree, and the `sys/ctl` exec and home verbs.
- The honest shared state files under the data root: the clock refresh with the watch word, the offline defaults for net, radio, and RNS state (the custody job owns them in steady state), the global alert mode, and the unread count for the strip.
- The notification cadence: the `sys/buzz` actuator consumes ROM cadence requests gated by the global mode (silent suppresses, watch passes urgent and alarm) with a per-source rate window; this platform fulfills honored cadences with the visual attention pulse (an inverted strip, non-blocking). The job publishes metadata-only custody attention to the SolarOS inbox under the same gating.
- The config blob, the theme ladder, and the E2 change wake: the host preferences persist through the `settings.blob` service (font scale, alert mode, the projection switch, the user `.theme` bytes); the theme ladder materializes the user theme, else the platform display scheme, else the HIG Day default; and the fs revision counter wakes the watched-file refresh on any storage mutation.
- The SolarOS plumb integration, both directions: ROM-originated `sys/plumb` messages post to the plumb service, and the app registers as the `volvelle` target and delivers staged `open` requests to the owning app's root (the §6.3 contract: claim before read, applied at the app's next boot).
- The context engine, memory-only floor: the File-device capture hook feeds the ring at the host choke points (ROMs are never instrumented), the privacy blacklist loads from `sys/context/ignore`, and the granted `sys/context/` views (focus, related, why, posture) re-mount event-driven. The observed-environment feeds supply the posture view (power posture, motion state from the IMU with hysteresis, link profile from the custody engine) and the space view (Maidenhead grid from the GNSS fix, temperature, humidity); absent services leave the keys out. The at-rest ciphertext store lands with Factotum's aead proto.

## Not implemented yet

- The device artifact's build: the component builder closes the app's
  imports to the SolarOS host ABI plus the mem and str set, and the app
  layer still calls the C library directly (see `docs/bring-up.md`).
- Factotum protos beyond ed25519 and aead: dacar (capability tokens) and lxmf-paper land through the shared engine's Dacar stack; the VFS answers them `err bad-proto` meanwhile.


## Tests

The app adapter test compiles this module against stub services, boots a test ROM, and drives the event loop. Run `make -C tests test` from the repository root.
