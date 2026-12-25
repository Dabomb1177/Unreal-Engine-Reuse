# Unreal Engine Reuse

Plug-and-play systems for Unreal Engine 5.9 games, built and used by AI agents.

- `Plugins/`: the systems. Each folder is a complete Unreal plugin with its own README.
- `Host/`: an empty project that builds and tests them.
- `reuse.py`: the commands agents use. `python reuse.py list` shows every plugin and its state.

A plugin is **verified** only after its current source has built and passed its tests in a real
Unreal Engine. `install` refuses anything else unless told otherwise.

How to use, change or add a plugin is in [AGENTS.md](AGENTS.md).
