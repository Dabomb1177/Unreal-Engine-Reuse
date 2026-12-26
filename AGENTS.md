# Working in this repository

Reusable Unreal Engine 5.9 plugins, written so an agent can add one to a game without help.

## Add a plugin to a game

1. `python reuse.py list` shows what exists, what it does and whether it is verified.
2. Read `Plugins/<Name>/README.md`.
3. `python reuse.py install <Name> --to <game folder>` copies it with what it requires and enables
   it. It refuses unverified plugins and never discards edits unless you pass a flag that says so.
4. Rebuild the game.

For a round-based zombies game, `docs/zombies-game.md` says how the plugins go together.

## Commands

Every command prints one JSON object. Exit codes: 0 ok, 1 failed, 2 could not run.

| Command | Needs Unreal | What it proves |
|---|---|---|
| `check [Name]` | no | Layout, manifest, replication mistakes, cores free of engine code |
| `core-test [Name]` | no | The core compiles as Unreal would compile it and passes its tests, also under sanitizers |
| `syntax [Name]` | no | The Unreal layer matches hand-written stand-in headers. Not proof that it compiles |
| `test [Name]` | yes | The plugin builds and passes in Unreal. The only thing that marks it verified |
| `new-plugin Name --summary "..."` | no | |
| `build`, `doctor`, `install`, `list` | `build`, `doctor` | |

`tools/run_tests.sh` tests the tooling itself.

## How a plugin is built

```
Plugins/Name/
  Name.uplugin  reuse.json  README.md
  CoreTests/*.cpp                    tests of the core, outside Source so Unreal ignores them
  Source/Name/Public/Core/*.h        the core: all rules and algorithms
  Source/Name/Private/Core/*.cpp
  Source/Name/Public/*.h             the Unreal layer: components, subsystems, settings
  Source/Name/Private/*.cpp
  Source/Name/Private/Tests/*.cpp    automation tests named "Reuse.Name.<Something>"
```

**The core holds the difficult logic.** It is C++20 with the standard library only, in namespace
`reuse::name`. No Unreal types, exceptions or RTTI. It never reads a clock or a global random
source: callers pass time and seeds, so equal inputs give equal results. It validates its input,
because in the engine that input comes from designers and from the network. Avoid the names Unreal
defines as macros (`check`, `verify`, `TEXT`, `PI`, `IN`, `OUT`...); `core-test` catches them. Core
types are not exported from the module, so games use the Unreal layer. Do not put container copies
or allocations in per-frame paths.

**The Unreal layer is thin.** It converts types, moves data across the network and exposes the core
to C++ and Blueprint. Anything worth a unit test belongs in the core. Hold core objects by value in
the class that owns them, and include their header.

**Plug and play** means: a game gets value by enabling the plugin and adding one component or
setting one option, with defaults that work. Everything else is optional. A plugin never requires a
base class, and works without the other plugins here. Where they can cooperate, use delegates or
plain functions the game can connect.

**Multiplayer is not optional.** The server owns game state and decides. A client asks through a
validated Server RPC, and a refusal is a normal result. Late joiners must get correct state from
replicated properties, not from multicast events they missed. Dedicated servers have no local
player, camera or animation. Say in `reuse.json` and the README what the server owns, what clients
may ask for and what each client sees.

**README.md is for the next agent.** Shortest working example first, in C++ and in Blueprint terms.
Then settings with units and defaults, multiplayer, how to tell it is working, and limits. Never
claim something works in Unreal before `test` has passed.

## Rules

- Units are Unreal's: centimetres, seconds, degrees. Z is up.
- New engine calls that `syntax` does not know go in `tools/ue_stubs/extra/`: new classes and
  functions in `<Name>.h`, new members of a known class in `<Name>.members` (`AActor: void Foo();` per
  line), and headers in `<Name>.txt` (one per line, then the types that need it). Declare them as the
  engine really does. If you are unsure that something exists, use something you are sure of.
- Do not weaken a test or a check to get a pass.
- Never edit `verified.json`.
