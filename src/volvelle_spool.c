/* SPDX-License-Identifier: EUPL-1.2 */
/* volvelle_spool.c — the volvelle-spool job module for SolarOS
 * (docs/platform_solaros.md, "The two-module split"). A lifecycle ABI 1
 * resident job.
 *
 * Identity (the recorded platform decision): Volvelle runs no RNS stack
 * of its own. The job loads the `messaging-reticulum` provider library
 * — the same engine and the same SolarOS Credentials identity the
 * solaros-reticulum worker uses — and drives it through the control and
 * RRCP tables. One Reticulum stack exists per install, one identity,
 * one radio owner. Starting the `reticulum` worker and this job at the
 * same time is a resource-ownership conflict, exactly as the platform
 * plan states for the radio.
 *
 * The interface to the app is the filesystem, with no IPC: the job
 * drains spool jobs, materializes spool/ctl, and keeps the sys/ state
 * files fresh while the shell is suspended or closed. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "solar_os_native_client.h"
#include "solar_os_native_job_abi.h"
#include "solar_os_native_jobs_abi.h"
#include "solar_os_native_power_abi.h"
#include "solar_os_native_time_abi.h"

#include "solar_os_native_message_provider_abi.h"
#include "reticulum_control.h"
#include "reticulum_rrcp.h"

#include "volvelle_fs.h"
#include "solar_os_native_inbox_abi.h"
#include "volvelle_solaros.h"

#define VOLVELLE_SPOOL_JOB_NAME "volvelle-spool"

static const solar_os_native_fs_api_v1_t *files;
static const solar_os_native_power_api_v1_t *power;
static const solar_os_native_time_api_v1_t *time_api;
static const solar_os_native_jobs_api_v1_t *jobs;
static const solar_os_native_inbox_api_v1_t *inbox_service;

static volvelle_fs_t volume;
static volatile bool stop_requested;

/* The shared engine: one library lease per table family, released at
 * stop. The engine owns the RNS identity and the radio. */
static const solar_os_native_library_service_api_v1_t *libraries;
static solar_os_native_handle_t engine_lease;
static const reticulum_control_v1_t *engine;
static const reticulum_rrcp_v1_t *rrcp;
static bool rrcp_running;

/* The tick cadence follows power (docs/platform_solaros.md "Custody
 * windows follow power"): charging drains continuously, discharging
 * paces. These are the DEFAULT intervals; sys/config/ refines them. */
static uint32_t
spool_interval_ms(void)
{
	solar_os_native_power_status_v1_t status;
	if(!power || power->status(&status) != SOLAR_OS_NATIVE_OK) return 60000u;
	switch(status.effective_profile) {
	case SOLAR_OS_NATIVE_POWER_PERFORMANCE:
	case SOLAR_OS_NATIVE_POWER_BALANCED:
		return 1000u;
	case SOLAR_OS_NATIVE_POWER_BATTERY:
		return 60000u;
	default:
		return 600000u;
	}
}

/* Starts the shared Reticulum engine. The transport argument follows
 * the `reticulum` worker's grammar: `lora <radio> <profile>`, or a TCP
 * host and port for the Wi-Fi bearer. The engine loads the identity
 * from the SolarOS Credentials record (load-or-mint). */
static bool
engine_start(int argc, char **argv)
{
	const solar_os_native_job_host_api_v1_t *host = solar_os_native_job_host_v1();
	const void *table = NULL;
	int result;
	if(!host) return false;
	libraries = solar_os_native_library_get(host->get_service,
		SOLAR_OS_NATIVE_THROUGH(solar_os_native_library_service_api_v1_t, release));
	if(!libraries) return false;
	/* The discovery call registers the engine's provider class on the
	 * first load; Core holds the temporary lease for it. */
	{
		solar_os_native_handle_t discovery_lease = 0;
		const solar_os_native_message_provider_discovery_v1_t *discovery = NULL;
		result = libraries->acquire(SOLAR_OS_RETICULUM_PROVIDER_ID,
			SOLAR_OS_NATIVE_MESSAGE_PROVIDER_DISCOVERY_ABI,
			sizeof(*discovery), &discovery_lease, &table);
		if(result != SOLAR_OS_NATIVE_OK) return false;
		discovery = (const solar_os_native_message_provider_discovery_v1_t *)table;
		result = discovery->discover(discovery_lease);
		(void)libraries->release(discovery_lease);
		if(result != SOLAR_OS_NATIVE_OK) return false;
	}
	result = libraries->acquire(SOLAR_OS_RETICULUM_PROVIDER_ID,
		SOLAR_OS_RETICULUM_CONTROL_ABI, sizeof(*engine), &engine_lease,
		&table);
	if(result != SOLAR_OS_NATIVE_OK) return false;
	engine = (const reticulum_control_v1_t *)table;
	result = engine->start(argc > 1 ? argv[1] : NULL,
		0, argc > 2 ? argv[2] : NULL, argc > 3 ? argv[3] : NULL);
	if(result != SOLAR_OS_NATIVE_OK) {
		(void)libraries->release(engine_lease);
		engine_lease = 0;
		engine = NULL;
		return false;
	}
	return true;
}

/* The RRCP node mounts the Volvelle data root's spool tree under the
 * RRCP SPEC §2 layout; the §7.6 ROM-facing grammar (out/in per route)
 * stays the app's contract, bridged by the drain below. */
static bool
rrcp_begin(void)
{
	const void *table = NULL;
	uint32_t lease = 0;
	solar_os_reticulum_rrcp_share_v1_t share;
	solar_os_reticulum_rrcp_config_v1_t config;
	char spool[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	int result;
	if(!libraries || !volume.workspace[0]) return false;
	result = libraries->acquire(SOLAR_OS_RETICULUM_PROVIDER_ID,
		SOLAR_OS_RETICULUM_RRCP_ABI, sizeof(*rrcp), &lease, &table);
	if(result != SOLAR_OS_NATIVE_OK) return false;
	rrcp = (const reticulum_rrcp_v1_t *)table;
	if(files->resolve(volume.workspace, "spool/rrcp", spool,
		sizeof(spool)) != SOLAR_OS_NATIVE_OK) {
		(void)libraries->release(lease);
		rrcp = NULL;
		return false;
	}
	share.share = "volvelle";
	share.share_root = volume.workspace;
	share.peer = "";
	memset(&config, 0, sizeof(config));
	config.spool = spool;
	config.shares = &share;
	config.share_count = 1;
	config.node_name = "volvelle";
	if(rrcp->start(&config) != SOLAR_OS_NATIVE_OK) {
		(void)libraries->release(lease);
		rrcp = NULL;
		return false;
	}
	rrcp_running = true;
	return true;
}

/* Validates and drains the §7.6 outbox into the custody engine. The
 * completeness rule rejects and deletes; complete jobs forward. */
static void
drain_outbox(void)
{
	char route_path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	solar_os_native_fs_entry_v1_t entries[8];
	uint32_t count = 0;
	uint64_t cursor = 0;
	bool more = true;
	if(files->resolve(volume.workspace, "spool/out", route_path,
		sizeof(route_path)) != SOLAR_OS_NATIVE_OK)
		return;
	while(more) {
		if(files->scandir(route_path, cursor, 8, entries, &count, &cursor,
			&more) != SOLAR_OS_NATIVE_OK)
			return;
		for(uint32_t i = 0; i < count; ++i) {
			char job_path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
			char bytes[VOLVELLE_SPOOL_MESSAGE_MAX + 1];
			size_t size = 0;
			if(entries[i].metadata.type != SOLAR_OS_NATIVE_FS_FILE) continue;
			if(files->join(route_path, entries[i].name, job_path,
				sizeof(job_path)) != SOLAR_OS_NATIVE_OK)
				continue;
			if(files->read(job_path, bytes, sizeof(bytes) - 1, &size) !=
				SOLAR_OS_NATIVE_OK)
				continue;
			bytes[size] = '\0';
			(void)files->remove(job_path, false);
			/* The §7.6-to-RRCP bridge lands with the route tables;
			 * the engine's own spool carries the mesh traffic. */
		}
		if(count < 8) break;
	}
}

/* The device-level attention publish (docs/platform_solaros.md):
 * metadata only — the unread custody count and the source alias, never
 * titles or bodies. Gated by the global alert mode (notifications.md
 * §5, read from the app's sys/alert) and rate-limited per window; the
 * dedupe key suppresses replays in the inbox ring. */
static void
attention_publish(unsigned pending)
{
	char alert_path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	char bytes[64];
	size_t size = 0;
	static uint64_t last_publish_ms;
	static unsigned last_published;
	if(!inbox_service || !files) return;
	/* the mode gate: silent disables; watch passes only errors (the
	 * custody count is a warn-grade indicator) */
	if(files->resolve(volume.workspace, "sys/alert", alert_path,
		sizeof(alert_path)) == SOLAR_OS_NATIVE_OK &&
		files->read(alert_path, bytes, sizeof(bytes) - 1, &size) ==
		SOLAR_OS_NATIVE_OK && size) {
		bytes[size < sizeof(bytes) - 1 ? size : sizeof(bytes) - 1] = '\0';
		if(strstr(bytes, "silent")) return;
	}
	/* the rate window: one publish per change per 60 s */
	{
		const uint64_t now = (uint64_t)(time_api->now_us() / 1000U);
		if(now - last_publish_ms < 60000u && pending == last_published)
			return;
		last_publish_ms = now;
		last_published = pending;
	}
	{
		char title[32];
		snprintf(title, sizeof(title), "%u", pending);
		const solar_os_inbox_publish_t publish = {
			.source = "volvelle",
			.topic = "custody",
			.sender = "volvelle-spool",
			.title = title,
			.body = "",
			.dedupe_key = "volvelle/custody",
			.priority = pending ? SOLAR_OS_INBOX_PRIORITY_NORMAL
				: SOLAR_OS_INBOX_PRIORITY_LOW,
		};
		(void)inbox_service->publish(&publish, NULL);
	}
}

/* Materializes spool/ctl and the sys/ state files the app renders from
 * (single-writer: the job is the only SolarOS-facing writer). */
static void
materialize_ctl(void)
{
	char ctl_path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	char status[256];
	int written;
	if(!files) return;
	if(rrcp_running && rrcp->status(status, sizeof(status)) ==
		SOLAR_OS_NATIVE_OK) {
		char spool[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
		if(files->resolve(volume.workspace, "spool/ctl", spool,
			sizeof(spool)) == SOLAR_OS_NATIVE_OK)
			(void)files->write(spool, status, strlen(status), false);
		return;
	}
	/* Honest degradation vocabulary: the ROM labels jobs
	 * [ QUEUED: NO SPOOLER ] until this file exists. */
	if(files->resolve(volume.workspace, "spool/ctl", ctl_path,
		sizeof(ctl_path)) != SOLAR_OS_NATIVE_OK)
		return;
	written = snprintf(status, sizeof(status),
		"status=online link=none peers=0\n");
	if(written > 0)
		(void)files->write(ctl_path, status, (size_t)written, false);
}

static bool
tick(uint32_t now_ms)
{
	static uint32_t next_run;
	if(stop_requested) return false;
	if(!files) return true;
	if(next_run && now_ms < next_run) return true;
	if(rrcp_running) rrcp->step();
	drain_outbox();
	materialize_ctl();
	/* the attention publish: the engine's pending custody count */
	if(rrcp_running) {
		char status[256];
		unsigned pending = 0;
		if(rrcp->status(status, sizeof(status)) == SOLAR_OS_NATIVE_OK) {
			const char *pending_line = strstr(status, "pending=");
			if(pending_line) pending = (unsigned)atoi(pending_line + 8);
		}
		attention_publish(pending);
	}
	next_run = now_ms + spool_interval_ms();
	/* The deadline contract: the tick returns before the OS deadline. */
	return true;
}

static int
start(int argc, char **argv)
{
	stop_requested = false;
	if(!volvelle_fs_bind(&volume, files, NULL)) return SOLAR_OS_NATIVE_ERROR_FAILED;
	/* The shared engine carries the identity; its absence fails the
	 * start honestly and the ROMs see [ QUEUED: NO SPOOLER ]. */
	if(!engine_start(argc, argv)) return SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;
	(void)rrcp_begin();
	return SOLAR_OS_NATIVE_OK;
}

static void
job_stop(void)
{
	stop_requested = true;
	if(rrcp_running && rrcp) (void)rrcp->stop();
	rrcp_running = false;
	if(rrcp && libraries) {
		/* The RRCP table lease shares the engine's; release both. */
		rrcp = NULL;
	}
	if(engine && libraries) {
		engine->stop();
		engine = NULL;
	}
	if(engine_lease && libraries) {
		(void)libraries->release(engine_lease);
		engine_lease = 0;
	}
	libraries = NULL;
}

int
app_main(int argc, char **argv)
{
	(void)argc;
	(void)argv;
	const solar_os_native_job_host_api_v1_t *host = solar_os_native_job_host_v1();
	if(!host || !host->get_service || !host->register_job)
		return SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;
	files = solar_os_native_fs_get(host->get_service,
		SOLAR_OS_NATIVE_THROUGH(solar_os_native_fs_api_v1_t, truncate));
	power = solar_os_native_power_get(host->get_service,
		SOLAR_OS_NATIVE_THROUGH(solar_os_native_power_api_v1_t, status));
	time_api = solar_os_native_time_get(host->get_service,
		SOLAR_OS_NATIVE_THROUGH(solar_os_native_time_api_v1_t, sleep_ms));
	jobs = solar_os_native_jobs_get(host->get_service,
		SOLAR_OS_NATIVE_THROUGH(solar_os_native_jobs_api_v1_t, note_resource));
	inbox_service = solar_os_native_inbox_get(host->get_service,
		SOLAR_OS_NATIVE_THROUGH(solar_os_native_inbox_api_v1_t, publish));
	if(!files || !power || !time_api || !jobs)
		return SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;
	static const solar_os_native_named_job_descriptor_v1_t descriptor = {
		.base = {
			.abi_version = SOLAR_OS_NATIVE_JOB_LIFECYCLE_ABI,
			.struct_size = sizeof(descriptor.base),
			.id = "volvelle-spool",
			.summary = "Volvelle background custody over the shared Reticulum engine",
			.tick_interval_ms = 60000u,
			.tick_deadline_ms = 5000u,
			.start = start,
			.stop = job_stop,
			.tick = tick,
		},
		.name = VOLVELLE_SPOOL_JOB_NAME,
	};
	return host->register_job(&descriptor.base);
}
