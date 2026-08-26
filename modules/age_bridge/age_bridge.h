// AGENTIC_ENGINE_MOD
#ifndef AGE_BRIDGE_H
#define AGE_BRIDGE_H

#include "core/object/class_db.h"
#include "core/object/object.h"
#include "core/string/ustring.h"

class AGEBridge : public Object {
	GDCLASS(AGEBridge, Object);

protected:
	static void _bind_methods();
	static AGEBridge *singleton;
	int bridge_port = 11434;

public:
	AGEBridge();
	~AGEBridge();

	static AGEBridge *get_singleton();

	String get_version() const { return "0.1.0-agentic"; }
	int get_bridge_port() const;
	void set_bridge_port(int p_port);
	bool is_agentic_build() const { return true; }
	void request_generate(const String &p_prompt);
};

#endif // AGE_BRIDGE_H
