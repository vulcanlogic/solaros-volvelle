Vendored from https://github.com/microflo/microflo
Branch: modernize
Commit: 9a4cd4380a9fdb72c284d27cb2e0de4a5872e0a8
License: MIT (see LICENSE)

Upstream notes:
- The graph loader accepts both the canonical fbp-graph document and the
  classic NoFlo .json dialect (nodes/edges/inits), which the web runtime
  consumes natively — one bundle graph format across all hosts (vendored
  patch, marked in-tree).
- The fbp-spec conformance runner (upstream test/test_fbpspec/) runs the
  shared volvelle component suites (platform/web/noflo/spec) against the
  compiled-in C++ components; the suite files are the cross-runtime
  conformance contract (components.md §10).
- fbpruntime/RnsTransport and UDPInterface defer to the microReticulum
  vendoring; the pure component layer compiles without them.
- Vendored patch: msg/GetStr (msg.hpp runRaw) emits Str-typed fields as
  plain Str packets — the port's declared wire type — instead of the raw
  MsgPack frame, so graph consumers (WriteKV etc.) read plain strings on
  the MicroFlo side the same way NoFlo graphs read decoded values.
- Vendored patch: TriggeredComponent latch-gating — triggers arriving
  while a latch inport is still empty stash and dispatch when the last
  latch lands (NoFlo-authored graphs rely on all-inputs-present firing;
  the race otherwise fires components with empty latches).
- The latch-gating is opt-in via waitsForLatches(): msg/SetField opts in
  (its record/key/value arrive from different graph upstreams); the
  components with optional latches (Switch/Demux defaults) must not.
- test_fbpspec/test_fbpspec.cpp registers registerVolvelleComponents
  (the pure set plus the volvelle groups) so the shared suites cover the
  volvelle-owned components in the cross runner too.
- Runner.hpp: the error-envelope expectation accepts the number
  shorthand (`"envelope": 2` pins just the code; the web runner's
  dialect grew this after the snapshot).
