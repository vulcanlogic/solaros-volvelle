/* Host-graph runtime: boots each app's FBP host graph alongside its ROM.
 * SPDX-License-Identifier: EUPL-1.2
 *
 * C ABI over the C++ MicroFlo graph runtime (see host_graph.cpp): when an
 * installed app carries `graphs/host.json` (docs/utility.md §7.6 — the
 * bundle's NoFlo/MicroFlo sidecar graph), the host boots it over the app's
 * own working root, with the volvelle environment bound to the same root
 * the ROM's File device resolves against. The graph drains the spool,
 * populates replies, and persists state through the storage components —
 * the FBP half of the platform's compute model
 * (docs/components.md; the ROM is the UI half).
 *
 * The graph is a feature ladder (docs/app.md §7.5): a missing or failing
 * graph never blocks the ROM, which must be usable standalone.
 */
#ifndef VOLVELLE_HOST_GRAPH_H
#define VOLVELLE_HOST_GRAPH_H

#ifdef __cplusplus
extern "C" {
#endif

/* Boots apps/<id>/graphs/host.json from the app working root when
 * present. Returns 1 when a graph booted, 0 when there is none, -1 when
 * a graph exists but failed to load (logged; the ROM still runs). */
int host_graph_boot(const char *appRoot);

/* Pumps the booted graph; cheap enough for every host loop iteration. */
void host_graph_tick(void);

/* Tears the graph down (app swap, shell restart): sessions and storage
 * bindings do not outlive their app. */
void host_graph_stop(void);

#ifdef __cplusplus
}
#endif

#endif /* VOLVELLE_HOST_GRAPH_H */
