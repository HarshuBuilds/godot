# age_bridge module (Godot 4.7.2 fork) — durable source backup

The working fork tree lives at `C:\Users\hp\AppData\Local\Temp\opencode\godot-4.7.2`
(shallow clone of upstream Godot `4.7.2-stable`, base commit `97414403e1a6d02b26f093d199484e948c4272ad`,
detached HEAD — Temp is fragile; this dir is the repo-side copy of our module).

## Restore after Temp loss
1. Shallow-clone upstream godotengine/godot at tag `4.7.2-stable` (or checkout `97414403`).
2. Overwrite `version.py` branding: `status = "agentic"`, `name = "Agentic Game Engine"`.
3. Copy this dir to `modules/age_bridge/`.
4. Build with MSVC 14.44 (see below), then copy
   `bin/godot.windows.editor.x86_64{,_console}.exe` to
   `core_platform/resources/godot/GodotAGE_v4.7.2_win64{,_console}.exe`.

## Build environment (this machine)
- MSVC 14.44 + Win SDK 10.0.26100 at `H:\BuildTools` (SDK dropped
  `_Cnd_init_in_situ`/`_Mtx_init_in_situ`; force-include `age_compat.h` shim —
  must use `static void`, not `inline`).
- 8 GB RAM: build `-j2 debug_symbols=no`, translations trimmed to English.
- `build_age.cmd` in the fork root:
  `python -m SCons target=editor dev_build=False accesskit=no d3d12=no debug_symbols=no -j2 CCFLAGS=/FIC:\...\age_compat.h`

## Module contract
See memory `age-bridge-contract`: WS JSON-RPC on 9743, auth-first, 13 RPC methods,
`Engine.Info` reports `is_agentic_build:true`. 2026-10-06 fixes: shutdown
recursion segfault (`stop()` re-entrancy) and 4.7 API (`Script::new_()` →
`ClassDB::instantiate` + `instance_create`) in the eval RPC.
