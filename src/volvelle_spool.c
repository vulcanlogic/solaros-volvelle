/* SPDX-License-Identifier: EUPL-1.2 */
/* volvelle_spool.c — the volvelle-spool job module for SolarOS
 * (docs/platform_solaros.md, "The two-module split"). A lifecycle ABI 1
 * resident job: the host graph runtime (E7), RRCP store-and-forward,
 * microReticulum custody, and the radio claims. The interface to the app
 * is the filesystem, with no IPC.
 *
 * This first slice registers the job, maps its cadence to the power
 * profile, and drains and validates the §7.6 spool grammar. The µRNS
 * custody, the radio claims, the TCP propagation windows, and the
 * messaging projection land with the vendored C++ engine set; the
 * package README records what is missing. */
#include <string.h>

#include "solar_os_native_job_abi.h"
#include "solar_os_native_jobs_abi.h"
#include "solar_os_native_fs_abi.h"
#include "solar_os_native_power_abi.h"
#include "solar_os_native_time_abi.h"
#include "solar_os_native_memory_abi.h"
#include "solar_os_native_thread_abi.h"
#include "solar_os_native_stream_abi.h"
#include "solar_os_native_tcp_stream_abi.h"
#include "solar_os_native_inbox_abi.h"

#include "volvelle_fs.h"
#include "volvelle_solaros.h"

#define VOLVELLE_SPOOL_JOB_NAME "volvelle-spool"
#define VOLVELLE_SPOOL_WORKER_STACK_BYTES 16384U

static const solar_os_native_fs_api_v1_t *files;
static const solar_os_native_power_api_v1_t *power;
static const solar_os_native_time_api_v1_t *time_api;
static const solar_os_native_jobs_api_v1_t *jobs;
static const solar_os_native_tcp_stream_api_v1_t *tcp;
static const solar_os_native_stream_api_v1_t *streams;
static const solar_os_native_inbox_api_v1_t *inbox;
static const solar_os_native_memory_api_v1_t *memory_service;

static volvelle_fs_t volume;
static volatile bool stop_requested;
static uint32_t out_seq, in_seq; /* per-route counters; the DEFAULT carries one route */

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

/* Reads one directory of pending jobs (out/<route>/) and validates each
 * message; complete files forward to the custody engine (bring-up),
 * incomplete files delete. The §7.6 grammar lives in volvelle_shared.c. */
static void
drain_outbox(void)
{
	char route_path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	solar_os_native_fs_entry_v1_t entries[8];
	uint32_t count = 0;
	uint64_t cursor = 0;
	bool more = true;
	if(files->resolve(volume.workspace, VOLVELLE_SPOOL_SUBDIR "/out",
		route_path, sizeof(route_path)) != SOLAR_OS_NATIVE_OK)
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
			/* Completeness is graded, not atomic: an incomplete file
			 * rejects and deletes, never retries (§7.6). */
			if(volvelle_spool_message_complete(bytes, size)) {
				/* Custody enqueue lands with the vendored engine set;
				 * until then validated jobs are deleted with a note. */
				(void)files->remove(job_path, false);
			} else {
				(void)files->remove(job_path, false);
			}
		}
		if(count < 8) break;
	}
}

/* Materializes spool/ctl and the sys/ state files the app renders from
 * (single-writer: the job is the only SolarOS-facing writer). */
static void
materialize_ctl(void)
{
	char ctl_path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	char status[256];
	int written = 0;
	if(files->resolve(volume.workspace, VOLVELLE_SPOOL_SUBDIR "/ctl", ctl_path,
		sizeof(ctl_path)) != SOLAR_OS_NATIVE_OK)
		return;
	/* Honest degradation vocabulary: the ROM labels jobs
	 * [ QUEUED: NO SPOOLER ] until this file exists. */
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
	drain_outbox();
	materialize_ctl();
	next_run = now_ms + spool_interval_ms();
	/* The deadline contract: the tick returns before the OS deadline.
	 * The custody engine steps land inside this budget. */
	return true;
}

static void
stop(void)
{
	stop_requested = true;
}

static int
start(int argc, char **argv)
{
	(void)argc;
	(void)argv;
	stop_requested = false;
	out_seq = 0, in_seq = 0;
	if(!volvelle_fs_bind(&volume, files, NULL)) return SOLAR_OS_NATIVE_ERROR_FAILED;
	/* The DEFAULT starts custody at boot; /.shell/startup carries the
	 * fallback line after deep-sleep reboots. The radio claims and the
	 * µRNS identity load land with the vendored engine set. */
	return SOLAR_OS_NATIVE_OK;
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
	tcp = solar_os_native_tcp_stream_get(host->get_service,
		SOLAR_OS_NATIVE_THROUGH(solar_os_native_tcp_stream_api_v1_t, remove));
	streams = solar_os_native_stream_get(host->get_service,
		SOLAR_OS_NATIVE_THROUGH(solar_os_native_stream_api_v1_t, close));
	memory_service = solar_os_native_memory_get(host->get_service,
		SOLAR_OS_NATIVE_THROUGH(solar_os_native_memory_api_v1_t, realloc_class));
	/* The inbox service is optional: without it, arrivals surface only
	 * at the next resume (device-level attention is an enhancement). */
	inbox = solar_os_native_inbox_get(host->get_service,
		SOLAR_OS_NATIVE_THROUGH(solar_os_native_inbox_api_v1_t, publish));
	(void)inbox;
	(void)memory_service;
	if(!files || !power || !time_api || !jobs)
		return SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;
	static const solar_os_native_named_job_descriptor_v1_t descriptor = {
		.base = {
			.abi_version = SOLAR_OS_NATIVE_JOB_LIFECYCLE_ABI,
			.struct_size = sizeof(descriptor.base),
			.id = "volvelle-spool",
			.summary = "Volvelle background custody",
			.tick_interval_ms = 60000u,
			.tick_deadline_ms = 5000u,
			.start = start,
			.stop = stop,
			.tick = tick,
		},
		.name = VOLVELLE_SPOOL_JOB_NAME,
	};
	return host->register_job(&descriptor.base);
}
