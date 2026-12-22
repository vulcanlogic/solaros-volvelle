/* SPDX-License-Identifier: EUPL-1.2 */
/* volvelle_messaging.c — the messaging-volvelle provider library
 * (docs/platform_solaros.md, "Contacts and messaging integration"). A
 * lifecycle ABI 1 library loaded by the volvelle-spool worker. Core
 * discovers it with a temporary lease; discovery registers the
 * `volvelle` class through messages.provider and restores the saved
 * instance. The class pins the image through shutdown.
 *
 * The projection is opt-in at runtime through sys/config/. This first
 * slice registers the class and instance skeleton and records the grant
 * shape; the contact mirror, the message projection, and the outbox
 * drain land with the vendored engine set in the worker.
 *
 * SolarOS reserves instance IDs 1-3 for its gateway, meshcore, and link
 * defaults; it allocates 4-255 at runtime. The provider library never
 * claims `credentials`: no secret crosses into a foreign store. */
#include <string.h>

#include "solar_os_native_library_abi.h"
#include "solar_os_native_contacts_abi.h"
#include "solar_os_native_message_provider_abi.h"
#include "solar_os_messaging_types_v1.h"

#define VOLVELLE_PROVIDER_CLASS "volvelle"
#define VOLVELLE_PROVIDER_ID "volvelle"

/* The class registration handle, held until shutdown. */
static solar_os_native_handle_t class_registration;
static const solar_os_native_message_provider_api_v1_t *provider_service;

/* The `volvelle` class: one instance per install, contact and message
 * projection from the spool directories through the same filesystem
 * interface, no IPC. The operations callbacks (create, configure,
 * connect, and the projection path) land with the vendored engine set. */
static const solar_os_native_message_class_v1_t volvelle_class = {
	.name = VOLVELLE_PROVIDER_CLASS,
	.capabilities = 0,
	.connection_oriented = false,
	.library_lease = 0, /* set by discovery with the live lease */
	.user = NULL,
	.operations = {0},
};

static int
discover(solar_os_native_handle_t library_lease)
{
	if(!provider_service || !provider_service->register_library_class)
		return SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;
	volvelle_class.library_lease = library_lease;
	return provider_service->register_library_class(&volvelle_class,
		&class_registration);
}

/* The library descriptor advertises the discovery table; Core calls
 * discover with a temporary lease after load. */
static const solar_os_native_message_provider_discovery_v1_t discovery_api = {
	.abi_version = SOLAR_OS_NATIVE_MESSAGE_PROVIDER_DISCOVERY_ABI,
	.struct_size = sizeof(discovery_api),
	.discover = discover,
};

static int
library_shutdown(void)
{
	/* Shutdown detaches its instances and closes the class to release
	 * the image pin before unload. The instance detach lands with the
	 * projection slice; the class close is unconditional. */
	if(provider_service && class_registration && provider_service->close_class) {
		const int result = provider_service->close_class(class_registration);
		class_registration = 0;
		return result;
	}
	return SOLAR_OS_NATIVE_OK;
}

static const solar_os_native_library_descriptor_v1_t descriptor = {
	.abi_version = SOLAR_OS_NATIVE_LIBRARY_LIFECYCLE_ABI,
	.struct_size = sizeof(descriptor),
	.id = VOLVELLE_PROVIDER_ID,
	.summary = "Volvelle contacts and messages provider",
	.api = (const solar_os_native_library_api_header_v1_t *)&discovery_api,
	.shutdown = library_shutdown,
};

int
app_main(int argc, char **argv)
{
	(void)argc;
	(void)argv;
	const solar_os_native_library_host_api_v1_t *host = solar_os_native_library_host_v1();
	if(!host || !host->get_service || !host->register_library)
		return SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;
	{
		const void *table = host->get_service(SOLAR_OS_NATIVE_MESSAGE_PROVIDER_SERVICE,
			SOLAR_OS_NATIVE_MESSAGE_PROVIDER_ABI, 48u);
		if(table) provider_service = (const solar_os_native_message_provider_api_v1_t *)table;
	}
	if(!provider_service)
		return SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;
	return host->register_library(&descriptor);
}
