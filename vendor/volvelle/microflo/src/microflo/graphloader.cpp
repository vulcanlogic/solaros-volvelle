/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 * MicroFlo may be freely distributed under the MIT license
 */

#include "graphloader.hpp"
#include <ArduinoJson.h>
#include <string.h>

namespace {

#define GRAPH_FAIL(code_, message_) \
    do { \
        out_error = Packet::makeError((code_), "graph", (message_)); \
        return MicroFlo::ErrorGraphLoadFailed; \
    } while (0)

// FBP graph node ids ("processes" keys) mapped to network node ids
struct NodeNames {
    char names[MICROFLO_MAX_NODES][MICROFLO_MAX_NODE_NAME + 1];
    MicroFlo::NodeId ids[MICROFLO_MAX_NODES];
    int count;

    NodeNames() : count(0) {}

    bool add(const char *name, MicroFlo::NodeId id) {
        if (count >= MICROFLO_MAX_NODES) {
            return false;
        }
        const size_t len = strlen(name);
        if (len == 0 || len > MICROFLO_MAX_NODE_NAME) {
            return false;
        }
        if (find(name) >= 0) {
            return false; // duplicate process id
        }
        strncpy(names[count], name, MICROFLO_MAX_NODE_NAME);
        names[count][MICROFLO_MAX_NODE_NAME] = '\0';
        ids[count] = id;
        count++;
        return true;
    }

    int find(const char *name) const {
        if (!name) {
            return -1;
        }
        for (int i = 0; i < count; i++) {
            if (strcmp(names[i], name) == 0) {
                return i;
            }
        }
        return -1;
    }
};

// JSON value -> Packet under the declared value model. Objects/arrays and
// fractional numbers are outside the model and rejected (ERR_BAD_INPUT at
// the call site).
bool jsonToPacket(JsonVariant v, Packet &out)
{
    if (v.isNull()) {
        out = Packet::bang(); // FBP null data convention: a bang pulse
        return true;
    }
    if (v.is<bool>()) {
        out = Packet::makeBool(v.as<bool>());
        return true;
    }
    if (v.is<const char *>()) {
        const char *s = v.as<const char *>();
        if (strlen(s) > MICROFLO_MAX_STR_BYTES) {
            return false; // caller distinguishes ERR_LIMIT
        }
        out = Packet::makeStr(s, strlen(s));
        return true;
    }
    if (v.is<long>()) {
        out = Packet::makeInt((int32_t)v.as<long>());
        return true;
    }
    if (v.is<JsonObject>() || v.is<JsonArray>()) {
        // Objects/arrays encode as MsgPack in a Bytes packet — the cross-
        // variant record form (volvelle components.md §1: Bytes packets
        // carry decoded MsgPack values on NoFlo, raw bytes on MicroFlo).
        uint8_t buf[MICROFLO_MAX_PACKET_BYTES];
        const size_t n = serializeMsgPack(v, buf, sizeof buf);
        if (n == 0) {
            return false;
        }
        out = Packet::makeBytes(buf, n);
        return true;
    }
    if (v.is<double>()) {
        const double d = v.as<double>();
        if (d != (double)((int32_t)d)) {
            return false; // fractional: outside the value model
        }
        out = Packet::makeInt((int32_t)d);
        return true;
    }
    return false;
}

} // namespace

MicroFlo::Error GraphLoader::load(const char *json, size_t length, Packet &out_error)
{
    network_.clearNodes();

    JsonDocument doc;
    const DeserializationError parseError = deserializeJson(doc, json, length);
    if (parseError) {
        GRAPH_FAIL(ErrorCode::ERR_PARSE, parseError.c_str());
    }

    // Dialect acceptance (vendored patch, volvelle): the shared bundle
    // graph format is the classic NoFlo .json document — `nodes` array,
    // `edges` with source/target, `inits` for IIPs — which the web
    // runtime's @noflo/graph consumes natively. The canonical fbp-graph
    // form (processes/connections/src/tgt) stays accepted. Both carry the
    // same model; ids map to network node ids by name.
    const bool nofloDialect = doc["processes"].isNull();
    if (doc["processes"].isNull() && !doc["nodes"].is<JsonArray>()) {
        GRAPH_FAIL(ErrorCode::ERR_PARSE, "missing processes map or nodes list");
    }

    NodeNames nodeNames;

    // --- nodes -----------------------------------------------------------
    if (nofloDialect) {
        for (JsonVariant nodeVar : doc["nodes"].as<JsonArray>()) {
            JsonObject node = nodeVar.as<JsonObject>();
            if (!node["id"].is<const char *>()) {
                GRAPH_FAIL(ErrorCode::ERR_PARSE, "node missing id");
            }
            if (!node["component"].is<const char *>()) {
                GRAPH_FAIL(ErrorCode::ERR_PARSE, "node missing component");
            }
            const char *nodeName = node["id"].as<const char *>();
            const char *componentName = node["component"].as<const char *>();

            MicroFlo::NodeId nodeId = 0;
            const MicroFlo::Error err = network_.addNode(componentName, &nodeId);
            if (err == MicroFlo::ErrorUnknownComponent) {
                GRAPH_FAIL(ErrorCode::ERR_NOT_FOUND, componentName);
            } else if (err != MicroFlo::ErrorOk) {
                GRAPH_FAIL(ErrorCode::ERR_LIMIT, "node limit exceeded");
            }
            if (!nodeNames.add(nodeName, nodeId)) {
                GRAPH_FAIL(ErrorCode::ERR_LIMIT, "node id invalid or too long");
            }
        }
    } else {
    JsonObject processes = doc["processes"].as<JsonObject>();
    for (JsonPair kv : processes) {
        const char *nodeName = kv.key().c_str();
        JsonVariant def = kv.value();
        if (!def["component"].is<const char *>()) {
            GRAPH_FAIL(ErrorCode::ERR_PARSE, "process missing component");
        }
        const char *componentName = def["component"].as<const char *>();

        MicroFlo::NodeId nodeId = 0;
        const MicroFlo::Error err = network_.addNode(componentName, &nodeId);
        if (err == MicroFlo::ErrorUnknownComponent) {
            GRAPH_FAIL(ErrorCode::ERR_NOT_FOUND, componentName);
        } else if (err != MicroFlo::ErrorOk) {
            GRAPH_FAIL(ErrorCode::ERR_LIMIT, "node limit exceeded");
        }
        if (!nodeNames.add(nodeName, nodeId)) {
            GRAPH_FAIL(ErrorCode::ERR_LIMIT, "process id invalid or too long");
        }
    }
    }

    // --- connections -------------------------------------------------------
    // Edges connect process outports to process inports; IIPs inject
    // startup data into (latch) inports per the shared contract. Both
    // dialects normalize onto one endpoint shape here.
    JsonVariant connectionsVar = doc["connections"];
    if (nofloDialect) {
        connectionsVar = doc["edges"];
    }
    if (!connectionsVar.isNull() && connectionsVar.is<JsonArray>()) {
        for (JsonVariant connVar : connectionsVar.as<JsonArray>()) {
            JsonObject conn = connVar.as<JsonObject>();
            JsonObject src = nofloDialect ? conn["source"].as<JsonObject>() : conn["src"].as<JsonObject>();
            JsonObject tgt = nofloDialect ? conn["target"].as<JsonObject>() : conn["tgt"].as<JsonObject>();
            const char *tgtProcess = nofloDialect ? tgt["id"] | (const char *)0 : tgt["process"] | (const char *)0;
            if (tgt.isNull() || !tgtProcess || !tgt["port"].is<const char *>()) {
                GRAPH_FAIL(ErrorCode::ERR_PARSE, "connection missing target");
            }

            const int tgtIdx = nodeNames.find(tgtProcess);
            if (tgtIdx < 0) {
                GRAPH_FAIL(ErrorCode::ERR_NOT_FOUND, "connection target process unknown");
            }
            const MicroFlo::NodeId tgtNode = nodeNames.ids[tgtIdx];

            if (src.isNull() || !(nofloDialect ? (src["id"] | (const char *)0) : (src["process"] | (const char *)0))) {
                // --- IIP -----------------------------------------------------
                JsonVariant data;
                if (!src.isNull()) {
                    data = src["data"];
                }
                if (data.isUnbound()) {
                    GRAPH_FAIL(ErrorCode::ERR_PARSE, "IIP missing data");
                }
                const MicroFlo::PortId port = network_.inPortIndex(tgtNode, tgt["port"].as<const char *>());
                if (port < 0) {
                    GRAPH_FAIL(ErrorCode::ERR_NOT_FOUND, "connection target port unknown");
                }
                if (!network_.isLatchInport(tgtNode, port)) {
                    GRAPH_FAIL(ErrorCode::ERR_BAD_INPUT, "IIP target must be a latch inport");
                }
                // Over-long strings are a limit violation, not a model one
                if (data.is<const char *>() && strlen(data.as<const char *>()) > MICROFLO_MAX_STR_BYTES) {
                    GRAPH_FAIL(ErrorCode::ERR_LIMIT, "IIP string too long");
                }
                Packet pkt;
                if (!jsonToPacket(data, pkt)) {
                    GRAPH_FAIL(ErrorCode::ERR_BAD_INPUT, "IIP payload outside the value model");
                }
                const MicroFlo::Error err = network_.sendMessageTo(tgtNode, port, pkt);
                if (err != MicroFlo::ErrorOk) {
                    GRAPH_FAIL(ErrorCode::ERR_LIMIT, "message queue full");
                }
            } else {
                // --- edge ------------------------------------------------------
                if (!src["port"].is<const char *>()) {
                    GRAPH_FAIL(ErrorCode::ERR_PARSE, "connection missing source port");
                }
                const char *srcProcess = nofloDialect ? src["id"].as<const char *>() : src["process"].as<const char *>();
                const int srcIdx = nodeNames.find(srcProcess);
                if (srcIdx < 0) {
                    GRAPH_FAIL(ErrorCode::ERR_NOT_FOUND, "connection source process unknown");
                }
                const MicroFlo::NodeId srcNode = nodeNames.ids[srcIdx];

                const MicroFlo::PortId srcPort = network_.outPortIndex(srcNode, src["port"].as<const char *>());
                if (srcPort < 0) {
                    GRAPH_FAIL(ErrorCode::ERR_NOT_FOUND, "connection source port unknown");
                }
                const MicroFlo::PortId tgtPort = network_.inPortIndex(tgtNode, tgt["port"].as<const char *>());
                if (tgtPort < 0) {
                    GRAPH_FAIL(ErrorCode::ERR_NOT_FOUND, "connection target port unknown");
                }
                const MicroFlo::Error err = network_.connect(srcNode, srcPort, tgtNode, tgtPort);
                if (err != MicroFlo::ErrorOk) {
                    GRAPH_FAIL(ErrorCode::ERR_LIMIT, "edge limit exceeded");
                }
            }
        }
    }

    // --- NoFlo-dialect IIPs (inits) ------------------------------------------
    // `{ data, target: { id, port } }` — same latch-target and value-model
    // rules as the canonical inline form.
    JsonVariant initsVar = doc["inits"];
    if (!initsVar.isNull() && initsVar.is<JsonArray>()) {
        for (JsonVariant iipVar : initsVar.as<JsonArray>()) {
            JsonObject iip = iipVar.as<JsonObject>();
            JsonObject tgt = iip["target"].as<JsonObject>();
            if (tgt.isNull() || !tgt["id"].is<const char *>() || !tgt["port"].is<const char *>()) {
                GRAPH_FAIL(ErrorCode::ERR_PARSE, "IIP missing target");
            }
            const int tgtIdx = nodeNames.find(tgt["id"].as<const char *>());
            if (tgtIdx < 0) {
                GRAPH_FAIL(ErrorCode::ERR_NOT_FOUND, "IIP target node unknown");
            }
            const MicroFlo::NodeId tgtNode = nodeNames.ids[tgtIdx];
            const MicroFlo::PortId port = network_.inPortIndex(tgtNode, tgt["port"].as<const char *>());
            if (port < 0) {
                GRAPH_FAIL(ErrorCode::ERR_NOT_FOUND, "IIP target port unknown");
            }
            // NoFlo semantics: an IIP into a trigger inport fires the
            // component with that packet at network start; the canonical
            // dialect keeps upstream's latch-only restriction.
            if (!nofloDialect && !network_.isLatchInport(tgtNode, port)) {
                GRAPH_FAIL(ErrorCode::ERR_BAD_INPUT, "IIP target must be a latch inport");
            }
            if (iip["data"].isUnbound()) {
                GRAPH_FAIL(ErrorCode::ERR_PARSE, "IIP missing data");
            }
            if (iip["data"].is<const char *>() && strlen(iip["data"].as<const char *>()) > MICROFLO_MAX_STR_BYTES) {
                GRAPH_FAIL(ErrorCode::ERR_LIMIT, "IIP string too long");
            }
            Packet pkt;
            if (!jsonToPacket(iip["data"], pkt)) {
                GRAPH_FAIL(ErrorCode::ERR_BAD_INPUT, "IIP payload outside the value model");
            }
            const MicroFlo::Error err = network_.sendMessageTo(tgtNode, port, pkt);
            if (err != MicroFlo::ErrorOk) {
                GRAPH_FAIL(ErrorCode::ERR_LIMIT, "message queue full");
            }
        }
    }

    // --- exported ports ------------------------------------------------------
    // Canonical: { inports: { name: { process, port } } }. NoFlo dialect:
    // arrays of { name, process, port }. Both register identically.
    for (const char *direction : { "inports", "outports" }) {
        JsonVariant exportsVar = doc[direction];
        if (exportsVar.isNull()) {
            continue;
        }
        const bool isOutport = (strcmp(direction, "outports") == 0);
        if (exportsVar.is<JsonArray>()) {
            if (!nofloDialect) {
                GRAPH_FAIL(ErrorCode::ERR_PARSE, "exports must be a map");
            }
            for (JsonVariant expVar : exportsVar.as<JsonArray>()) {
                JsonObject portDef = expVar.as<JsonObject>();
                if (!portDef["name"].is<const char *>() || !portDef["process"].is<const char *>() || !portDef["port"].is<const char *>()) {
                    GRAPH_FAIL(ErrorCode::ERR_PARSE, "export missing name, process or port");
                }
                const int nodeIdx = nodeNames.find(portDef["process"].as<const char *>());
                if (nodeIdx < 0) {
                    GRAPH_FAIL(ErrorCode::ERR_NOT_FOUND, "export process unknown");
                }
                const MicroFlo::NodeId node = nodeNames.ids[nodeIdx];
                const MicroFlo::PortId port = isOutport
                    ? network_.outPortIndex(node, portDef["port"].as<const char *>())
                    : network_.inPortIndex(node, portDef["port"].as<const char *>());
                if (port < 0) {
                    GRAPH_FAIL(ErrorCode::ERR_NOT_FOUND, "export port unknown");
                }
                if (network_.addExport(portDef["name"].as<const char *>(), node, port, isOutport) != MicroFlo::ErrorOk) {
                    GRAPH_FAIL(ErrorCode::ERR_LIMIT, "export limit exceeded or duplicate name");
                }
            }
            continue;
        }
        if (!exportsVar.is<JsonObject>()) {
            GRAPH_FAIL(ErrorCode::ERR_PARSE, "exports must be a map");
        }
        for (JsonPair kv : exportsVar.as<JsonObject>()) {
            const char *exportName = kv.key().c_str();
            JsonObject portDef = kv.value();
            if (!portDef["process"].is<const char *>() || !portDef["port"].is<const char *>()) {
                GRAPH_FAIL(ErrorCode::ERR_PARSE, "export missing process or port");
            }
            const int nodeIdx = nodeNames.find(portDef["process"].as<const char *>());
            if (nodeIdx < 0) {
                GRAPH_FAIL(ErrorCode::ERR_NOT_FOUND, "export process unknown");
            }
            const MicroFlo::NodeId node = nodeNames.ids[nodeIdx];
            const MicroFlo::PortId port = isOutport
                ? network_.outPortIndex(node, portDef["port"].as<const char *>())
                : network_.inPortIndex(node, portDef["port"].as<const char *>());
            if (port < 0) {
                GRAPH_FAIL(ErrorCode::ERR_NOT_FOUND, "export port unknown");
            }
            if (network_.addExport(exportName, node, port, isOutport) != MicroFlo::ErrorOk) {
                GRAPH_FAIL(ErrorCode::ERR_LIMIT, "export limit exceeded or duplicate name");
            }
        }
    }

    return MicroFlo::ErrorOk;
}
