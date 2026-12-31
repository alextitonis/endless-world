# Endless World

A first-person 3D world that is written while you walk through it. Claude Opus 5.6 invents each valley: its map, story, colors, 3D models and one game mechanic, written in [Blood](https://github.com/anomalyco/blood). The mechanic is compiled, playtested and loaded into the running game, with no restart.

![The first area](docs/meadow.png)

An early prototype, for Windows only.

## Play

You need:

- Blood 0.0.28, installed in `%LOCALAPPDATA%\Programs\Blood`
- LLVM/Clang (`scoop install llvm`), and the Visual Studio 2022 Build Tools with a Windows SDK
- Python 3 (no packages)
- An [OpenRouter](https://openrouter.ai) key, unless you play without AI

```powershell
powershell -ExecutionPolicy Bypass -File play.ps1            # asks for the key, or uses OPENROUTER_API_KEY
powershell -ExecutionPolicy Bypass -File play.ps1 -Offline   # no AI: simple areas only
```

WASD to walk, mouse to look, Shift to run, Space to jump, Esc to quit.

Each new area costs money on your OpenRouter account. `-Budget` sets the dollars after which the game stops asking for more (default 0.50). The key goes only to the director process and is never written to disk.

## How it works

| Part | Job |
|---|---|
| `game/main.blood` | The game loop: walking, creatures, mechanics, display. Loads new areas on a background task. |
| `game/mesh.blood`, `game/area.blood` | Turn an area file into terrain, grass and models |
| `game/gfx.c` | Window, input and OpenGL 3.3 drawing |
| `world/world.blood` | The state a mechanic can see and change |
| `director.py` | Stays two areas ahead: asks the model, repairs the map, compiles and playtests the mechanic, publishes the area |
| `play.ps1` | Builds and starts everything |

A mechanic is refused if it uses anything outside plain game logic, crashes, changes read-only state, is too harsh or generous, does nothing visible, or makes the area impossible to cross. The model then gets the reason and up to two more tries, before a simple area takes its place.

**Safety:** generated code runs as a normal program on your computer. A list of forbidden words, a compiler check and a playtest stand in its way, but it is not a sandbox.

## Checks

```powershell
blood check --all-errors
blood test
python -I check_director.py out\check   # a new folder; needs no key
```
