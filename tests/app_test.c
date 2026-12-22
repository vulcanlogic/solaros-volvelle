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
#include <sys/stat.h>

/* The embedded-ROM table is empty in the adapter build; the device
 * build generates it with build.py. */
#include "volvelle_roms.h"
const volvelle_embedded_rom_t volvelle_embedded_roms[1] = {{0, 0, 0}};
const size_t volvelle_embedded_rom_count = 0;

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
	(void)path; (void)parents; (void)exist_ok;
	return SOLAR_OS_NATIVE_OK;
}

static int
stub_truncate(const char *path, uint64_t size)
{
	(void)path; (void)size;
	return SOLAR_OS_NATIVE_OK;
}

static int
test_main(void)
{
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
		.cooperate = stub_cooperate,
	};
	static const solar_os_native_fs_api_v1_t fs_table = {
		.abi_version = SOLAR_OS_NATIVE_FS_ABI,
		.struct_size = sizeof(fs_table),
		.resolve = stub_resolve,
		.default_path = stub_default_path,
		.mkdir = stub_mkdir,
		.truncate = stub_truncate,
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
	assert(chdir(root) == 0);
	assert(mkdir("volvelle", 0755) == 0);
	{
		FILE *rom = fopen("volvelle/test.rom", "wb");
		assert(rom);
		fputc(0x00, rom), fputc(0x00, rom);
		fclose(rom);
	}
	const char *smoke = getenv("VOLVELLE_SMOKE_ROM");

	/* usage without a ROM argument */
	{
		char *no_args[1] = {(char *)"volvelle"};
		assert(volvelle_entry(1, no_args) == 1);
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
