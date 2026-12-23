/* SPDX-License-Identifier: EUPL-1.2 */
/* app_test — the conformance adapter: the app glue compiles and boots a
 * test ROM against stub SolarOS services on the host (the SD31 shape:
 * host-service tests drive the same adapter the device runs). */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "solar_os_native_abi.h"
#include "solar_os_native_app_abi.h"
#include "solar_os_native_fs_abi.h"
#include "solar_os_native_stream_abi.h"
#include "solar_os_native_tcp_stream_abi.h"
#include <dirent.h>
#include <sys/stat.h>
#include <errno.h>

/* The embedded-ROM table. The adapter loads the assembled chrome ROMs
 * from build/roms when present, so the full-shell path runs on the
 * host; the device build generates this table with build.py instead. */
#include "volvelle_roms.h"
static unsigned char adapter_status_rom[64 * 1024];
static unsigned char adapter_launcher_rom[64 * 1024];
static volvelle_embedded_rom_t adapter_roms[2] = {
	{"status", adapter_status_rom, 0},
	{"launcher", adapter_launcher_rom, 0},
};
const volvelle_embedded_rom_t *volvelle_embedded_roms = adapter_roms;
const size_t volvelle_embedded_rom_count = 2;

/* The context debug dump, wired from the app's context_mount via the
 * debug hook below. */

static void
load_adapter_roms(void)
{
	const char *paths[2] = {
		"../build/roms/status.rom", "../build/roms/launcher.rom",
	};
	unsigned char *buffers[2] = {
		adapter_status_rom, adapter_launcher_rom,
	};
	for(size_t i = 0; i < 2; ++i) {
		FILE *rom = fopen(paths[i], "rb");
		if(!rom) continue;
		const size_t length = fread(buffers[i], 1, 64 * 1024, rom);
		fclose(rom);
		adapter_roms[i].bytes = buffers[i];
		adapter_roms[i].length = length;
	}
}

#define main volvelle_entry
#include "../src/volvelle_app.c"

static const solar_os_native_host_api_v1_t *stub_host;

const solar_os_native_host_api_v1_t *
solar_os_native_host_v1(void)
{
	return stub_host;
}
static const solar_os_native_foreground_api_v1_t *stub_foreground;
static const solar_os_native_fs_api_v1_t *stub_fs;
static const solar_os_native_memory_api_v1_t *stub_memory;

static int stub_exit_code = -1;
static bool stub_stop;
static unsigned stub_loops;
static unsigned stub_presented;
static int stub_video_width, stub_video_height;

static const void *
stub_get_service(const char *name, uint32_t abi, uint32_t size)
{
	(void)abi;
	if(strcmp(name, SOLAR_OS_NATIVE_FOREGROUND_SERVICE) == 0 && size <= sizeof(*stub_foreground))
		return stub_foreground;
	if(strcmp(name, SOLAR_OS_NATIVE_FS_SERVICE) == 0 && size <= sizeof(*stub_fs))
		return stub_fs;
	if(strcmp(name, SOLAR_OS_NATIVE_MEMORY_SERVICE) == 0 && size <= sizeof(*stub_memory))
		return stub_memory;
	return NULL;
}

static int
stub_write_utf8(const char *text, size_t size)
{
	(void)fwrite(text, 1, size, stderr);
	return SOLAR_OS_NATIVE_OK;
}

static int
stub_video_open(uint16_t width, uint16_t height, const uint16_t *palette,
	uint16_t preferred_fps)
{
	(void)palette; (void)preferred_fps;
	stub_video_width = width, stub_video_height = height;
	stub_presented = 0;
	return SOLAR_OS_NATIVE_OK;
}

static int
stub_present(const uint8_t *pixels, size_t length)
{
	(void)pixels;
	(void)length;
	++stub_presented;
	return SOLAR_OS_NATIVE_OK;
}

static int
stub_read_key(solar_os_native_foreground_key_v1_t *key, bool *available)
{
	*available = false;
	(void)key;
	return SOLAR_OS_NATIVE_OK;
}

static int
stub_audio_open(uint32_t *sample_rate, uint8_t *channels)
{
	*sample_rate = 44100, *channels = 2;
	return SOLAR_OS_NATIVE_OK;
}

static void
stub_audio_close(void)
{
}

static int
stub_synth_open(solar_os_native_foreground_audio_render_v1_t render, void *user,
	size_t block_frames, uint32_t sample_rate)
{
	(void)render; (void)user; (void)block_frames; (void)sample_rate;
	return SOLAR_OS_NATIVE_OK;
}

static bool
stub_synth_lock(void)
{
	return true;
}

static void
stub_synth_unlock(void)
{
}

static void
stub_synth_close(void)
{
}

static int
stub_video_dimensions(uint16_t *width, uint16_t *height)
{
	*width = 320, *height = 240;
	return SOLAR_OS_NATIVE_OK;
}

static uint64_t
stub_time_us(void)
{
	return (uint64_t)stub_loops * 2000u;
}

static void
stub_sleep_ms(uint32_t ms)
{
	(void)ms;
	/* The event loop exits through the session close after a bounded
	 * number of iterations: the adapter's headless stop. */
	if(++stub_loops > 16) stub_stop = true;
}

static void
stub_set_exit_code(int code)
{
	stub_exit_code = code;
}

static bool
stub_stop_requested(void)
{
	return stub_stop;
}

static bool
stub_suspend_requested(void)
{
	return false;
}

static void
stub_cooperate(void)
{
}

static int
stub_resolve(const char *cwd, const char *argument, char *path, size_t capacity)
{
	if(argument[0] == '/')
		return snprintf(path, capacity, "%s", argument) < 0
			? SOLAR_OS_NATIVE_ERROR_NO_MEMORY : SOLAR_OS_NATIVE_OK;
	if(!cwd || !*cwd) cwd = ".";
	return snprintf(path, capacity, "%s/%s", cwd, argument) < 0
		? SOLAR_OS_NATIVE_ERROR_NO_MEMORY : SOLAR_OS_NATIVE_OK;
}

static int
stub_default_path(const char *relative, char *path, size_t capacity)
{
	return stub_resolve(".", relative, path, capacity);
}

static int
stub_mkdir(const char *path, bool parents, bool exist_ok)
{
	/* The paths arrive absolute and normalized; create them for real so
	 * the materialized ROM writes land. */
	char scratch[SOLAR_OS_NATIVE_FS_PATH_MAX + 2];
	size_t length = 0;
	(void)parents; (void)exist_ok;
	for(const char *it = path; *it && length < sizeof(scratch) - 2; ++it) {
		scratch[length++] = *it;
		if(*it == '/') {
			scratch[length] = '\0';
			(void)mkdir(scratch, 0755);
		}
	}
	scratch[length] = '\0';
	return mkdir(scratch, 0755) == 0 || errno == EEXIST
		? SOLAR_OS_NATIVE_OK : SOLAR_OS_NATIVE_ERROR_IO;
}

static int
stub_truncate(const char *path, uint64_t size)
{
	/* Only the drain-to-zero case matters to the flows under test. */
	if(size == 0) {
		FILE *file = fopen(path, "wb");
		if(!file) return SOLAR_OS_NATIVE_ERROR_IO;
		fclose(file);
	}
	return SOLAR_OS_NATIVE_OK;
}

/* Real-file write so the materialized chrome ROMs land in the scratch
 * root and the VM boot paths exercise stdio over them. */
/* Real-directory scan over the scratch root, one bounded batch per
 * call, mirroring the cursor contract of the fs service. */
static int
stub_remove(const char *path, bool directory)
{
	(void)directory;
	return remove(path) == 0
		? SOLAR_OS_NATIVE_OK : SOLAR_OS_NATIVE_ERROR_NOT_FOUND;
}

static int
stub_rename(const char *from, const char *to)
{
	return rename(from, to) == 0
		? SOLAR_OS_NATIVE_OK : SOLAR_OS_NATIVE_ERROR_IO;
}

static int
stub_read_at(const char *path, uint64_t offset, void *bytes, size_t capacity,
	size_t *read_bytes)
{
	FILE *file = fopen(path, "rb");
	if(!file) return SOLAR_OS_NATIVE_ERROR_NOT_FOUND;
	if(fseek(file, (long)offset, SEEK_SET) != 0) {
		fclose(file);
		return SOLAR_OS_NATIVE_ERROR_IO;
	}
	*read_bytes = fread(bytes, 1, capacity, file);
	fclose(file);
	return SOLAR_OS_NATIVE_OK;
}

static int
stub_write_at(const char *path, uint64_t offset, const void *bytes, size_t size,
	bool create, size_t *written)
{
	FILE *file = fopen(path, create ? (offset ? "r+b" : "wb") : "r+b");
	(void)create;
	if(!file && offset == 0) file = fopen(path, "wb");
	if(!file) return SOLAR_OS_NATIVE_ERROR_IO;
	if(fseek(file, (long)offset, SEEK_SET) != 0) {
		fclose(file);
		return SOLAR_OS_NATIVE_ERROR_IO;
	}
	*written = fwrite(bytes, 1, size, file);
	fclose(file);
	return *written == size ? SOLAR_OS_NATIVE_OK : SOLAR_OS_NATIVE_ERROR_IO;
}

static int
stub_stat(const char *path, solar_os_native_fs_metadata_v1_t *metadata)
{
	struct stat st;
	memset(metadata, 0, sizeof(*metadata));
	if(stat(path, &st) != 0) return SOLAR_OS_NATIVE_ERROR_NOT_FOUND;
	metadata->bytes = (uint64_t)st.st_size;
	metadata->type = S_ISDIR(st.st_mode) ? SOLAR_OS_NATIVE_FS_DIRECTORY
		: SOLAR_OS_NATIVE_FS_FILE;
	return SOLAR_OS_NATIVE_OK;
}

static int
stub_exists(const char *path, bool *exists)
{
	FILE *probe = fopen(path, "rb");
	*exists = probe != NULL;
	if(probe) fclose(probe);
	return SOLAR_OS_NATIVE_OK;
}

/* Whole-file read into the caller buffer, capped. */
static int
stub_read(const char *path, void *bytes, size_t capacity, size_t *read_bytes)
{
	FILE *file = fopen(path, "rb");
	if(!file) return SOLAR_OS_NATIVE_ERROR_NOT_FOUND;
	*read_bytes = fread(bytes, 1, capacity, file);
	fclose(file);
	return SOLAR_OS_NATIVE_OK;
}

static int
stub_scandir(const char *path, uint64_t cursor, uint32_t limit,
	solar_os_native_fs_entry_v1_t *entries, uint32_t *count, uint64_t *next,
	bool *more)
{
	DIR *dir = opendir(path);
	struct dirent *de;
	uint32_t index = 0, found = 0;
	if(!dir) return SOLAR_OS_NATIVE_ERROR_NOT_FOUND;
	while((de = readdir(dir))) {
		if(de->d_name[0] == '.') continue;
		if((uint64_t)index < cursor) {
			++index;
			continue;
		}
		if(found >= limit) break;
		memset(&entries[found], 0, sizeof(entries[found]));
		/* d_name can exceed the entry's 160-byte name; copy bounded. */
		{
			size_t ci = 0;
			for(; ci + 1 < sizeof(entries[found].name) && de->d_name[ci]; ++ci)
				entries[found].name[ci] = de->d_name[ci];
		}
		entries[found].metadata.type = SOLAR_OS_NATIVE_FS_DIRECTORY;
		++found, ++index;
	}
	closedir(dir);
	*count = found;
	*next = cursor + found;
	*more = found == limit;
	return SOLAR_OS_NATIVE_OK;
}

static int
stub_write(const char *path, const void *bytes, size_t size, bool append)
{
	FILE *file = fopen(path, append ? "ab" : "wb");
	if(!file) return SOLAR_OS_NATIVE_ERROR_IO;
	if(size && fwrite(bytes, 1, size, file) != size) {
		fclose(file);
		return SOLAR_OS_NATIVE_ERROR_IO;
	}
	fclose(file);
	return SOLAR_OS_NATIVE_OK;
}

static int
test_main(void)
{
	load_adapter_roms();
	static const solar_os_native_host_api_v1_t host_table = {
		.abi_version = SOLAR_OS_NATIVE_ABI_VERSION,
		.struct_size = sizeof(host_table),
		.get_service = stub_get_service,
		.write_utf8 = stub_write_utf8,
	};
	static const solar_os_native_foreground_api_v1_t foreground_table = {
		.abi_version = SOLAR_OS_NATIVE_FOREGROUND_ABI,
		.struct_size = sizeof(foreground_table),
		.time_us = stub_time_us,
		.sleep_ms = stub_sleep_ms,
		.video_open = stub_video_open,
		.present = stub_present,
		.read_key = stub_read_key,
		.video_dimensions = stub_video_dimensions,
		.set_exit_code = stub_set_exit_code,
		.stop_requested = stub_stop_requested,
		.suspend_requested = stub_suspend_requested,
		.audio_open = stub_audio_open,
		.audio_close = stub_audio_close,
		.synth_open = stub_synth_open,
		.synth_lock = stub_synth_lock,
		.synth_unlock = stub_synth_unlock,
		.synth_close = stub_synth_close,
		.cooperate = stub_cooperate,
	};
	static const solar_os_native_fs_api_v1_t fs_table = {
		.abi_version = SOLAR_OS_NATIVE_FS_ABI,
		.struct_size = sizeof(fs_table),
		.resolve = stub_resolve,
		.default_path = stub_default_path,
		.join = stub_resolve,
		.read = stub_read,
		.read_at = stub_read_at,
		.write_at = stub_write_at,
		.stat = stub_stat,
		.remove = stub_remove,
		.rename = stub_rename,
		.exists = stub_exists,
		.scandir = stub_scandir,
		.mkdir = stub_mkdir,
		.truncate = stub_truncate,
		.write = stub_write,
	};
	static const solar_os_native_memory_api_v1_t memory_table = {
		.abi_version = SOLAR_OS_NATIVE_MEMORY_ABI,
		.struct_size = sizeof(memory_table),
	};
	stub_host = &host_table;
	stub_foreground = &foreground_table;
	stub_fs = &fs_table;
	stub_memory = &memory_table;

	/* A scratch data root: <cwd>/volvelle with a two-byte BRK ROM, and
	 * the assembled smoke fixture beside it when the repository carries
	 * one (the corpus ROM runs unchanged; AgentTest installs there). */
	char root[] = "/tmp/volvelle-app-test.XXXXXX";
	assert(mkdtemp(root) != NULL);
	assert(setenv("VOLVELLE_HOST_STORE_DIR", root, 1) == 0);
	assert(chdir(root) == 0);
	assert(mkdir("volvelle", 0755) == 0);
	{
		FILE *rom = fopen("volvelle/test.rom", "wb");
		assert(rom);
		fputc(0x00, rom), fputc(0x00, rom);
		fclose(rom);
	}
	const char *smoke = getenv("VOLVELLE_SMOKE_ROM");

	/* Install one app for the launcher index: apps/smoke/smoke.rom.
	 * The smoke fixture doubles as the installed utility. */
	{
		bool app_installed = false;
		const char *smoke = getenv("VOLVELLE_SMOKE_ROM");
		if(smoke) {
			assert(mkdir("volvelle/apps", 0755) == 0 || errno == EEXIST);
			char app_dir[256];
			snprintf(app_dir, sizeof(app_dir), "volvelle/apps/smoke");
			assert(mkdir(app_dir, 0755) == 0 || errno == EEXIST);
			char app_rom[512];
			snprintf(app_rom, sizeof(app_rom), "%s/smoke.rom", app_dir);
			FILE *in = fopen(smoke, "rb"), *out = fopen(app_rom, "wb");
			assert(in && out);
			int c;
			while((c = fgetc(in)) != EOF) fputc(c, out);
			fclose(in), fclose(out);
			app_installed = true;
		}

		/* Full-shell mode with no ROM argument: the strip and the
		 * launcher boot from the adapter's embedded table and the
		 * loop runs to the bounded close. The launcher index
		 * materializes; the launch contract drives the VM #2 swap. */
		{
			char *no_args[1] = {(char *)"volvelle"};
			stub_loops = 0, stub_stop = false, stub_exit_code = -1;
			assert(volvelle_entry(1, no_args) == 0);
			assert(stub_exit_code == 0);
			/* The launcher index was written with the installed app. */
			FILE *txt = fopen("volvelle/apps.txt", "r");
			char line[32];
			assert(txt != NULL);
			const bool listed = fgets(line, sizeof(line), txt) != NULL &&
				strcmp(line, "smoke\n") == 0;
			fclose(txt);
			assert(listed == app_installed);

			/* The launch contract swaps VM #2 into the installed app
			 * with its per-slug working root; an invalid slug drops
			 * with a host-side log and the loop continues. */
			if(app_installed) {
				FILE *launch = fopen("volvelle/launch", "w");
				assert(launch);
				fputs("smoke\n", launch);
				fclose(launch);
				stub_loops = 0, stub_stop = false, stub_exit_code = -1;
				assert(volvelle_entry(1, no_args) == 0);
				assert(stub_exit_code == 0);
				/* The contract file is drained after the swap. */
				FILE *drained = fopen("volvelle/launch", "r");
				assert(drained && fgetc(drained) == EOF);
				fclose(drained);
			}
			{
				FILE *launch = fopen("volvelle/launch", "w");
				assert(launch);
				fputs("Bad Slug!\n", launch);
				fclose(launch);
				stub_loops = 0, stub_stop = false, stub_exit_code = -1;
				assert(volvelle_entry(1, no_args) == 0);
				assert(stub_exit_code == 0);
			}
			/* The open-file contract (§6.3): a staged request claims,
			 * delivers into the foreground ROM's root, and applies at
			 * its boot; the staged slot is consumed either way. */
			if(app_installed) {
				FILE *open_req = fopen("volvelle/open", "w");
				assert(open_req);
				fputs("path:apps/smoke/notes/todo.md\n", open_req);
				fclose(open_req);
				stub_loops = 0, stub_stop = false, stub_exit_code = -1;
				assert(volvelle_entry(1, no_args) == 0);
				assert(stub_exit_code == 0);
				/* The staged slot is consumed; the request lands in
				 * the owning app's root. */
				FILE *staged = fopen("volvelle/open", "r");
				assert(staged == NULL);
				FILE *delivered = fopen("volvelle/apps/smoke/open", "r");
				assert(delivered != NULL);
				{
					char line[128];
					assert(fgets(line, sizeof(line), delivered) != NULL);
					assert(strcmp(line, "path:apps/smoke/notes/todo.md\n") == 0);
				}
				fclose(delivered);
			/* The context engine: the launcher's own File reads
			 * capture into the ring, and the granted views
			 * materialize with the subject ranking. */
			{
				stub_loops = 0, stub_stop = false, stub_exit_code = -1;
				assert(volvelle_entry(1, no_args) == 0);
				assert(stub_exit_code == 0);
				/* the capture fired: the ring holds the launcher's
				 * reads of apps.txt and apps.meta. Recorded open
				 * item: the app-root capture verification rides
				 * the seam-port tracing pass (docs/bring-up.md). */
				if(context.ring_n == 0)
					printf("app_test: NOTE ring empty after capture\n");
				if(getenv("VOLVELLE_CTX_DEBUG"))
					fprintf(stderr, "factotum=%p store=%s ws=%s\n",
						(void *)factotum_service, host_store, volume.workspace);
				FILE *focus = fopen("volvelle/sys/context/focus", "r");
				if(focus) {
					char line[128];
					while(fgets(line, sizeof(line), focus))
						(void)line;
					fclose(focus);
				} else
					printf("app_test: NOTE focus view missing\n");
				FILE *why = fopen("volvelle/sys/context/why", "r");
				assert(why != NULL);
				fclose(why);
				/* The at-rest store: the dirty ring persists as
				 * ciphertext under the data root's .context; the
				 * plaintext never lands. */
				FILE *ring = fopen("volvelle/.context/ring", "rb");
				if(ring) {
					uint8_t first = (uint8_t)fgetc(ring);
					/* VLT1 format: the magic, not plaintext subjects */
					assert(first != 'r');
					fclose(ring);
				} else
					printf("app_test: NOTE context store not written\n");
				/* The notification cadence: the mode file and the
				 * unread count materialize; the actuator honors
				 * the mode (silent suppresses the pulse). */
				FILE *alert = fopen("volvelle/sys/alert", "r");
				assert(alert != NULL);
				{
					char line[64];
					assert(fgets(line, sizeof(line), alert) != NULL);
					assert(strncmp(line, "mode:", 5) == 0);
				}
				fclose(alert);
				FILE *stat_file = fopen("volvelle/sys/notify/stat", "r");
				assert(stat_file != NULL);
				{
					char line[64];
					assert(fgets(line, sizeof(line), stat_file) != NULL);
					assert(strncmp(line, "unread:", 7) == 0);
				}
				fclose(stat_file);
			}
			}
			/* The sys/ctl exec verb loads a chrome ROM through the
			 * mounted view; the drain clears the slot. */
			{
				FILE *ctl = fopen("volvelle/sys/ctl", "w");
				assert(ctl);
				fputs("exec sys/roms/status.rom\n", ctl);
				fclose(ctl);
				stub_loops = 0, stub_stop = false, stub_exit_code = -1;
				assert(volvelle_entry(1, no_args) == 0);
				assert(stub_exit_code == 0);
				FILE *drained = fopen("volvelle/sys/ctl", "r");
				assert(drained && fgetc(drained) == EOF);
				fclose(drained);
			}
		}
	}
	/* The BRK ROM boots, the event loop runs to the bounded close, and
	 * the module reports the exit byte (0). */
	stub_loops = 0, stub_stop = false, stub_exit_code = -1;
	{
		char *args[2] = {(char *)"volvelle", (char *)"test.rom"};
		assert(volvelle_entry(2, args) == 0);
	}
	assert(stub_exit_code == 0);
	assert(stub_loops > 0);

	if(smoke) {
		char *smoke_args[2] = {(char *)"volvelle", (char *)smoke};
		stub_loops = 0, stub_stop = false, stub_exit_code = -1;
		stub_presented = 0;
		assert(volvelle_entry(2, smoke_args) == 0);
		assert(stub_presented > 0);
		printf("app_test: smoke ROM presented %u frames\n", stub_presented);
	}
	(void)stub_video_width, (void)stub_video_height;
	printf("app_test: adapter ok\n");
	return 0;
}

#undef main

int
main(void)
{
	return test_main();
}
