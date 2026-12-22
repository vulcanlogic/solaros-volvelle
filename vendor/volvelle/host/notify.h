/* SPDX-License-Identifier: EUPL-1.2 */
/* Notifications & alerting, macOS host slice (docs/notifications.md):
 * the notify/ Maildir contract (§2), the global alert modes (§5), and
 * the attention actuator request path (§6 — ROMs request a cadence by
 * writing sys/buzz; the host fulfills per the global mode). The
 * physical actuator on macOS is the visual attention pulse (status
 * strip inversion) — platforms with no non-visual hardware fulfill
 * with the brief visual pulse (§6); every alert remains fully usable
 * with the visual surfaces alone (§3).
 */
#ifndef VOLVELLE_NOTIFY_H
#define VOLVELLE_NOTIFY_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NOTIFY_LEVEL_INFO 0
#define NOTIFY_LEVEL_WARN 1
#define NOTIFY_LEVEL_ERROR 2

/* §6 cadence names */
#define BUZZ_NONE 0
#define BUZZ_CHIME 1   /* 60 ms single pulse */
#define BUZZ_URGENT 2  /* 80 ms × 2 double-chirp */
#define BUZZ_ALARM 3   /* 200 ms × 3 triple-pulse */

/* Global alert modes (§5 sys/alert). */
#define ALERT_NORMAL 0
#define ALERT_WATCH 1
#define ALERT_SILENT 2

/* Emits a notification into <appRoot>/notify/new/ (Maildir, atomic:
 * staged in tmp/ then renamed — single-writer, host only). Body is
 * generated from the required keys; action (key=value pairs) optional.
 * Returns 1 on success. */
int notify_emit(const char *appRoot, int level, const char *source,
    const char *title, const char *action);

/* Materializes the unread count for the status strip (§3) as
 * <sysDir>/notify/stat: "unread: N" over all installed apps'
 * notify/new/ directories. Returns the count. */
int notify_stat_update(const char *sysDir, const char *appsDir);

/* The current global alert mode, from the host-owned <sysDir>/alert
 * file (a one-line "mode: normal|watch|silent"). Materializes the
 * default when absent. */
int alert_mode(const char *sysDir);

/* Consumes the ROM-written <sysDir>/buzz control file (§6): validates
 * the cadence name, applies the global mode (silent drops everything,
 * watch passes only urgent/alarm) and the per-source rate limit.
 * Returns the granted cadence, BUZZ_NONE when suppressed, -1 when no
 * request was pending. The file is consumed either way. */
int buzz_consume(const char *sysDir);

/* Per-ROM instance form (§2.2/SD22): consumes the buzz message at an
 * explicit path, gated by the host-global alert mode. Same returns. */
int buzz_consume_path(const char *buzzPath);

/* The rate-limit window in ms (default 5000); 0 disables. A test knob. */
void buzz_set_window_ms(long ms);

/* Visual attention pulse: frames the status strip inverts. */
int notify_pulse_frames(int cadence);

#ifdef __cplusplus
}
#endif
#endif /* VOLVELLE_NOTIFY_H */
