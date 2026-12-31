"""The director: invents areas ahead of the player and hands them to the game.

  python director.py SESSION_FOLDER [--offline] [--budget DOLLARS]

For each area it asks the model for a map, 3D models, colors, a story and a mechanic written in Blood,
compiles the mechanic, has a bot playtest it in a separate process, and only then gives it to the game.
Reads OPENROUTER_API_KEY. Without a key, or with --offline, it makes simple areas by itself.
The playtest guards against accidents. It is not a security sandbox.
"""
import argparse, ctypes, json, os, random, re, subprocess, sys, time, urllib.error, urllib.request
from collections import deque
from pathlib import Path

ROOT = Path(__file__).resolve().parent
TOOLS = Path(os.environ["LOCALAPPDATA"]) / "Programs/Blood"
API = "https://openrouter.ai/api/v1/chat/completions"
MODEL = "anthropic/claude-opus-5.6"
W, H, DOOR = 40, 24, 12
AHEAD, ATTEMPTS = 2, 3
BLOCKS = "#T"
BANNED = ["@", "extern", "provide", "needs", "namespace", "Unsafe", "std.sys", "std.os", "std.ffi", "std.rt", "std.hot"]

FIRST = """TITLE: The Quiet Meadow
STORY: You wake in tall grass. Something small is glowing between the trees.
HINT: Catch the shy firefly for gold. It never stays in one place.
SAY1: The firefly bursts into gold!
SAY2: It darts away.
SAY3: The grass whispers.
GROUND: #3d6b2c #86a84a
SKY: #2b6cc4 #d9e6ea
SUN: #ffdca0
FOG: 2
GRASS: 8
```models
A
ball 0 0.75 0 0.16 0.16 0.16 #ffe05a glow
box 0 0.8 0.13 0.05 0.01 0.2 #cfe8ff
box 0 0.8 -0.13 0.05 0.01 0.2 #cfe8ff
T loose
cylinder 0 0.7 0 0.2 1.4 0.2 #6b4a2e
cone 0 1.7 0 1.5 1.5 1.5 #2f6b35 sway
cone 0 2.5 0 1.1 1.3 1.1 #3c8040 sway
cone 0 3.2 0 0.7 1.0 0.7 #4b9449 sway
# loose
ball 0 0.35 0 1.1 1.2 1.0 #7d7f86
ball 0.3 0.7 0.2 0.7 0.8 0.7 #92949b
ball -0.3 0.2 -0.3 0.7 0.6 0.7 #6c6e76
f loose
cylinder 0 0.15 0 0.03 0.3 0.03 #4b8a3a
ball 0 0.33 0 0.18 0.1 0.18 #f2f0ff
ball 0 0.37 0 0.07 0.07 0.07 #ffc83a
cylinder 0.25 0.1 0.2 0.03 0.2 0.03 #4b8a3a
ball 0.25 0.23 0.2 0.14 0.08 0.14 #e98ad0
m loose
cylinder 0 0.2 0 0.12 0.4 0.12 #efe6d2
ball 0 0.42 0 0.5 0.28 0.5 #c8452f
ball 0.12 0.54 0.05 0.09 0.05 0.09 #ffffff
ball -0.1 0.53 -0.1 0.08 0.05 0.08 #ffffff
```
```map
@MAP@
```
```blood
priv fn step(mut w: world.World) {
    if w.a_x < 0 || (w.area_ticks % 160 == 0 && w.a_x != w.x) {
        w.a_x = 6 + (w.rng % 28).to_i64()
        w.a_y = 4 + (w.rng / 100 % 16).to_i64()
    }
    if w.x == w.a_x && w.y == w.a_y {
        w.gold += 5
        w.say = 1
        w.a_x = -1
    }
}
```"""
STANDARD = {  # used when the model does not design its own
    "T": ("T loose", ["cylinder 0 0.7 0 0.2 1.4 0.2 #6b4a2e", "cone 0 1.7 0 1.5 1.5 1.5 #2f6b35 sway", "cone 0 2.6 0 1.0 1.4 1.0 #3c8040 sway"]),
    "#": ("# loose", ["ball 0 0.35 0 1.1 1.2 1.0 #7d7f86", "ball 0.3 0.7 0.2 0.7 0.8 0.7 #92949b"]),
    "*": ("*", ["cylinder 0 0 0 0.34 0.34 0.34 #000000"]),
}


def log(*parts):
    print(time.strftime("%H:%M:%S"), *parts, flush=True)


def child_env():
    """The compiler and generated code never see API credentials."""
    env = {k: v for k, v in os.environ.items() if not re.search("KEY|TOKEN|SECRET|PASSWORD", k.upper())}
    env["PATH"] = f"{TOOLS / 'bin'};{Path.home() / 'scoop/apps/llvm/current/bin'};{env['PATH']}"
    return env


def plain(text, limit):
    """One line of printable ASCII, so generated text cannot send control codes to the terminal."""
    for a, b in {"\u2019": "'", "\u2018": "'", "\u201c": '"', "\u201d": '"', "\u2014": "-", "\u2013": "-", "\u2026": "..."}.items():
        text = text.replace(a, b)
    text = re.sub(r"[^ -~]", "", re.sub(r"\s+", " ", text)).strip()
    return text if len(text) <= limit else text[:limit - 3].rsplit(" ", 1)[0] + "..."


# Maps

def open_at(grid, x, y):
    return 0 <= x < W and 0 <= y < H and grid[y][x] not in BLOCKS


def repair(rows):
    """Any text becomes a valid map: right size, solid border, two doors and a path between them."""
    rows = [re.sub(r"[^!-~]", ".", r.rstrip("\r\n")) for r in rows][:H]
    rows += ["." * W] * (H - len(rows))
    grid = [list(r[:W].ljust(W, ".").replace("@", ".")) for r in rows]
    for y in range(H):
        for x in range(W):
            if y in (0, H - 1) or x in (0, W - 1):
                grid[y][x] = "#"
    for x in (0, 1, W - 2, W - 1):
        for y in (DOOR - 1, DOOR, DOOR + 1):
            grid[y][x] = "."
    # Cheapest way across, where going through a wall costs a lot; then clear any walls on it.
    cost, came, queue = {(0, DOOR): 0}, {}, deque([(0, DOOR)])
    while queue:
        x, y = queue.popleft()
        for nx, ny in ((x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)):
            if not (0 < ny < H - 1 and 0 <= nx < W) or (nx in (0, W - 1) and ny != DOOR):
                continue
            c = cost[x, y] + (1 if open_at(grid, nx, ny) else 500)
            if c < cost.get((nx, ny), 1e9):
                cost[nx, ny], came[nx, ny] = c, (x, y)
                queue.append((nx, ny))
    at = (W - 1, DOOR)
    while at != (0, DOOR):
        if not open_at(grid, *at):
            grid[at[1]][at[0]] = "."
        at = came[at]
    return ["".join(r) for r in grid]


def wild_map(rnd, kinds="TTT##fm"):
    """Woods and clearings: things grow in clumps, not evenly."""
    grid = [["."] * W for _ in range(H)]
    for _ in range(26):
        kind, cx, cy, size = rnd.choice(kinds), rnd.randrange(W), rnd.randrange(H), rnd.uniform(1, 3.2)
        for y in range(H):
            for x in range(W):
                if (x - cx) ** 2 + (y - cy) ** 2 < size ** 2 and rnd.random() < 0.42:
                    grid[y][x] = kind
    for _ in range(14):
        grid[rnd.randrange(2, H - 2)][rnd.randrange(3, W - 3)] = "*"
    return repair(["".join(row) for row in grid])


# Playtesting

class World(ctypes.Structure):
    _fields_ = [("tick", ctypes.c_uint64), ("area_ticks", ctypes.c_uint64), ("rng", ctypes.c_uint64)] + [
        (n, ctypes.c_int64) for n in "moved tile x y hp gold a_x a_y b_x b_y c_x c_y say m0 m1 m2 m3 m4 m5".split()]


def snapshot(w):
    return {n: getattr(w, n) for n, _ in World._fields_}


def playtest(dll, map_file):
    """Runs in a child process. Follows the game's own rules, with bots that idle, wander and cross."""
    rows = Path(map_file).read_text(encoding="ascii").splitlines()
    lib = ctypes.CDLL(dll)
    lib.mod_abi.restype = ctypes.c_uint32
    lib.mod_tick.argtypes, lib.mod_tick.restype = [ctypes.POINTER(World)], ctypes.c_int32

    def fail(why):
        print(why, flush=True)
        os._exit(0)  # skip DLL cleanup, which can crash after a trap

    # Distance to the exit from every open tile.
    dist, queue = {(W - 1, DOOR): 0}, deque([(W - 1, DOOR)])
    while queue:
        x, y = queue.popleft()
        for p in ((x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)):
            if open_at(rows, *p) and p not in dist:
                dist[p] = dist[x, y] + 1
                queue.append(p)

    did_something, crossed = False, 0
    crossings = [("cross", s) for s in range(6)]
    for bot, seed in [("idle", 1), ("wander", 2), ("wander", 3)] + crossings:
        rnd, grid = random.Random(seed), [list(r) for r in rows]
        w = World(tick=rnd.randrange(5000), rng=rnd.randrange(1, 2**31 - 1), x=0, y=DOOR, hp=20, gold=[0, 40, 500][seed % 3], a_x=-1, a_y=-1, b_x=-1, b_y=-1, c_x=-1, c_y=-1)
        falls = 0
        for n in range(200 if bot == "idle" else 2000):
            dx = dy = 0
            stepping = n % 7 == 0  # about 3 tiles a second, like a person
            if bot == "cross" and stepping:
                if (w.x, w.y) == (W - 1, DOOR):
                    crossed += 1
                    break
                ways = [(a, b) for a, b in ((1, 0), (-1, 0), (0, 1), (0, -1)) if (w.x + a, w.y + b) in dist]
                if ways:
                    dx, dy = min(ways, key=lambda s: dist[w.x + s[0], w.y + s[1]])
            elif bot == "wander" and stepping:
                dx, dy = rnd.choice([(1, 0), (1, 0), (-1, 0), (0, 1), (0, -1), (0, 0)])
            walking = bot == "cross" or (bot == "wander" and rnd.random() < 0.9)
            w.moved = int(walking)
            if (dx or dy) and open_at(grid, w.x + dx, w.y + dy):
                w.x, w.y = w.x + dx, w.y + dy
            if grid[w.y][w.x] == "*":
                grid[w.y][w.x] = "."
                w.gold += 1
            w.tile, w.rng, w.say = ord(grid[w.y][w.x]), w.rng * 48271 % (2**31 - 1), 0
            before = snapshot(w)
            if lib.mod_tick(ctypes.byref(w)) != 1:
                fail(f"The mechanic crashed (trapped). State before that tick: {before}")
            after = snapshot(w)
            for f in ("tick", "area_ticks", "rng", "moved", "tile"):
                if after[f] != before[f]:
                    fail(f"The mechanic changed read-only field `{f}`.")
            if after["hp"] < before["hp"] - 10:
                fail(f"Too harsh: it took {before['hp'] - after['hp']} hp in one tick. State before: {before}")
            if after["gold"] > before["gold"] + 100:
                fail(f"Too generous: it gave {after['gold'] - before['gold']} gold in one tick. State before: {before}")
            did_something |= any(after[f] != before[f] for f in ("x", "y", "hp", "gold", "a_x", "a_y", "b_x", "b_y", "c_x", "c_y"))
            w.x, w.y = max(0, min(W - 1, w.x)), max(0, min(H - 1, w.y))
            if not open_at(grid, w.x, w.y):
                w.x, w.y = before["x"], before["y"]
            w.hp, w.gold = max(0, min(20, w.hp)), max(0, w.gold)
            if w.hp == 0:
                falls += 1
                if bot == "idle":
                    fail(f"Too deadly: a player standing still at the entrance fell after {n / 20:.0f} seconds.")
                w.hp, w.gold, w.x, w.y = 20, w.gold // 2, 0, DOOR
            w.tick += 1
            w.area_ticks += 1
    if not did_something:
        fail("The mechanic never changed anything the player can see.")
    if crossed < 3:
        fail(f"Too hard: a careful player heading straight for the exit made it only {crossed} times out of {len(crossings)}, given 100 seconds.")
    fail("ok")


class Studio:
    """Compiles and playtests mechanics in a workspace of their own."""

    def __init__(self, session):
        self.ws = session / "ws"
        (self.ws / "world").mkdir(parents=True)
        for f in ("package.blood", "world.blood"):
            (self.ws / "world" / f).write_bytes((ROOT / "world" / f).read_bytes())
        self.n = 0

    def make(self, code, rows):
        """Returns (dll, None) or (None, what went wrong)."""
        bare = re.sub(r"//[^\n]*", "", code)
        used = [b for b in BANNED if re.search(re.escape(b) + (r"\b" if b[-1].isalpha() else ""), bare)]
        if used:
            return None, "Not allowed in a mechanic: " + ", ".join(used)
        self.n += 1
        pkg = f"gen_{self.n}"
        (self.ws / "workspace.blood").write_text(f'Workspace {{ members: ["world", "{pkg}"] }}\n')
        folder = self.ws / pkg
        folder.mkdir()
        (folder / "package.blood").write_text(f'Package {{ name: "{pkg}", deps: [Dep {{ name: "world", caps: [] }}], caps: [], ffi: Ffi {{ symbols: ["mod_*"] }} }}\n')
        (folder / "mod.blood").write_text(
            f'namespace {pkg}\n\n@export("mod_abi")\npub fn abi() -> u32 {{ world.ABI }}\n\n@export("mod_tick")\n'
            f"pub fn tick(mut w: world.World) -> i32 {{\n    step(mut w)\n    1\n}}\n\n{code}\n", encoding="utf8", newline="\n")
        dll, map_file = self.ws / f"{pkg}.dll", self.ws / f"{pkg}.map"
        map_file.write_text("\n".join(rows), encoding="ascii")
        try:
            r = subprocess.run([TOOLS / "bin/blood.exe", "--no-color", "build", pkg, "--emit", "cdylib", "-o", dll], cwd=self.ws,
                               env=child_env(), capture_output=True, text=True, encoding="utf8", errors="replace", timeout=90)
        except subprocess.TimeoutExpired:
            return None, "The compiler took over 90 seconds."
        if r.returncode:
            return None, "It does not compile:\n\n" + (r.stdout + r.stderr).strip()[-4000:]
        try:
            r = subprocess.run([sys.executable, "-I", __file__, "--playtest", dll, map_file], env=child_env(), capture_output=True, text=True, timeout=20)
        except subprocess.TimeoutExpired:
            return None, "The playtest did not finish in 20 seconds. The mechanic may loop forever."
        said = r.stdout.strip()
        return (dll, None) if said == "ok" else (None, said or f"The mechanic crashed the process (exit code {r.returncode}). {r.stderr[-300:]}")


# The model

def system_prompt():
    skill = (TOOLS / "share/blood/skill/SKILL.md").read_text(encoding="utf8")
    syntax = skill[skill.index("## Write this"):skill.index("## Already Exists")]
    example = FIRST.replace("@MAP@", "\n".join(wild_map(random.Random(4))))
    return f"""You are the storyteller, artist and designer of an endless first-person 3D exploration game. The player walks east through one valley after another. You invent one valley at a time: a place, its look, a line of story, 3D models for its creatures and objects, and one small game mechanic that exists only there.

Make each area feel different from the ones before it, in theme, colors, shapes and mechanic, while continuing the same journey. Vary the light: dawn, noon, storm, dusk, deep night with glowing things. Refer back to earlier places, creatures and events when it is natural. Prefer mechanics the player can notice, understand and play with: something that chases, flees, trades, guards, drifts, grows, pushes, rewards patience or rewards risk.

# The map

{H} rows of {W} characters, printable ASCII without spaces, seen from above: north is the top row, east is right. The player enters at the west end of row {DOOR} (counting from 0) and leaves at the east end of that row. `#` and `T` block movement: give them any shape you like, such as walls, pillars, giant bones or trees. `*` is a gold coin that the game itself picks up for 1 gold. `.` is bare ground. Every other character can be walked through and means what your mechanic says it means. Leave most of the map open, and make landmarks: a pond, a ring of stones, a ruin, a path. The game adds the outer border of `#` and the gates. Do not draw the player or the creatures.

# Models

In the models block, each model starts with a line naming what it is: `A`, `B` or `C` for the three creatures your mechanic can place, or a map character. After a map character, `loose` turns and sizes every copy at random: good for plants and rocks, wrong for walls, water and bridges. Then one line per part, up to 16:

shape x y z width height depth #color finish

- Shapes: box, ball, cone (point up), cylinder (upright). x, y, z is the middle of the part. One unit is one map tile, about 2.3 meters. The ground is y = 0, the player's eyes are at 0.72.
- An optional `turn 45` before the color turns the part around the vertical axis, in degrees.
- Finish is optional: `sway` moves in the wind, `water` ripples and reflects, `glow` shines.
- Creatures face east (+x). Build them from 6 to 16 parts, with a clear silhouette, a head and eyes. A person is about 0.8 tall.
- A pond tile is one flat box a little above the ground, 1 wide and 1 deep: `box 0 0.08 0 1 0.06 1 #2f6f9f water`.
- The game reuses your `T` and `#` models to cover the hills around the valley, so make both fit the place.
- Give a model to every map character you use except `.` and `*`. At most 12 models.

GROUND is two colors the earth blends between. SKY is the color overhead, then at the horizon. SUN is the color and strength of the sunlight: use a dark color for night. FOG is 0 (clear) to 10 (thick), usually 1 to 4. GRASS is 0 (none) to 10 (lush).

# The mechanic

Written in Blood, a new language: follow the reference below exactly. The game calls `step` 20 times per second with this state:

```blood
{(ROOT / 'world/world.blood').read_text(encoding='utf8')}
```

- The player walks about 3 tiles per second and runs at 5.
- Your code cannot see the map, except for `tile`, the character under the player. Setting x or y to another tile pushes the player there; walls stop them. Creatures are not blocked by walls: keep them on the map yourself, at 0 to 39 and 0 to 23.
- For something that happens once a second, use `w.area_ticks % 20 == 0`. Move a creature one tile at a time so that it walks smoothly. One tile every 8 to 14 ticks is a fair speed for a chaser.
- Be fair: hp only goes to 20. Never take more than 10 hp or give more than 100 gold in one tick. A player standing at the entrance for 10 seconds must survive, and a careful player must be able to cross.
- Guard against repeats: standing on something calls your code every tick.
- All fields are i64 except `tick`, `area_ticks` and `rng`, which are u64. Convert with `.to_i64()`. `rng` is one number per tick: divide it to get several independent values.
- Overflow, division by zero and out-of-range indexes crash the mechanic. `.to_u64()` on a negative number crashes too.
- Use no attributes, services, `provide`, `needs`, `extern` or `namespace`: they are rejected.

# Your reply

Exactly the format of this example, and nothing else. Keep each text line under 80 characters. HINT tells the player, in one line, how the mechanic works or how to survive it, naming things by how they look, never by map character. SAY1 to SAY3 are the messages shown when the mechanic sets `say`.

{example}

# Blood reference

{syntax}"""


class ModelError(Exception):
    pass


class Model:
    def __init__(self, key, budget):
        self.key, self.budget, self.spent, self.system = key, budget, 0.0, system_prompt()

    def ask(self, messages):
        if self.spent >= self.budget:
            raise ModelError(f"the ${self.budget:.2f} budget is used up")
        body = {"model": MODEL, "max_tokens": 24000, "reasoning": {"effort": "medium"}, "usage": {"include": True},
                "messages": [{"role": "system", "content": [{"type": "text", "text": self.system, "cache_control": {"type": "ephemeral"}}]}, *messages]}
        req = urllib.request.Request(API, json.dumps(body).encode(), {"Authorization": f"Bearer {self.key}", "Content-Type": "application/json"})
        for wait in (3, 10, None):
            try:
                with urllib.request.urlopen(req, timeout=180) as f:
                    r = json.load(f)
                if r.get("choices"):
                    break
                code, said = (r.get("error") or {}).get("code"), json.dumps(r)[:300]
            except urllib.error.HTTPError as e:
                code, said = e.code, e.read().decode("utf8", "replace")[:300]
            except (urllib.error.URLError, TimeoutError) as e:
                code, said = 0, str(e)
            if wait is None or code not in (0, 429, 502, 503):
                raise ModelError(f"{code}: {said}")
            time.sleep(wait)
        self.spent += float((r.get("usage") or {}).get("cost") or 0)
        choice = r["choices"][0]
        if choice.get("finish_reason") != "stop":
            raise ModelError(f"finish_reason {choice.get('finish_reason')}")
        m = choice["message"]
        return m.get("content") or "", {k: m[k] for k in ("role", "content", "reasoning_details") if m.get(k)}


def linear(hexa):
    return [round((int(hexa[i:i + 2], 16) / 255) ** 2.2, 4) for i in (1, 3, 5)]


SHAPES = {"box": 0, "ball": 1, "cone": 2, "cylinder": 3}
FINISH = {"": 0, "sway": 1, "water": 2, "glow": 3}
NUM = r"(-?\d*\.?\d+)"
PART = re.compile(rf"(box|ball|cone|cylinder)\s+{NUM}\s+{NUM}\s+{NUM}\s+{NUM}\s+{NUM}\s+{NUM}\s+(?:turn\s+{NUM}\s+)?(#[0-9a-fA-F]{{6}})\s*(sway|water|glow)?$")


def read_models(text):
    """Returns ({name: (loose, parts)}, None) or (None, what is wrong)."""
    models, name = {}, None
    for line in filter(None, map(str.strip, text.split("\n"))):
        head = re.match(r"^(\S)(?:\s+(loose))?$", line)
        if head:
            name = head[1]
            models[name] = (bool(head[2]), [])
            continue
        m = PART.match(line)
        if not m or name is None:
            return None, f"This line in the models block is not valid: {line[:100]}"
        at = [max(-3.0, min(6.0, float(v))) for v in m.groups()[1:4]]
        size = [max(0.01, min(6.0, abs(float(v)))) for v in m.groups()[4:7]]
        if len(models[name][1]) < 20:
            models[name][1].append([SHAPES[m[1]], *at, *size, round(float(m[8] or 0) * 3.14159265 / 180, 4), *linear(m[9]), FINISH[m[10] or ""]])
    return models, None


COIN = (False, [[1, 0, 0, 0, 0.26, 0.26, 0.07, 0, 0.9, 0.5, 0.06, 3], [0, 0, 0, 0, 0.07, 0.12, 0.09, 0, 0.5, 0.24, 0.02, 0]])


def read_reply(text):
    """Returns (area, None) or (None, what is wrong)."""
    def field(name):
        m = re.search(rf"^{name}:[ \t]*(\S.*)$", text, re.M)
        return plain(m[1], 92) if m else ""

    def block(name):
        m = re.search(rf"```{name}[ \t]*\n(.*?)\n?```", text, re.S)
        return m[1] if m else ""
    got = {n: field(n) for n in ("TITLE", "STORY", "HINT", "SAY1", "SAY2", "SAY3", "GROUND", "SKY", "SUN", "FOG", "GRASS")}
    parts = {n: block(n) for n in ("models", "map", "blood")}
    missing = [n for n in ("TITLE", "STORY", "HINT") if not got[n]] + [f"the {n} block" for n in parts if not parts[n].strip()]
    if missing:
        return None, "Your reply is missing: " + ", ".join(missing)
    colors = {n: re.findall(r"#[0-9a-fA-F]{6}", got[n]) for n in ("GROUND", "SKY", "SUN")}
    if [len(colors[n]) for n in colors] != [2, 2, 1]:
        return None, "GROUND and SKY need two colors like #3d6b2c, and SUN needs one."
    models, problem = read_models(parts["models"])
    if problem:
        return None, problem
    for name, (head, lines) in STANDARD.items():
        if name not in models:
            models.update(read_models("\n".join([head, *lines]))[0])
    models["*"] = COIN
    rows = repair(parts["map"].split("\n"))
    bare = sorted(set("".join(rows)) - set(models) - {"."})
    if bare:
        return None, "These map characters have no model: " + " ".join(bare)

    def level(name, default):
        m = re.search(r"\d+(\.\d+)?", got[name])
        return max(0.0, min(10.0, float(m[0]))) if m else default
    sun = linear(colors["SUN"][0])
    light = [round(0.03 + 1.05 * v, 4) for v in sun]
    look = [*linear(colors["GROUND"][0]), *linear(colors["GROUND"][1]), *linear(colors["SKY"][0]), *linear(colors["SKY"][1]), *sun, *light,
            round(0.008 + level("FOG", 2) * 0.0055, 4), round(level("GRASS", 4) / 10, 2)]
    return {"title": got["TITLE"][:40], "story": got["STORY"], "hint": got["HINT"], "says": [got[f"SAY{i}"] or "..." for i in (1, 2, 3)],
            "look": look, "models": models, "rows": rows, "code": parts["blood"].strip()}, None


class Director:
    def __init__(self, session, model):
        self.session, self.model, self.studio = session, model, Studio(session)
        self.rnd, self.history, self.notes, self.stats = random.Random(), [], [], []

    def simple(self, n, why):
        """An area made without the model: the first area's shapes in random colors, with no mechanic."""
        log(f"area {n}: simple area ({why})")
        area, _ = read_reply(FIRST.replace("@MAP@", "\n".join(wild_map(self.rnd))))
        tint = [self.rnd.uniform(0.6, 1.4) for _ in range(9)]
        area["look"][:9] = [round(min(1, v * t), 4) for v, t in zip(area["look"], tint)]
        area.update(title="The Wilds", story="The path winds on through nameless country.", hint="Nothing stirs here. Gather what gold you can.", code=None)
        return area, None

    def first(self):
        area, problem = read_reply(FIRST.replace("@MAP@", "\n".join(wild_map(self.rnd))))
        dll, problem = self.studio.make(area["code"], area["rows"])
        if problem:
            log("area 0: its mechanic failed:", problem)
        return area, dll

    def invent(self, n):
        if not self.model:
            return self.simple(n, "offline")
        began, tries = time.time(), 0
        past = "\n".join(f"{i}. {a['title']}: {a['story']} Mechanic: {a['hint']}" for i, a in enumerate(self.history))
        messages = [{"role": "user", "content": f"The journey so far:\n{past}\n\nWhat the player did:\n" + ("\n".join(self.notes[-12:]) or "Nothing yet.")
                     + f"\n\nCreate area {n}."}]
        try:
            while tries < ATTEMPTS:
                tries += 1
                text, reply = self.model.ask(messages)
                area, problem = read_reply(text)
                if area:
                    dll, problem = self.studio.make(area["code"], area["rows"])
                    if not problem:
                        log(f"area {n}: {area['title']} | {area['hint']} | try {tries}, {time.time() - began:.0f}s, ${self.model.spent:.3f} so far")
                        self.stats.append({"area": n, "title": area["title"], "tries": tries, "seconds": round(time.time() - began, 1)})
                        return area, dll
                log(f"area {n}: try {tries} failed: {problem[:600]}")
                messages += [reply, {"role": "user", "content": f"{problem}\n\nFix it and reply with the whole area again, in the same format."}]
        except ModelError as e:
            log(f"area {n}: model error: {e}")
            return self.simple(n, "model error")
        return self.simple(n, f"no working mechanic in {ATTEMPTS} tries")

    def publish(self, n, area, dll):
        """Module first, area file last and in one step: the game treats the area file as the signal."""
        if dll:
            (self.session / f"mod_{n}.dll").write_bytes(dll.read_bytes())
        lines = [area["title"], area["story"], area["hint"], *area["says"], " ".join(map(str, area["look"])), str(len(area["models"]))]
        for name, (loose, parts) in area["models"].items():
            lines.append(f"{'ABC'.index(name) + 1 if name in 'ABC' else ord(name)} {int(loose)} {len(parts)}")
            lines += [" ".join(map(str, part)) for part in parts]
        lines += area["rows"]
        tmp = self.session / "area.tmp"
        tmp.write_text("\n".join(lines) + "\n", encoding="ascii", newline="\n")
        tmp.replace(self.session / f"area_{n}.txt")
        self.history.append(area)

    def watch_player(self, seen):
        try:
            now = [int(v) for v in (self.session / "player.txt").read_text().split()]
            area, gold, hp, falls = now
        except (OSError, ValueError):
            return seen
        if now != seen:
            name = self.history[area]["title"] if area < len(self.history) else area
            fell = seen and falls > seen[3]
            self.notes.append(f"- {'Fell in' if fell else 'Entered'} {name} with {gold} gold and {hp} hp.")
        return now

    def run(self, until):
        area, dll = self.first()
        self.publish(0, area, dll)
        log("area 0: ready")
        seen, n = None, 1
        while until is None or n <= until:
            seen = self.watch_player(seen)
            if n > (seen[0] if seen else 0) + AHEAD:
                time.sleep(0.2)
                continue
            self.publish(n, *self.invent(n))
            n += 1


def main():
    p = argparse.ArgumentParser()
    p.add_argument("session", type=Path)
    p.add_argument("--offline", action="store_true")
    p.add_argument("--budget", type=float, default=0.5, help="stop calling the model after this many dollars")
    p.add_argument("--until", type=int, help="stop after making this area")
    a = p.parse_args()
    a.session.mkdir(parents=True, exist_ok=True)
    key = os.environ.get("OPENROUTER_API_KEY")
    d = Director(a.session.resolve(), Model(key, a.budget) if key and not a.offline else None)
    log("model:", MODEL if d.model else "none, offline")
    d.run(a.until)
    log("finished", json.dumps(d.stats), f"cost ${d.model.spent:.3f}" if d.model else "")


if __name__ == "__main__":
    if len(sys.argv) == 4 and sys.argv[1] == "--playtest":
        playtest(sys.argv[2], sys.argv[3])
    main()
