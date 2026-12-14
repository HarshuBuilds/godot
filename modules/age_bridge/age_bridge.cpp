// AGENTIC_ENGINE_MOD
#include "age_bridge.h"
#include "age_bridge_ws.h"

#include "core/config/engine.h"
#include "core/object/class_db.h"
#include "modules/register_module_types.h"

AGEBridge *AGEBridge::singleton = nullptr;

void AGEBridge::_bind_methods() {
	ClassDB::bind_method(D_METHOD("get_version"), &AGEBridge::get_version);
	ClassDB::bind_method(D_METHOD("get_bridge_port"), &AGEBridge::get_bridge_port);
	ClassDB::bind_method(D_METHOD("set_bridge_port", "port"), &AGEBridge::set_bridge_port);
	ClassDB::bind_method(D_METHOD("is_agentic_build"), &AGEBridge::is_agentic_build);
	ClassDB::bind_method(D_METHOD("request_generate", "prompt"), &AGEBridge::request_generate);
	ADD_PROPERTY(PropertyInfo(Variant::INT, "bridge_port"), "set_bridge_port", "get_bridge_port");
	ADD_SIGNAL(MethodInfo("generate_requested", PropertyInfo(Variant::STRING, "prompt")));
}

AGEBridge::AGEBridge() {
	singleton = this;
}

AGEBridge::~AGEBridge() {
	if (singleton == this) {
		singleton = nullptr;
	}
}

AGEBridge *AGEBridge::get_singleton() {
	return singleton;
}

int AGEBridge::get_bridge_port() const {
	return bridge_port;
}

void AGEBridge::set_bridge_port(int p_port) {
	bridge_port = p_port;
}

void AGEBridge::request_generate(const String &p_prompt) {
	emit_signal("generate_requested", p_prompt);
}

void register_age_bridge_types() {
	GDREGISTER_CLASS(AGEBridge);
	AGEBridge *bridge = memnew(AGEBridge);
	Engine::get_singleton()->add_singleton(Engine::Singleton("AGEBridge", bridge));
	AGEBridgeServer::start(bridge->get_bridge_port());
}

void unregister_age_bridge_types() {
	AGEBridgeServer::stop();
	if (AGEBridge::get_singleton()) {
		Engine::get_singleton()->remove_singleton("AGEBridge");
		memdelete(AGEBridge::get_singleton());
	}
}

void initialize_age_bridge_module(ModuleInitializationLevel p_level) {
	if (p_level == MODULE_INITIALIZATION_LEVEL_SCENE) {
		register_age_bridge_types();
	}
}

void uninitialize_age_bridge_module(ModuleInitializationLevel p_level) {
	if (p_level == MODULE_INITIALIZATION_LEVEL_SCENE) {
		unregister_age_bridge_types();
	}
	if (p_level == MODULE_INITIALIZATION_LEVEL_CORE) {
		// After Main::cleanup's final CallQueue flush (which can still hold
		// deferred calls targeting the pump) and before ObjectDB::cleanup
		// reports leaks.
		AGEBridgeServer::shutdown_pump();
	}
}
