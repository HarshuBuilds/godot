// AGENTIC_ENGINE_MOD
#ifndef AGE_BRIDGE_WS_H
#define AGE_BRIDGE_WS_H

#include "core/io/json.h"
#include "core/io/stream_peer_tcp.h"
#include "core/io/tcp_server.h"
#include "core/object/ref_counted.h"
#include "core/os/mutex.h"
#include "core/os/thread.h"
#include "core/string/ustring.h"
#include "core/variant/variant.h"
#include "scene/main/node.h"

#include <stdint.h>

class AGEBridgeServer;

struct AGEPendingRequest {
	int conn_id = -1;
	int rpc_id = -1;
	String method;
	Variant params;
};

struct AGEConnection {
	int id = -1;
	Ref<StreamPeerTCP> peer;
	Vector<uint8_t> recv_buffer;
	bool handshake_done = false;
	bool authed = false;
	bool ws_closed = false;
	uint64_t last_activity_ms = 0;
};

class AGEBridgePump : public Node {
	GDCLASS(AGEBridgePump, Node);

protected:
	static void _bind_methods();

public:
	void on_frame();
	void on_node_added(Node *p_node);
	void on_node_removed(Node *p_node);
	void on_node_renamed(Node *p_node);
	void on_selection_changed();
};

class AGEBridgeServer {
public:
	static AGEBridgeServer *singleton;

private:
	Ref<TCPServer> server;
	Thread thread;
	Mutex mutex;
	Vector<AGEConnection *> connections;
	Vector<AGEPendingRequest> in_requests;
	Vector<String> out_messages;
	bool running = false;
	int next_conn_id = 1;
	uint64_t last_frame_event_ms = 0;
	bool tree_signals_connected = false;

	AGEBridgeServer();
	~AGEBridgeServer();

	static void _thread_main(void *p_user);
	void _thread_loop();
	void _accept_connections();
	void _process_connection(AGEConnection *p_conn);
	void _process_ws_frame(AGEConnection *p_conn, const String &p_text);
	void _send_ws_text(AGEConnection *p_conn, const String &p_text);
	void _send_ws_close(AGEBridgeServer *p_unused, AGEConnection *p_conn);
	void _remove_connection(AGEConnection *p_conn);
	void _queue_event(const String &p_json);
	void _handle_request(AGEConnection *p_conn, const Variant &p_msg);
	Variant _execute_rpc(const String &p_method, const Variant &p_params);
	void _connect_tree_signals();
	void _dump_tree_recursive(Node *p_node, Dictionary &r_dict, int p_depth, int &r_count);

public:
	static void start(int p_port);
	static void stop();
	static void shutdown_pump();
	void flush();

	// Called by AGEBridgePump (a separate class) on scene-tree/editor signals.
	bool _is_node_relevant(Node *p_node);
	void _emit_scene_event(const String &p_method, const Dictionary &p_params);
};

#endif
