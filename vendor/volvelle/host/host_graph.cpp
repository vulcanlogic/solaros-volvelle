/* Host-graph runtime: C++ implementation of the C ABI in host_graph.h.
 * SPDX-License-Identifier: EUPL-1.2
 */
#include "host_graph.h"

#include "microflo/microflo.h"
#include "microflo/graphloader.hpp"
#include "microflo/component.hpp"
#include "microflo/io.hpp"
#include "volvelle_env.h"
#include "fs_port_posix.h"
#include "clock_port_posix.h"
#include "rns_host.h"

#include <sys/time.h>

#include <stdio.h>
#include <string.h>

extern bool registerVolvelleComponents(ComponentRegistry &registry);


namespace {

// Real-time clock for graph generators (clock/Tick paces on
// IO::TimerCurrentMs — NullIO's virtual clock never advances).
class HostIO : public NullIO {
public:
	long TimerCurrentMs() {
		struct timeval tv;
		gettimeofday(&tv, 0);
		return (long)(tv.tv_sec * 1000 + tv.tv_usec / 1000);
	}
};

struct HostGraphState {
	bool booted;
	Network *network;
	FixedMessageQueue *queue;
};

HostGraphState state_;

} // namespace

int host_graph_boot(const char *appRoot)
{
	// one graph at a time: the previous app's graph dies with its session
	host_graph_stop();

	char path[1024];
	if ((size_t)snprintf(path, sizeof path, "%s/graphs/host.json", appRoot) >= sizeof path) {
		return 0;
	}
	FILE *f = fopen(path, "rb");
	if (!f) {
		return 0; // no graph: standalone ROM, the ladder's first rung
	}
	static char json[16384];
	const size_t len = fread(json, 1, sizeof json - 1, f);
	json[len] = '\0';
	fclose(f);

	static ComponentRegistry registry;
	registry.reset();
	if (!registerVolvelleComponents(registry)) {
		fprintf(stderr, "[graph] component registration failed\n");
		return -1;
	}

	// The environment binds to the app's own working root: the same root
	// the ROM's File device resolves against, so `.kv/` and `spool/` are
	// shared ground between the ROM and its graph.
	static VolvelleEnv env;
	static char rootBuf[1024];
	if ((size_t)snprintf(rootBuf, sizeof rootBuf, "%s", appRoot) >= sizeof rootBuf) {
		return -1;
	}
	static char rootStore[1024];
	snprintf(rootStore, sizeof rootStore, "%s", rootBuf);
	env.fs = fs_port_posix(rootBuf);
	env.clock = clock_port_posix();
	env.rns = (const VolvelleRns *)volvelle_rns_seam();
	env.rootPath = rootStore;
	volvelle_set_env(&env);

	state_.queue = new FixedMessageQueue();
	state_.network = new Network(new HostIO(), state_.queue, &registry);
	GraphLoader loader(*state_.network);
	Packet err;
	const MicroFlo::Error loadErr = loader.load(json, len, err);
	if (loadErr != MicroFlo::ErrorOk) {
		char source[64], message[192];
		uint8_t code = 0;
		Packet::errorEnvelope(err, code, source, sizeof source, message, sizeof message);
		fprintf(stderr, "[graph] load failed: %d %s: %s\n", (int)loadErr, source, message);
		delete state_.network;
		delete state_.queue;
		state_.network = 0;
		state_.queue = 0;
		return -1;
	}
	state_.network->start();
	state_.network->runTick();
	state_.network->runTick();
	state_.booted = true;
	if(getenv("VOLVELLE_GRAPH_DEBUG")) {
		for(int i = 1; i < MICROFLO_MAX_NODES; i++) {
			/* nodes[] is private; skip — the loader debug is enough */
			break;
		}
	}
	fprintf(stderr, "[graph] booted %s\n", path);
	return 1;
}

void host_graph_tick(void)
{
	if (state_.booted && state_.network) {
		state_.network->runTick();
	}
}

void host_graph_stop(void)
{
	if (state_.network) {
		state_.network->clearNodes();
		delete state_.network;
		state_.network = 0;
	}
	if (state_.queue) {
		delete state_.queue;
		state_.queue = 0;
	}
	state_.booted = false;
}
