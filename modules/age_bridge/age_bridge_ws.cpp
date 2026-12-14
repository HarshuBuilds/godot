// AGENTIC_ENGINE_MOD
#include "age_bridge_ws.h"

#include "core/config/engine.h"
#include "core/input/input.h"
#include "core/input/input_event.h"
#include "core/io/json.h"
#include "core/io/resource_loader.h"
#include "core/io/resource_saver.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/object/ref_counted.h"
#include "core/os/os.h"
#include "core/variant/variant_utility.h"
#include "modules/gdscript/gdscript.h"
#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"
#include "scene/resources/packed_scene.h"
#include "servers/rendering/rendering_server.h"

#ifdef TOOLS_ENABLED
#include "editor/editor_node.h"
#endif

#include <string.h>

// ── SHA-1 (public-domain style, RFC 3174) ─────────────────────────────────

namespace age_sha1 {
struct Ctx {
	uint32_t state[5];
	uint64_t count;
	uint8_t buffer[64];
};

static uint32_t rol(uint32_t v, int b) { return (v << b) | (v >> (32 - b)); }

static void transform(Ctx *c, const uint8_t *data) {
	uint32_t a, b, cc, d, e, f, k, tmp;
	uint32_t w[80];
	for (int i = 0; i < 16; i++) {
		w[i] = ((uint32_t)data[i * 4] << 24) | ((uint32_t)data[i * 4 + 1] << 16) |
				((uint32_t)data[i * 4 + 2] << 8) | ((uint32_t)data[i * 4 + 3]);
	}
	for (int i = 16; i < 80; i++) {
		w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
	}
	a = c->state[0]; b = c->state[1]; cc = c->state[2]; d = c->state[3]; e = c->state[4];
	for (int i = 0; i < 80; i++) {
		if (i < 20) { f = (b & cc) | ((~b) & d); k = 0x5A827999; }
		else if (i < 40) { f = b ^ cc ^ d; k = 0x6ED9EBA1; }
		else if (i < 60) { f = (b & cc) | (b & d) | (cc & d); k = 0x8F1BBCDC; }
		else { f = b ^ cc ^ d; k = 0xCA62C1D6; }
		tmp = rol(a, 5) + f + e + k + w[i];
		e = d; d = cc; cc = rol(b, 30); b = a; a = tmp;
	}
	c->state[0] += a; c->state[1] += b; c->state[2] += cc; c->state[3] += d; c->state[4] += e;
}

static void init(Ctx *c) {
	c->count = 0;
	c->state[0] = 0x67452301; c->state[1] = 0xEFCDAB89;
	c->state[2] = 0x98BADCFE; c->state[3] = 0x10325476; c->state[4] = 0xC3D2E1F0;
}

static void update(Ctx *c, const uint8_t *data, size_t len) {
	size_t i = 0;
	while (i < len) {
		size_t space = 64 - (c->count % 64);
		size_t take = (len - i < space) ? len - i : space;
		memcpy(c->buffer + (c->count % 64), data + i, take);
		c->count += take;
		i += take;
		if (c->count % 64 == 0) transform(c, c->buffer);
	}
}

static void final(Ctx *c, uint8_t *digest) {
	uint64_t bits = c->count * 8;
	uint8_t pad = 0x80;
	update(c, &pad, 1);
	pad = 0x00;
	while (c->count % 64 != 56) update(c, &pad, 1);
	uint8_t len_bytes[8];
	for (int i = 0; i < 8; i++) len_bytes[i] = (bits >> (56 - i * 8)) & 0xFF;
	update(c, len_bytes, 8);
	for (int i = 0; i < 5; i++) {
		digest[i * 4] = (c->state[i] >> 24) & 0xFF;
		digest[i * 4 + 1] = (c->state[i] >> 16) & 0xFF;
		digest[i * 4 + 2] = (c->state[i] >> 8) & 0xFF;
		digest[i * 4 + 3] = c->state[i] & 0xFF;
	}
}
} // namespace age_sha1

static void age_sha1_digest(const uint8_t *data, size_t len, uint8_t *digest) {
	age_sha1::Ctx ctx;
	age_sha1::init(&ctx);
	age_sha1::update(&ctx, data, len);
	age_sha1::final(&ctx, digest);
}

// ── Base64 ─────────────────────────────────────────────────────────────────

static const char *B64_CHARS = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static String age_base64_encode(const uint8_t *data, size_t len) {
	String out;
	size_t i = 0;
	while (i < len) {
		uint8_t b0 = data[i++];
		uint8_t b1 = (i < len) ? data[i++] : 0;
		uint8_t b2 = (i < len) ? data[i++] : 0;
		uint32_t triple = (b0 << 16) | (b1 << 8) | b2;
		out += B64_CHARS[(triple >> 18) & 0x3F];
		out += B64_CHARS[(triple >> 12) & 0x3F];
		out += (i - 1 < len) ? B64_CHARS[(triple >> 6) & 0x3F] : '=';
		out += (i < len) ? B64_CHARS[triple & 0x3F] : '=';
	}
	return out;
}

// ── AGEBridgeServer ────────────────────────────────────────────────────────

AGEBridgeServer *AGEBridgeServer::singleton = nullptr;

// Outlives the server on purpose: deferred on_frame() callables targeting the
// pump can still sit in the main CallQueue when the module uninitializes at
// SCENE level, while Main::cleanup runs its FINAL flush only afterwards.
// Freed by shutdown_pump() at CORE level, after that flush destroyed the
// queue and before ObjectDB::cleanup counts leaks.
static AGEBridgePump *_age_pump = nullptr;

AGEBridgeServer::AGEBridgeServer() {}

AGEBridgeServer::~AGEBridgeServer() {
	// stop() is the only teardown path and it owns the delete; calling it from
	// here would recurse (delete → ~AGEBridgeServer → stop → delete → …).
}

void AGEBridgeServer::start(int p_port) {
	if (singleton) return;
	singleton = new AGEBridgeServer();

	String port_str = OS::get_singleton()->get_environment("AGE_BRIDGE_PORT");
	int port = p_port;
	if (!port_str.is_empty()) {
		port = port_str.to_int();
	}

	singleton->server.instantiate();
	Error err = singleton->server->listen(port);
	if (err != OK) {
		ERR_PRINT(vformat("AGEBridge: failed to listen on port %d", port));
		delete singleton;
		singleton = nullptr;
		return;
	}

	singleton->running = true;
	singleton->thread.start(&AGEBridgeServer::_thread_main, singleton);

	// The pump node is driven via deferred calls from the server thread
	// (see _thread_loop); it does not need to be in the scene tree.
	if (!_age_pump) {
		_age_pump = memnew(AGEBridgePump);
	}
}

void AGEBridgeServer::stop() {
	if (!singleton) return;
	// Clear the singleton first so a re-entrant stop() (from any path) is a
	// no-op instead of tearing the same object down twice.
	AGEBridgeServer *self = singleton;
	singleton = nullptr;
	self->running = false;
	if (self->server.is_valid()) self->server->stop();
	self->thread.wait_to_finish();
	delete self;
}

void AGEBridgeServer::shutdown_pump() {
	if (_age_pump) {
		memdelete(_age_pump);
		_age_pump = nullptr;
	}
}

void AGEBridgeServer::_thread_main(void *p_user) {
	AGEBridgeServer *self = static_cast<AGEBridgeServer *>(p_user);
	self->_thread_loop();
}

void AGEBridgeServer::_thread_loop() {
	while (running) {
		_accept_connections();
		{
			MutexLock lock(mutex);
			for (int i = connections.size() - 1; i >= 0; i--) {
				_process_connection(connections[i]);
			}
		}
		if (_age_pump) {
			// Wake the main-thread pump. frame_pre_draw never fires in headless
			// builds, so the deferred call (flushed every main-loop iteration)
			// is what keeps requests/responses flowing in all modes.
			callable_mp(_age_pump, &AGEBridgePump::on_frame).call_deferred();
		}
		OS::get_singleton()->delay_usec(10000);
	}
}

void AGEBridgeServer::_accept_connections() {
	if (!server->is_connection_available()) return;
	Ref<StreamPeerTCP> peer = server->take_connection();
	if (peer.is_null()) return;

	AGEConnection *conn = memnew(AGEConnection);
	conn->id = next_conn_id++;
	conn->peer = peer;
	conn->last_activity_ms = OS::get_singleton()->get_ticks_msec();

	MutexLock lock(mutex);
	connections.push_back(conn);
}

void AGEBridgeServer::_process_connection(AGEConnection *p_conn) {
	if (p_conn->peer->get_status() != StreamPeerTCP::STATUS_CONNECTED) {
		_remove_connection(p_conn);
		return;
	}
	p_conn->peer->poll();
	int avail = p_conn->peer->get_available_bytes();
	if (avail <= 0) return;

	uint8_t buf[4096];
	int to_read = (avail > 4096) ? 4096 : avail;
	int received = 0;
	// get_partial_data: reads what is available; get_data would return
	// ERR_BUSY on a partial read and the bytes would be lost.
	Error rerr = p_conn->peer->get_partial_data(buf, to_read, received);
	if (rerr != OK || received <= 0) return;
	p_conn->last_activity_ms = OS::get_singleton()->get_ticks_msec();

	for (int i = 0; i < received; i++) {
		p_conn->recv_buffer.push_back(buf[i]);
	}

	if (!p_conn->handshake_done) {
		// Look for \r\n\r\n
		bool found = false;
		for (int i = 0; i + 3 < (int)p_conn->recv_buffer.size(); i++) {
			if (p_conn->recv_buffer[i] == '\r' && p_conn->recv_buffer[i + 1] == '\n' &&
					p_conn->recv_buffer[i + 2] == '\r' && p_conn->recv_buffer[i + 3] == '\n') {
				found = true;
				break;
			}
		}
		if (!found) return;

		String req;
		for (int i = 0; i < (int)p_conn->recv_buffer.size(); i++) {
			if (p_conn->recv_buffer[i] == '\r' && i + 3 < (int)p_conn->recv_buffer.size() &&
					p_conn->recv_buffer[i + 1] == '\n' && p_conn->recv_buffer[i + 2] == '\r' && p_conn->recv_buffer[i + 3] == '\n') {
				break;
			}
			req += (char)p_conn->recv_buffer[i];
		}

		// Parse Sec-WebSocket-Key
		String key;
		int pos = 0;
		while (pos < req.length()) {
			int eol = req.find("\n", pos);
			if (eol < 0) eol = req.length();
			String line = req.substr(pos, eol - pos);
			line = line.strip_edges();
			if (line.begins_with("Sec-WebSocket-Key:") || line.begins_with("sec-websocket-key:")) {
				key = line.substr(line.find(":") + 1, -1).strip_edges();
				break;
			}
			pos = eol + 1;
		}

		if (key.is_empty()) {
			_remove_connection(p_conn);
			return;
		}

		String guid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
		String accept_input = key + guid;
		uint8_t digest[20];
		age_sha1_digest((const uint8_t *)accept_input.utf8().get_data(), accept_input.utf8().length(), digest);
		String accept = age_base64_encode(digest, 20);

		String response = "HTTP/1.1 101 Switching Protocols\r\n";
		response += "Upgrade: websocket\r\n";
		response += "Connection: Upgrade\r\n";
		response += "Sec-WebSocket-Accept: " + accept + "\r\n\r\n";

		CharString resp_utf8 = response.utf8();
		int total = resp_utf8.length();
		int sent_total = 0;
		while (sent_total < total) {
			int sent = 0;
			Error serr = p_conn->peer->put_partial_data(
					(const uint8_t *)resp_utf8.get_data() + sent_total,
					total - sent_total, sent);
			if (serr != OK || sent <= 0) {
				return;
			}
			sent_total += sent;
		}
		p_conn->handshake_done = true;

		// Clear buffer
		p_conn->recv_buffer.clear();
		return;
	}

	// WS frame parsing
	while (true) {
		if (p_conn->recv_buffer.size() < 2) break;
		uint8_t b0 = p_conn->recv_buffer[0];
		uint8_t b1 = p_conn->recv_buffer[1];
		bool masked = (b1 & 0x80) != 0;
		uint8_t opcode = b0 & 0x0F;
		uint64_t payload_len = b1 & 0x7F;
		int offset = 2;

		if (payload_len == 126) {
			if (p_conn->recv_buffer.size() < 4) break;
			payload_len = ((uint64_t)p_conn->recv_buffer[2] << 8) | p_conn->recv_buffer[3];
			offset = 4;
		} else if (payload_len == 127) {
			if (p_conn->recv_buffer.size() < 10) break;
			payload_len = 0;
			for (int i = 0; i < 8; i++) {
				payload_len = (payload_len << 8) | p_conn->recv_buffer[2 + i];
			}
			offset = 10;
		}

		int mask_offset = offset;
		if (masked) offset += 4;

		if (p_conn->recv_buffer.size() < offset + (int)payload_len) break;

		if (opcode == 0x8) { // close
			p_conn->ws_closed = true;
			break;
		}

		if (opcode == 0x9) { // ping → pong
			uint8_t pong[2] = { 0x8A, 0x00 };
			p_conn->peer->put_data(pong, 2);
		}

		if (opcode == 0x1) { // text
			String text;
			for (uint64_t i = 0; i < payload_len; i++) {
				uint8_t byte = p_conn->recv_buffer[offset + i];
				if (masked) {
					byte ^= p_conn->recv_buffer[mask_offset + (i % 4)];
				}
				text += (char)byte;
			}
			_process_ws_frame(p_conn, text);
		}

		// Remove consumed bytes
		int consumed = offset + (int)payload_len;
		for (int i = 0; i < consumed; i++) {
			p_conn->recv_buffer.remove_at(0);
		}
	}

	if (p_conn->ws_closed) {
		_remove_connection(p_conn);
	}
}

void AGEBridgeServer::_process_ws_frame(AGEConnection *p_conn, const String &p_text) {
	JSON json;
	Error err = json.parse(p_text);
	if (err != OK) return;
	Variant msg = json.get_data();
	if (msg.get_type() != Variant::DICTIONARY) return;
	Dictionary dict = msg;

	if (!p_conn->authed) {
		// Expect {"type":"auth","token":"..."}
		Variant type_v = dict.get("type", Variant());
		if (type_v.get_type() != Variant::STRING || (String)type_v != "auth") {
			_remove_connection(p_conn);
			return;
		}
		String expected_token = OS::get_singleton()->get_environment("AGE_BRIDGE_TOKEN");
		if (!expected_token.is_empty()) {
			Variant token_v = dict.get("token", Variant());
			if (token_v.get_type() != Variant::STRING || (String)token_v != expected_token) {
				_remove_connection(p_conn);
				return;
			}
		}
		p_conn->authed = true;
		_send_ws_text(p_conn, "{\"type\":\"auth_ok\"}");
		return;
	}

	// JSON-RPC request
	Variant id_v = dict.get("id", Variant());
	// NOTE: JSON.parse returns every number as Variant::FLOAT, so INT alone
	// would silently drop every request.
	if (id_v.get_type() == Variant::INT || id_v.get_type() == Variant::FLOAT) {
		Variant method_v = dict.get("method", Variant());
		if (method_v.get_type() != Variant::STRING) return;
		Variant params_v = dict.get("params", Variant());

		AGEPendingRequest req;
		req.conn_id = p_conn->id;
		req.rpc_id = (int)(double)id_v;
		req.method = (String)method_v;
		req.params = params_v;

		MutexLock lock(mutex);
		in_requests.push_back(req);
	}
}

void AGEBridgeServer::_send_ws_text(AGEConnection *p_conn, const String &p_text) {
	if (!p_conn->peer.is_valid()) return;
	// Keep the CharString alive across the put_data call.
	CharString utf8 = p_text.utf8();
	const size_t len = (size_t)utf8.length();

	// RFC 6455 text frame: FIN=1, opcode=0x1, no RSV bits, server must NOT mask.
	Vector<uint8_t> frame;
	frame.push_back(0x81);
	if (len < 126) {
		frame.push_back((uint8_t)len);
	} else if (len <= 0xFFFF) {
		frame.push_back(126);
		frame.push_back((uint8_t)((len >> 8) & 0xFF));
		frame.push_back((uint8_t)(len & 0xFF));
	} else {
		frame.push_back(127);
		for (int shift = 56; shift >= 0; shift -= 8) {
			frame.push_back((uint8_t)(((uint64_t)len >> shift) & 0xFF));
		}
	}
	for (size_t i = 0; i < len; i++) {
		frame.push_back((uint8_t)utf8[i]);
	}
	p_conn->peer->put_data(frame.ptr(), frame.size());
}

void AGEBridgeServer::_remove_connection(AGEConnection *p_conn) {
	MutexLock lock(mutex);
	for (int i = 0; i < connections.size(); i++) {
		if (connections[i] == p_conn) {
			connections.remove_at(i);
			break;
		}
	}
	memdelete(p_conn);
}

void AGEBridgeServer::_queue_event(const String &p_json) {
	MutexLock lock(mutex);
	out_messages.push_back(p_json);
}

void AGEBridgeServer::flush() {
	if (!running) return;

	// Connect tree signals lazily
	if (!tree_signals_connected) {
		_connect_tree_signals();
	}

	// Drain requests
	Vector<AGEPendingRequest> requests;
	{
		MutexLock lock(mutex);
		requests = in_requests;
		in_requests.clear();
	}

	for (int i = 0; i < requests.size(); i++) {
		AGEPendingRequest req = requests[i];
		Variant result = _execute_rpc(req.method, req.params);

		Dictionary resp;
		resp["jsonrpc"] = "2.0";
		resp["id"] = req.rpc_id;

		if (result.get_type() == Variant::DICTIONARY) {
			Dictionary d = result;
			if (d.has("error")) {
				resp["error"] = d["error"];
			} else {
				resp["result"] = d;
			}
		} else {
			resp["result"] = result;
		}

		JSON json;
		String text = json.stringify(resp);
		_queue_event(text);
	}

	// Emit Viewport.Frame every 500ms
	uint64_t now = OS::get_singleton()->get_ticks_msec();
	if (now - last_frame_event_ms >= 500) {
		last_frame_event_ms = now;
		Dictionary params;
		params["fps"] = Engine::get_singleton()->get_frames_per_second();
		params["frame"] = (int)Engine::get_singleton()->get_process_frames();
		Dictionary evt;
		evt["method"] = "Viewport.Frame";
		evt["params"] = params;
		JSON json;
		_queue_event(json.stringify(evt));
	}

	// Drain out_messages → send
	Vector<String> to_send;
	{
		MutexLock lock(mutex);
		to_send = out_messages;
		out_messages.clear();
	}

	if (to_send.size() > 0) {
		MutexLock lock(mutex);
		for (int i = 0; i < connections.size(); i++) {
			for (int j = 0; j < to_send.size(); j++) {
				_send_ws_text(connections[i], to_send[j]);
			}
		}
	}
}

void AGEBridgeServer::_connect_tree_signals() {
	SceneTree *st = SceneTree::get_singleton();
	if (!st) return;

	st->connect("node_added", callable_mp(_age_pump, &AGEBridgePump::on_node_added));
	st->connect("node_removed", callable_mp(_age_pump, &AGEBridgePump::on_node_removed));
	st->connect("node_renamed", callable_mp(_age_pump, &AGEBridgePump::on_node_renamed));

#ifdef TOOLS_ENABLED
	// Game runs on the editor binary have TOOLS_ENABLED but no EditorNode;
	// dereferencing its singleton here segfaulted every non-editor launch.
	if (EditorNode::get_singleton()) {
		EditorSelection *es = EditorNode::get_singleton() ? EditorNode::get_singleton()->get_editor_selection() : nullptr;
		if (es) {
			es->connect("selection_changed", callable_mp(_age_pump, &AGEBridgePump::on_selection_changed));
		}
	}
#endif

	tree_signals_connected = true;
}

// ── RPC handlers ───────────────────────────────────────────────────────────

Variant AGEBridgeServer::_execute_rpc(const String &p_method, const Variant &p_params) {
	Dictionary params;
	if (p_params.get_type() == Variant::DICTIONARY) {
		params = p_params;
	}

	if (p_method == "System.Eval") {
		// Run arbitrary GDScript inside the engine (main thread, via the
		// deferred pump). The script must define `func _age_eval(): ... return`.
		// Anything returned is stringified and sent back; the same channel
		// implements the full Godot tool catalog via GDScript recipes.
		String code = params.get("code", "");
		if (code.is_empty()) {
			Dictionary err;
			err["ok"] = false;
			err["error"] = "missing 'code'";
			return err;
		}

		Ref<GDScript> gd;
		gd.instantiate();
		gd->set_source_code(code);
		Error gerr = gd->reload(true);
		if (gerr != OK) {
			Dictionary err;
			err["ok"] = false;
			err["error"] = String("GDScript compile failed (code ") + String::num_int64((int64_t)gerr) + ")";
			return err;
		}

		// 4.7 has no Script::new_(); instantiate the script's declared base
		// type and attach the script to it. RefCounted hosts free with their
		// last Ref; everything else is deleted manually below.
		StringName base_type = gd->get_instance_base_type();
		Object *host = ClassDB::instantiate(base_type);
		if (host == nullptr) {
			Dictionary err;
			err["ok"] = false;
			err["error"] = String("eval script base type is not instantiable: ") + String(base_type);
			return err;
		}
		Ref<RefCounted> rc_keep;
		RefCounted *rc = Object::cast_to<RefCounted>(host);
		if (rc) {
			rc_keep = Ref<RefCounted>(rc);
		}
		if (gd->instance_create(host) == nullptr) {
			if (!rc) {
				memdelete(host);
			}
			Dictionary err;
			err["ok"] = false;
			err["error"] = "could not attach eval script to instance";
			return err;
		}

		Callable::CallError ce;
		Variant ret = host->callp(StringName("_age_eval"), nullptr, 0, ce);
		if (ce.error != Callable::CallError::CALL_OK) {
			if (!rc) {
				memdelete(host);
			}
			Dictionary err;
			err["ok"] = false;
			err["error"] = String("_age_eval missing or invalid (CallError ") + String::num_int64((int64_t)ce.error) + "). Define: func _age_eval(): ... return";
			return err;
		}
		if (!rc) {
			memdelete(host);
		}

		Dictionary result;
		result["ok"] = true;
		result["result"] = ret;
		result["result_str"] = String(ret);
		return result;
	}

	if (p_method == "Scene.DumpTree") {
		Dictionary result;
		SceneTree *st = SceneTree::get_singleton();
		if (!st) return Dictionary();

		Node *root = nullptr;
		String scene_path;
#ifdef TOOLS_ENABLED
		// Game runs on the editor binary have TOOLS_ENABLED but no EditorNode;
		// every editor access must null-check the singleton (see _is_node_relevant).
		if (EditorNode::get_singleton()) {
			root = EditorNode::get_singleton()->get_editor_data().get_edited_scene_root();
		}
		if (root) {
			scene_path = root->get_scene_file_path();
		}
#endif
		if (!root) root = st->get_root();

		if (root) {
			int count = 0;
			Dictionary tree;
			_dump_tree_recursive(root, tree, 0, count);
			result["root"] = tree;
		}
		result["scene_path"] = scene_path;
		return result;
	}

	if (p_method == "Scene.Open") {
#ifdef TOOLS_ENABLED
		String path = params.get("path", "");
		if (path.is_empty()) return Dictionary();
		Ref<PackedScene> ps = Ref<PackedScene>(Object::cast_to<PackedScene>(ResourceLoader::load(path).ptr()));
		if (ps.is_null()) return Dictionary();
		Node *inst = ps->instantiate();
		if (!inst) return Dictionary();
		if (!EditorNode::get_singleton()) return Dictionary();
		EditorData &ed = EditorNode::get_singleton()->get_editor_data();
		ed.set_edited_scene_root(inst);
		Dictionary result;
		result["ok"] = true;
		return result;
#else
		return Dictionary();
#endif
	}

	if (p_method == "Scene.Save") {
#ifdef TOOLS_ENABLED
		if (!EditorNode::get_singleton()) return Dictionary();
		EditorData &ed = EditorNode::get_singleton()->get_editor_data();
		Node *root = ed.get_edited_scene_root();
		if (!root) return Dictionary();
		String path = params.get("path", "");
		if (path.is_empty()) path = root->get_scene_file_path();
		Ref<PackedScene> ps;
		ps.instantiate();
		if (ps->pack(root) != OK) return Dictionary();
		Error err = ResourceSaver::save(ps, path);
		Dictionary result;
		result["ok"] = (err == OK);
		return result;
#else
		return Dictionary();
#endif
	}

	if (p_method == "Node.AddChild") {
		String parent_path = params.get("parent", "");
		String type = params.get("type", "");
		String name = params.get("name", "");
		if (parent_path.is_empty() || type.is_empty()) return Dictionary();

		SceneTree *st = SceneTree::get_singleton();
		if (!st) return Dictionary();
		Node *parent = st->get_root()->get_node_or_null(NodePath(parent_path));
		if (!parent) return Dictionary();
		if (!ClassDB::can_instantiate(type)) return Dictionary();

		Object *obj = ClassDB::instantiate(type);
		Node *child = Object::cast_to<Node>(obj);
		if (!child) {
			memdelete(obj);
			return Dictionary();
		}
		parent->add_child(child);
		child->set_name(name);
		Node *owner = st->get_edited_scene_root() ? st->get_edited_scene_root() : (parent->get_owner() ? parent->get_owner() : parent);
		if (owner && owner != child) {
			child->set_owner(owner);
		}

		Dictionary result;
		result["path"] = String(child->get_path());
		return result;
	}

	if (p_method == "Node.Remove") {
		String path = params.get("path", "");
		if (path.is_empty()) return Dictionary();
		SceneTree *st = SceneTree::get_singleton();
		if (!st) return Dictionary();
		Node *node = st->get_root()->get_node_or_null(NodePath(path));
		if (!node) return Dictionary();
		node->queue_free();
		Dictionary result;
		result["ok"] = true;
		return result;
	}

	if (p_method == "Node.SetProperty") {
		String path = params.get("path", "");
		String property = params.get("property", "");
		Variant raw_value = params.get("value", Variant());
		Variant value = raw_value;
		if (raw_value.get_type() == Variant::DICTIONARY) {
			Dictionary d = raw_value;
			if (d.has("__t")) {
				String t = d["__t"];
				if (t == "Vector2") {
					value = Vector2(d.get("x", 0.0), d.get("y", 0.0));
				} else if (t == "Vector3") {
					value = Vector3(d.get("x", 0.0), d.get("y", 0.0), d.get("z", 0.0));
				} else if (t == "Vector4") {
					value = Vector4(d.get("x", 0.0), d.get("y", 0.0), d.get("z", 0.0), d.get("w", 0.0));
				} else if (t == "Color") {
					value = Color(d.get("r", 0.0), d.get("g", 0.0), d.get("b", 0.0), d.get("a", 1.0));
				} else if (t == "Rect2") {
					value = Rect2(d.get("x", 0.0), d.get("y", 0.0), d.get("w", 0.0), d.get("h", 0.0));
				} else if (t == "Quaternion") {
					value = Quaternion(d.get("x", 0.0), d.get("y", 0.0), d.get("z", 0.0), d.get("w", 1.0));
				}
			}
		}
		if (path.is_empty() || property.is_empty()) return Dictionary();
		SceneTree *st = SceneTree::get_singleton();
		if (!st) return Dictionary();
		Node *node = st->get_root()->get_node_or_null(NodePath(path));
		if (!node) return Dictionary();
		node->set(StringName(property), value);

		Dictionary evt_params;
		evt_params["path"] = String(node->get_path());
		evt_params["property"] = property;
		evt_params["value"] = value;
		Dictionary evt;
		evt["method"] = "Node.PropertyChanged";
		evt["params"] = evt_params;
		JSON json;
		_queue_event(json.stringify(evt));

		Dictionary result;
		result["ok"] = true;
		return result;
	}

	if (p_method == "Node.GetProperty") {
		String path = params.get("path", "");
		String property = params.get("property", "");
		if (path.is_empty() || property.is_empty()) return Dictionary();
		SceneTree *st = SceneTree::get_singleton();
		if (!st) return Dictionary();
		Node *node = st->get_root()->get_node_or_null(NodePath(path));
		if (!node) return Dictionary();
		Dictionary result;
		result["value"] = node->get(StringName(property));
		return result;
	}

	if (p_method == "Node.CallMethod") {
		String path = params.get("path", "");
		String method = params.get("method", "");
		Array args = params.get("args", Array());
		if (path.is_empty() || method.is_empty()) return Dictionary();
		SceneTree *st = SceneTree::get_singleton();
		if (!st) return Dictionary();
		Node *node = st->get_root()->get_node_or_null(NodePath(path));
		if (!node) return Dictionary();

		Vector<Variant> vargs;
		for (int i = 0; i < args.size(); i++) {
			vargs.push_back(args[i]);
		}
		Vector<const Variant *> argptrs;
		for (int i = 0; i < vargs.size(); i++) {
			argptrs.push_back(&vargs.write[i]);
		}
		Callable::CallError cerr;
		Variant ret = node->callp(StringName(method), argptrs.ptrw(), argptrs.size(), cerr);
		Dictionary result;
		result["result"] = ret;
		return result;
	}

	if (p_method == "Editor.GetContext") {
#ifdef TOOLS_ENABLED
		EditorSelection *es = EditorNode::get_singleton() ? EditorNode::get_singleton()->get_editor_selection() : nullptr;
		Dictionary result;
		result["is_editor"] = true;
		result["fps"] = Engine::get_singleton()->get_frames_per_second();
		result["frame"] = (int)Engine::get_singleton()->get_process_frames();
		result["version"] = "4.7.2-agentic";
		Array selection;
		if (es) {
			TypedArray<Node> nodes = es->get_selected_nodes();
			for (int i = 0; i < nodes.size(); i++) {
				Node *n = Object::cast_to<Node>(nodes[i]);
				if (n) selection.push_back(String(n->get_path()));
			}
		}
		result["selection"] = selection;
		return result;
#else
		return Dictionary();
#endif
	}

	if (p_method == "Editor.GetSelection") {
#ifdef TOOLS_ENABLED
		EditorSelection *es = EditorNode::get_singleton() ? EditorNode::get_singleton()->get_editor_selection() : nullptr;
		Array selection;
		if (es) {
			TypedArray<Node> nodes = es->get_selected_nodes();
			for (int i = 0; i < nodes.size(); i++) {
				Node *n = Object::cast_to<Node>(nodes[i]);
				if (n) selection.push_back(String(n->get_path()));
			}
		}
		Dictionary result;
		result["paths"] = selection;
		return result;
#else
		return Dictionary();
#endif
	}

	if (p_method == "Input.Inject") {
		Array events = params.get("events", Array());
		Input *input = Input::get_singleton();
		for (int i = 0; i < events.size(); i++) {
			Dictionary ev = events[i];
			String kind = ev.get("kind", "");
			if (kind == "mouse_button") {
				Ref<InputEventMouseButton> e = memnew(InputEventMouseButton);
				e->set_position(Vector2((float)(double)ev.get("x", 0), (float)(double)ev.get("y", 0)));
				e->set_button_index((MouseButton)(int)ev.get("button", 1));
				e->set_pressed((bool)ev.get("pressed", true));
				input->parse_input_event(e);
			} else if (kind == "mouse_motion") {
				Ref<InputEventMouseMotion> e = memnew(InputEventMouseMotion);
				e->set_position(Vector2((float)(double)ev.get("x", 0), (float)(double)ev.get("y", 0)));
				input->parse_input_event(e);
			} else if (kind == "key") {
				Ref<InputEventKey> e = memnew(InputEventKey);
				e->set_keycode((Key)(int)ev.get("keycode", 0));
				e->set_pressed((bool)ev.get("pressed", true));
				input->parse_input_event(e);
			}
		}
		Dictionary result;
		result["ok"] = true;
		return result;
	}

	if (p_method == "Engine.Shutdown") {
		SceneTree::get_singleton()->quit(EXIT_SUCCESS);
		Dictionary result;
		result["ok"] = true;
		return result;
	}

	if (p_method == "Engine.Info") {
		Dictionary result;
		result["name"] = "Agentic Game Engine";
		result["version"] = "4.7.2-agentic";
		result["is_agentic_build"] = true;
		result["bridge_version"] = "0.1.0-agentic";
		result["bridge_port"] = 9743;
		return result;
	}

	// Unknown method
	Dictionary err;
	err["code"] = -32601;
	err["message"] = "Unknown method: " + p_method;
	Dictionary result;
	result["error"] = err;
	return result;
}

void AGEBridgeServer::_dump_tree_recursive(Node *p_node, Dictionary &r_dict, int p_depth, int &r_count) {
	if (!p_node || p_depth > 150 || r_count > 20000) return;
	r_count++;

	r_dict["path"] = String(p_node->get_path());
	r_dict["name"] = p_node->get_name();
	r_dict["class"] = p_node->get_class();

	Array children;
	for (int i = 0; i < p_node->get_child_count(); i++) {
		Node *child = p_node->get_child(i);
		if (!child) continue;
		Dictionary child_dict;
		_dump_tree_recursive(child, child_dict, p_depth + 1, r_count);
		children.push_back(child_dict);
	}
	r_dict["children"] = children;
}

bool AGEBridgeServer::_is_node_relevant(Node *p_node) {
	if (!p_node) return false;
#ifdef TOOLS_ENABLED
	// Game runs on the editor binary have TOOLS_ENABLED but no EditorNode —
	// the singleton is null and dereferencing it segfaults (all tree-event
	// handlers go through here during SceneTree::finalize).
	if (!EditorNode::get_singleton()) return true;
	EditorData &ed = EditorNode::get_singleton()->get_editor_data();
	Node *root = ed.get_edited_scene_root();
	if (!root) return true;
	// Check if p_node is root or a descendant
	Node *cur = p_node;
	while (cur) {
		if (cur == root) return true;
		cur = cur->get_parent();
	}
	return false;
#else
	return true;
#endif
}

void AGEBridgeServer::_emit_scene_event(const String &p_method, const Dictionary &p_params) {
	Dictionary evt;
	evt["method"] = p_method;
	evt["params"] = p_params;
	JSON json;
	_queue_event(json.stringify(evt));
}

// ── AGEBridgePump ──────────────────────────────────────────────────────────

void AGEBridgePump::_bind_methods() {}

void AGEBridgePump::on_frame() {
	if (AGEBridgeServer::singleton) {
		AGEBridgeServer::singleton->flush();
	}
}

void AGEBridgePump::on_node_added(Node *p_node) {
	if (!AGEBridgeServer::singleton) return;
	if (!AGEBridgeServer::singleton->_is_node_relevant(p_node)) return;
	Dictionary params;
	params["path"] = String(p_node->get_path());
	params["parent"] = p_node->get_parent() ? String(p_node->get_parent()->get_path()) : String(".");
	params["name"] = p_node->get_name();
	params["class"] = p_node->get_class();
	AGEBridgeServer::singleton->_emit_scene_event("Scene.NodeAdded", params);
}

void AGEBridgePump::on_node_removed(Node *p_node) {
	if (!AGEBridgeServer::singleton) return;
	if (!AGEBridgeServer::singleton->_is_node_relevant(p_node)) return;
	Dictionary params;
	params["path"] = String(p_node->get_path());
	AGEBridgeServer::singleton->_emit_scene_event("Scene.NodeRemoved", params);
}

void AGEBridgePump::on_node_renamed(Node *p_node) {
	if (!AGEBridgeServer::singleton) return;
	if (!AGEBridgeServer::singleton->_is_node_relevant(p_node)) return;
	Dictionary params;
	params["path"] = String(p_node->get_path());
	params["name"] = p_node->get_name();
	AGEBridgeServer::singleton->_emit_scene_event("Scene.NodeRenamed", params);
}

void AGEBridgePump::on_selection_changed() {
	if (!AGEBridgeServer::singleton) return;
#ifdef TOOLS_ENABLED
	EditorSelection *es = EditorNode::get_singleton() ? EditorNode::get_singleton()->get_editor_selection() : nullptr;
	Array paths;
	if (es) {
		TypedArray<Node> nodes = es->get_selected_nodes();
		for (int i = 0; i < nodes.size(); i++) {
			Node *n = Object::cast_to<Node>(nodes[i]);
			if (n) paths.push_back(String(n->get_path()));
		}
	}
	Dictionary params;
	params["paths"] = paths;
	AGEBridgeServer::singleton->_emit_scene_event("Editor.SelectionChanged", params);
#endif
}
