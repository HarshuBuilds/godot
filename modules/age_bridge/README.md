// AGENTIC_ENGINE_MOD
# AGE Bridge Module

Minimal engine module that marks the **agentic-dev** fork of Godot 4.3 as the Agentic Game Engine (AGE).

## Purpose

This fork visibly carries the Opencode use case without requiring a full C++ rebuild for validation. The module `age_bridge` registers a singleton `AGEBridge` and adds no other engine modifications.

## How it combines with OpenCode

The Agentic Game Engine runs the Opencode daemon alongside the Godot editor; this module exposes `Engine.get_singleton("AGEBridge")` for in-editor scripting to call `AGEBridge.request_generate("create coin pickup")` which will emit a signal forwarded to the OpenCode agent.

- **Editor side:** GDScript / C# can obtain the singleton via `Engine.get_singleton("AGEBridge")` and call `request_generate(prompt)` or query `get_version()`, `get_bridge_port()`, `is_agentic_build()`.
- **Signal:** `AGEBridge` emits `generate_requested(prompt)` when `request_generate` is invoked. An editor plugin (outside this minimal module) connects that signal and forwards the payload over a local socket/HTTP to the Opencode daemon.
- **OpenCode side:** The daemon receives the prompt, runs the agentic workflow, and writes generated scenes/scripts back into the project, which the editor then hot-reloads.
- **Port:** `get_bridge_port()` / `set_bridge_port()` controls the local port the forwarder uses (default `11434`).

## Module layout

- `SCsub` — SCons script cloning `env` and adding `*.cpp` to `env.modules_sources`.
- `config.py` — GDExtension-style module config (`can_build`, `configure`, `get_doc_classes`, `get_doc_path`).
- `age_bridge.h` / `age_bridge.cpp` — `AGEBridge : public Object` with `GDCLASS`, `get_version() const { return "0.1.0-agentic"; }`, plus `get_bridge_port()` / `is_agentic_build()` and `request_generate()`. Registration via `register_age_bridge_types()` / `unregister_age_bridge_types()` (wrapped by `initialize_age_bridge_module` / `uninitialize_age_bridge_module` for Godot 4.3).
- `doc_classes/AGEBridge.xml` — Godot XML documentation for the class.

## Verification (no build)

Inside `engine/`:

```sh
git status --porcelain
git diff --stat
```

should show the 6 files under `modules/age_bridge/` as untracked. No SCons/MSVC invocation is required.
