# volvelle — the SolarOS app module

The resumable GUI app that carries the Volvelle shell. The platform plan
([Volvelle on SolarOS](https://github.com/vulcanlogic/volvelle/blob/main/docs/platform_solaros.md))
states the architecture; this README records the implementation status.

## Implemented in this slice

- The lifecycle ABI 2 manifest: GUI class, resumable, pointer events,
  `.rom` opener, tick interval 20 ms.
- The system chrome ROMs (status, launcher) assembled on the host with the
  vendored stock uxnasm and embedded in the ELF at build time. The app
  serves them through the synthetic `sys/roms/` tree paths.
- Single-ROM mode: `volvelle <path>` boots the ROM in the portable core
  (`uxn2_core.c`), binds the ROM's directory as the working root, and
  delivers argv through the canonical Console stream framing.
- The File-device substrate over the `fs` service: per-ROM working roots,
  the sandbox, and the RAM-served synthetic `sys/` control-file instances.
- The SolarOS input to Varvara HAL table, including the Alt+H/J/K/L
  chords, the pagination row, and the softkeys.
- Frame presentation through the foreground video API with the
  module-derived RGB565 palette.
- The E1 Console transport over `stream.tcp` for the allowlisted
  `nc <host> <port>` requests, with the one-stream-per-VM rule.
- The `sys/plumb` seam to the SolarOS plumb service, with the
  workspace-rooted path translation and containment.
- The suspend/resume duty: E1 close, held-input clear, full frame submit.

## Not yet implemented (bring-up slices)

- The status strip VM (VM #1) and the dual-viewport composite.
- Full-shell launch mode: the launcher as VM #2, the per-slug working
  roots, and the `sys/` mounts.
- Factotum VFS over the File device.
- The context engine and the notification cadence.
- The E2 change wake and the `sys/config/` projection switch.
- The Screen `video_open_index2` theme ladder and `video_open_mono1`.
- The Audio device (DEFAULT omitted).

## Build

    cmake -B build -DSOLAROS_FIRMWARE_PROJECT_DIR=/path/to/solar_os ../..
    cmake --build build --target elf

The build needs `xtensa-esp32s3-elf-gcc` on `PATH`.

## Tests

The host adapter test (`tests/app_test.c` in the checkout root) compiles
this module against stub services, boots a test ROM, and drives the event
loop. Run `make -C tests test` from the checkout root.
