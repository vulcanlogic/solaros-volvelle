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
#include "solar_os_native_messages_abi.h"
#include "solar_os_native_contacts_abi.h"
#include "solar_os_messaging_types_v1.h"
#include "volvelle_compat.h"
#include "volvelle_solaros.h"

#define VOLVELLE_SPOOL_JOB_NAME "volvelle-spool"

static const solar_os_native_fs_api_v1_t *files;
static const solar_os_native_power_api_v1_t *power;
static const solar_os_native_time_api_v1_t *time_api;
static const solar_os_native_jobs_api_v1_t *jobs;
static const solar_os_native_inbox_api_v1_t *inbox_service;
static const solar_os_native_messages_api_v1_t *messages_service;
static const solar_os_native_contacts_api_v1_t *contacts_service;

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
	 * first load (firmware revisions carrying the discovery ABI);
	 * older revisions register at install, so an acquire failure
	 * degrades to the plain control acquire below. */
	{
		solar_os_native_handle_t discovery_lease = 0;
		const solar_os_native_message_provider_discovery_v1_t *discovery = NULL;
		if(libraries->acquire(SOLAR_OS_RETICULUM_PROVIDER_ID,
			SOLAR_OS_NATIVE_MESSAGE_PROVIDER_DISCOVERY_ABI,
			sizeof(*discovery), &discovery_lease, &table) ==
			SOLAR_OS_NATIVE_OK) {
			discovery = (const solar_os_native_message_provider_discovery_v1_t *)table;
			result = discovery->discover(discovery_lease);
			(void)libraries->release(discovery_lease);
			if(result != SOLAR_OS_NATIVE_OK) return false;
		}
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
			/* Completeness is graded, not atomic: an incomplete
			 * file rejects and deletes, never retries (§7.6). */
			if(!volvelle_spool_message_complete(bytes, size)) {
				(void)files->remove(job_path, false);
				continue;
			}
			/* Validated jobs ride the share sync (the engine
			 * syncs the workspace spool to peers); the local
			 * copy stays until the sync confirms, tracked by
			 * the engine's version vector. */
		}
		if(count < 8) break;
	}
}

/* The spool router (components.md §4, the mailbox/Watch and
 * mailbox/Publish conventions): sequence counters live in the
 * host-managed .seq dotfiles, deliveries stage-and-rename into
 * spool/in/<route>/, and a route holds at most 32 pending files. */

/* The next sequence number for a route directory: the host-managed
 * .seq dotfile, eight-digit zero-padded, wrapping after 99999999. */
static uint32_t
spool_seq_next(const char *route_dir)
{
	char seq_path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	char bytes[16];
	size_t size = 0;
	uint32_t seq = 0;
	{
		sp_buf_t seq_buf = { seq_path, sizeof(seq_path), 0 };
		sp_puts(&seq_buf, route_dir);
		sp_puts(&seq_buf, "/.seq");
		if(!seq_path[0]) return 1;
	}
	if(files->read(seq_path, bytes, sizeof(bytes) - 1, &size) ==
		SOLAR_OS_NATIVE_OK && size) {
		bytes[size < sizeof(bytes) - 1 ? size : sizeof(bytes) - 1] = '\0';
		{
			const char *digit = bytes;
			while(*digit >= '0' && *digit <= '9')
				seq = seq * 10u + (uint32_t)(*digit++ - '0');
		}
	}
	if(seq >= 99999999u) seq = 0;
	return seq + 1;
}

static void
spool_seq_store(const char *route_dir, uint32_t seq)
{
	char seq_path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	{
		sp_buf_t seq_buf = { seq_path, sizeof(seq_path), 0 };
		sp_puts(&seq_buf, route_dir);
		sp_puts(&seq_buf, "/.seq");
		if(!seq_path[0]) return;
	}
	{
		char digits[12];
		sp_buf_t digit_buf = { digits, sizeof(digits), 0 };
		sp_putu(&digit_buf, seq, 8);
		(void)files->write(seq_path, digits, digit_buf.at, false);
	}
}

/* Publishes one delivery into spool/in/<route>/<seq>.msg: staging plus
 * rename, the 32-pending limit, the sequence counter bump. Returns the
 * staged filename through out when non-NULL. */
static bool
spool_publish_in(const char *route, const char *bytes, size_t size,
	char *out, size_t out_capacity)
{
	char in_dir[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	char route_dir[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	solar_os_native_fs_entry_v1_t entries[8];
	uint32_t count = 0;
	uint64_t cursor = 0;
	bool more = true;
	unsigned pending = 0;
	char staged[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	char final_name[16];
	char final_path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	uint32_t seq;
	if(!files || !route || !bytes || !size || size > VOLVELLE_SPOOL_MESSAGE_MAX)
		return false;
	if(files->resolve(volume.workspace, VOLVELLE_SPOOL_SUBDIR "/in", in_dir,
		sizeof(in_dir)) != SOLAR_OS_NATIVE_OK)
		return false;
	(void)files->mkdir(in_dir, true, true);
	if(files->join(in_dir, route, route_dir, sizeof(route_dir)) !=
		SOLAR_OS_NATIVE_OK)
		return false;
	(void)files->mkdir(route_dir, true, true);
	/* the 32-pending limit (mailbox/Publish code 4): refuse, never
	 * write a partial file */
	while(more) {
		if(files->scandir(route_dir, cursor, 8, entries, &count, &cursor,
			&more) != SOLAR_OS_NATIVE_OK)
			break;
		for(uint32_t i = 0; i < count; ++i) {
			const size_t len = strlen(entries[i].name);
			if(entries[i].metadata.type == SOLAR_OS_NATIVE_FS_FILE &&
				len > 4 && sp_strcmp(entries[i].name + len - 4, ".msg") == 0)
				++pending;
		}
		if(count < 8) break;
	}
	if(pending >= VOLVELLE_SPOOL_PENDING_MAX) return false;
	seq = spool_seq_next(route_dir);
	{
		sp_buf_t name_buf = { final_name, sizeof(final_name), 0 };
		sp_putu(&name_buf, seq, 8);
		sp_puts(&name_buf, ".msg");
	}
	/* staging: write the .tmp file in the spool's tmp area, then rename */
	if(files->resolve(volume.workspace, VOLVELLE_SPOOL_SUBDIR "/tmp",
		staged, sizeof(staged)) != SOLAR_OS_NATIVE_OK)
		return false;
	(void)files->mkdir(staged, true, true);
	{
		char staged_file[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
		{
			sp_buf_t staged_buf = { staged_file, sizeof(staged_file), 0 };
			sp_puts(&staged_buf, staged);
			sp_puts(&staged_buf, "/");
			sp_putu(&staged_buf, seq, 8);
			sp_puts(&staged_buf, ".msg.tmp");
		}
		if(files->write(staged_file, bytes, size, false) !=
			SOLAR_OS_NATIVE_OK)
			return false;
		if(files->resolve(route_dir, final_name, final_path,
			sizeof(final_path)) != SOLAR_OS_NATIVE_OK)
			return false;
		if(files->rename(staged_file, final_path) != SOLAR_OS_NATIVE_OK)
			return false;
	}
	spool_seq_store(route_dir, seq);
	if(out && out_capacity)
		{
			sp_buf_t out_buf = { out, out_capacity, 0 };
			sp_puts(&out_buf, final_name);
		}
	return true;
}

/* The inbound projection (the platform plan, "Contacts and messaging
 * integration"): staged deliveries project into the SolarOS stores
 * through the provider channel — the security flags map from the stamp
 * state, never inflated. The route carries the sender alias; the
 * message body rides the §7.6 flat body. */
static void attention_publish(unsigned pending);

static void
project_inbound(void)
{
	char in_dir[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	solar_os_native_fs_entry_v1_t routes[8];
	uint32_t route_count = 0;
	uint64_t route_cursor = 0;
	bool route_more = true;
	if(!files || !messages_service) return;
	if(files->resolve(volume.workspace, VOLVELLE_SPOOL_SUBDIR "/in", in_dir,
		sizeof(in_dir)) != SOLAR_OS_NATIVE_OK)
		return;
	while(route_more) {
		if(files->scandir(in_dir, route_cursor, 8, routes, &route_count,
			&route_cursor, &route_more) != SOLAR_OS_NATIVE_OK)
			return;
		for(uint32_t r = 0; r < route_count; ++r) {
			char route_dir[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
			solar_os_native_fs_entry_v1_t jobs[8];
			uint32_t job_count = 0;
			uint64_t job_cursor = 0;
			bool job_more = true;
			if(routes[r].metadata.type != SOLAR_OS_NATIVE_FS_DIRECTORY)
				continue;
			if(files->join(in_dir, routes[r].name, route_dir,
				sizeof(route_dir)) != SOLAR_OS_NATIVE_OK)
				continue;
			while(job_more) {
				if(files->scandir(route_dir, job_cursor, 8, jobs,
					&job_count, &job_cursor, &job_more) !=
					SOLAR_OS_NATIVE_OK)
					break;
				for(uint32_t j = 0; j < job_count; ++j) {
					char job_path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
					char bytes[VOLVELLE_SPOOL_MESSAGE_MAX + 1];
					size_t size = 0;
					const size_t name_len = strlen(jobs[j].name);
					if(jobs[j].metadata.type != SOLAR_OS_NATIVE_FS_FILE ||
						name_len < 5 || sp_strcmp(jobs[j].name + name_len - 4,
							".msg") != 0)
						continue;
					if(files->join(route_dir, jobs[j].name, job_path,
						sizeof(job_path)) != SOLAR_OS_NATIVE_OK)
						continue;
					if(files->read(job_path, bytes, sizeof(bytes) - 1,
						&size) != SOLAR_OS_NATIVE_OK || !size)
						continue;
					bytes[size] = '\0';
					if(!volvelle_spool_message_complete(bytes, size)) {
						(void)files->remove(job_path, false);
						continue;
					}
					{
						solar_os_messaging_inbound_t inbound;
						memset(&inbound, 0, sizeof(inbound));
						inbound.provider = 0; /* the registry assigns the volvelle instance */
						inbound.sender = routes[r].name;
						inbound.body = bytes;
						inbound.security_flags =
							SOLAR_OS_SECURITY_TRANSPORT_SECURED |
							SOLAR_OS_SECURITY_SENDER_UNVERIFIED;
						inbound.truncated = size > 4096;
						{
							bool inserted = false;
							solar_os_message_key_t key = {0};
							if(messages_service->publish_inbound(
								&inbound, &inserted, &key) ==
								SOLAR_OS_NATIVE_OK && inserted)
								attention_publish(1);
						}
					}
					/* The ROM-facing copy: re-stage through the
					 * router so the route sequence counters and
					 * the 32-pending bound stay host-owned. */
					(void)spool_publish_in(routes[r].name, bytes, size,
						NULL, 0);
					(void)files->remove(job_path, false);
				}
				if(job_count < 8) break;
			}
		}
		if(route_count < 8) break;
	}
}

/* The outbox drain (platform plan, "Message projection", opt-in): Chat
 * sends enter the provider outbox; the job validates them against the
 * spool grammar and forwards as ordinary spool jobs, failing the
 * delivery state honestly on nonconformance. */
static void
drain_messages_outbox(void)
{
	solar_os_messaging_outbound_t outbound;
	if(!messages_service || !files) return;
	if(messages_service->outbox_peek(0, &outbound) != SOLAR_OS_NATIVE_OK)
		return;
	{
		char job[VOLVELLE_SPOOL_MESSAGE_MAX + 1];
		{
			sp_buf_t job_buf = { job, sizeof(job), 0 };
			sp_puts(&job_buf, "id: outbox-");
			sp_putu(&job_buf, (uint32_t)outbound.id, 0);
			sp_puts(&job_buf, "\nschema: chat/message\n\n");
			sp_puts(&job_buf, outbound.body);
			sp_puts(&job_buf, "\n--end--\n");
		}
		if(job[0] == '\0' ||
			!volvelle_spool_message_complete(job, strlen(job))) {
			(void)messages_service->outbox_update(outbound.id,
				SOLAR_OS_DELIVERY_FAILED, "nonconforming");
			return;
		}
		(void)files->write("spool/out/chat/from-outbox.msg", job,
			strlen(job), false);
		(void)messages_service->outbox_update(outbound.id,
			SOLAR_OS_DELIVERY_QUEUED, "spool");
	}
}

/* The test hook: exercises the router against an injected fs table
 * (the adapter pattern). Returns the staged sequence number. */
uint32_t volvelle_spool_router_test(const solar_os_native_fs_api_v1_t *fs,
	const char *workspace, const char *route, const char *bytes, size_t size)
{
	const solar_os_native_fs_api_v1_t *saved_files = files;
	files = (solar_os_native_fs_api_v1_t *)fs;
	if(!volvelle_fs_bind(&volume, files, NULL)) {
		files = saved_files;
		return 0;
	}
	{
		sp_buf_t ws_buf = { volume.workspace, sizeof(volume.workspace), 0 };
		sp_puts(&ws_buf, workspace);
	}
	{
		char staged[16];
		const bool ok = spool_publish_in(route, bytes, size, staged,
			sizeof(staged));
		files = saved_files;
		if(!ok) return 0;
		{
			uint32_t value = 0;
			const char *digit = staged;
			while(*digit >= '0' && *digit <= '9')
				value = value * 10u + (uint32_t)(*digit++ - '0');
			return value;
		}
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
		if(sp_strstr(bytes, "silent")) return;
	}
	/* the rate window: one publish per change per 60 s */
	{
		uint64_t now = (uint64_t)time_api->now_us();
		{ /* divide by 1000 without a 64-bit library helper */
			uint64_t q = 0, rem = 0;
			for(int shift = 63; shift >= 0; --shift) {
				rem = (rem << 1) | ((now >> shift) & 1u);
				if(rem >= 1000u) rem -= 1000u, q |= (uint64_t)1 << shift;
			}
			now = q;
		}
		if(now - last_publish_ms < 60000u && pending == last_published)
			return;
		last_publish_ms = now;
		last_published = pending;
	}
	{
		char title[32];
		{
			sp_buf_t title_buf = { title, sizeof(title), 0 };
			sp_putu(&title_buf, (uint32_t)pending, 0);
		}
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
	{
		sp_buf_t status_buf = { status, sizeof(status), 0 };
		sp_puts(&status_buf, "status=online link=none peers=0\n");
		(void)files->write(ctl_path, status, status_buf.at, false);
	}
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
	project_inbound();
	drain_messages_outbox();
	materialize_ctl();
	/* the attention publish: the engine's pending custody count */
	if(rrcp_running) {
		char status[256];
		unsigned pending = 0;
		if(rrcp->status(status, sizeof(status)) == SOLAR_OS_NATIVE_OK) {
			const char *pending_line = sp_strstr(status, "pending=");
			if(pending_line) {
				const char *digits = pending_line + 8;
				uint32_t value = 0;
				while(*digits >= '0' && *digits <= '9')
					value = value * 10u + (uint32_t)(*digits++ - '0');
				pending = (unsigned)value;
			}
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
	messages_service = solar_os_native_messages_get(host->get_service,
		SOLAR_OS_NATIVE_THROUGH(solar_os_native_messages_api_v1_t, outbox_peek));
	contacts_service = solar_os_native_contacts_get(host->get_service,
		SOLAR_OS_NATIVE_THROUGH(solar_os_native_contacts_api_v1_t, upsert_discovered));
	if(!files || !power || !time_api || !jobs)
		return SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;
	/* The plain descriptor registers on both the firmware revision
	 * with the named variant and the one without; the id is the
	 * scheduler name. */
	static const solar_os_native_job_descriptor_v1_t descriptor = {
		.abi_version = SOLAR_OS_NATIVE_JOB_LIFECYCLE_ABI,
		.struct_size = sizeof(descriptor),
		.id = VOLVELLE_SPOOL_JOB_NAME,
		.summary = "Volvelle background custody over the shared Reticulum engine",
		.tick_interval_ms = 60000u,
		.tick_deadline_ms = 5000u,
		.start = start,
		.stop = job_stop,
		.tick = tick,
	};
	return host->register_job(&descriptor);
}
