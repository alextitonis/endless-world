"""Checks the director without calling the model. Usage: python -I check_director.py <new folder>
Makes a session with a hand-written night area, and checks that bad mechanics, maps and models are refused."""
import random, sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).parent))
import director as d

grid = [["."] * d.W for _ in range(d.H)]
for y in range(d.H):
    for x in range(d.W):
        r = ((x - 17) / 1.5) ** 2 + (y - 7) ** 2
        if r < 14:
            grid[y][x] = "~"
        elif r < 24 and (x + y) % 3 == 0:
            grid[y][x] = "g"
for x, y in ((8, 9), (8, 15), (13, 15), (22, 15), (27, 9), (27, 15), (32, 9), (32, 15)):
    grid[y][x] = "#"
for x, y in ((5, 5), (11, 19), (20, 20), (30, 4), (34, 19), (25, 19), (6, 18)):
    grid[y][x] = "T"
for x, y in ((10, 12), (15, 13), (24, 12), (30, 11)):
    grid[y][x] = "*"
NIGHT = """TITLE: Lanternmere
STORY: The firefly led you here, where drowned lamps still burn.
HINT: The lamp keeper follows you. Stand in the water to heal, but not for long.
SAY1: The keeper's cold hand brushes you.
SAY2: The warm water closes your wounds.
SAY3: The lamps flicker.
GROUND: #1d2b33 #2f4a48
SKY: #070b1e #2a3560
SUN: #4a5f96
FOG: 3
GRASS: 3
```models
A
cone 0 0.4 0 0.5 0.8 0.5 #2a2440
ball 0.02 0.85 0 0.24 0.26 0.24 #d8d2c4
cone 0 1.05 0 0.36 0.3 0.36 #2a2440
ball 0.12 0.88 0.05 0.04 0.04 0.04 #ffd070 glow
ball 0.12 0.88 -0.05 0.04 0.04 0.04 #ffd070 glow
box 0.2 0.6 0.2 0.35 0.05 0.05 #2a2440
ball 0.4 0.48 0.2 0.14 0.18 0.14 #ffb347 glow
#
box 0 0.15 0 0.8 0.3 0.8 #4c5566
cylinder 0 1.2 0 0.5 2.0 0.5 #626d80
box 0 2.3 0 0.8 0.2 0.8 #4c5566
T loose
cylinder 0 0.9 0 0.16 1.8 0.16 #3b3442
ball 0 2.0 0 1.5 0.9 1.5 #27515a sway
ball 0.4 1.7 0.3 0.12 0.16 0.12 #7fe8ff glow
~
box 0 0.08 0 1 0.06 1 #1f5f7f water
g loose
cylinder 0 0.25 0 0.03 0.5 0.03 #4c6b4a sway
ball 0 0.52 0 0.13 0.17 0.13 #7fe8ff glow
```
```map
@MAP@
```
```blood
priv fn step(mut w: world.World) {
    if w.a_x < 0 {
        w.a_x = 30
        w.a_y = 18
    }
    if w.area_ticks % 12 == 0 {
        if w.a_x < w.x { w.a_x += 1 } else if w.a_x > w.x { w.a_x -= 1 } else if w.a_y < w.y { w.a_y += 1 } else if w.a_y > w.y { w.a_y -= 1 }
    }
    if w.m0 > 0 { w.m0 -= 1 }
    if w.a_x == w.x && w.a_y == w.y && w.m0 == 0 {
        w.hp -= 2
        w.m0 = 40
        w.say = 1
    }
    if w.tile == '~' && w.area_ticks % 20 == 0 && w.hp < 20 {
        w.hp += 1
        w.say = 2
    }
}
```""".replace("@MAP@", "\n".join(map("".join, grid)))


class Fake:
    spent = 0.0
    replies = [NIGHT.replace("w.a_x = 30", "w.a_q = 30"), NIGHT]

    def ask(self, messages):
        return self.replies.pop(0), {"role": "assistant", "content": "..."}


# Broken maps are always repaired into something that can be crossed.
rnd = random.Random(7)
for _ in range(300):
    rows = d.repair(["".join(rnd.choice("##TT.*~ \té") for _ in range(rnd.randrange(60))) for _ in range(rnd.randrange(40))])
    assert len(rows) == d.H and all(len(r) == d.W for r in rows)
    seen, todo = {(0, d.DOOR)}, [(0, d.DOOR)]
    while todo:
        x, y = todo.pop()
        for q in ((x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)):
            if 0 <= q[0] < d.W and 0 <= q[1] < d.H and q not in seen and d.open_at(rows, *q):
                seen.add(q)
                todo.append(q)
    assert (d.W - 1, d.DOOR) in seen
print("maps ok")

for change, why in (((" glow", " shiny"), "not valid"), (("\ng loose\n", "\nq loose\n"), "no model: g"), (("SKY: #070b1e", "SKY: dark"), "two colors")):
    area, problem = d.read_reply(NIGHT.replace(*change, 1))
    assert area is None and why in problem, problem
print("bad replies refused")

BAD = {"never lets go": "w.hp -= 1\n    w.say = 1", "huge hit": "if w.area_ticks == 50 { w.hp -= 15 }", "too much gold": "w.gold += 500", "crash": "w.m0 = 10 / (w.m0 - w.m0)",
       "invisible": "w.m1 += 1", "wall": "if w.x > 10 { w.x = 10 }\n    w.say = 1", "read-only": "w.tick += 5\n    w.say = 1", "banned": "provide { std.Unsafe } { w.say = 1 }"}


def refuse(item):
    studio = d.Studio(Path(sys.argv[1]).resolve() / ("bad_" + item[0].replace(" ", "_")))
    return item[0], studio.make("priv fn step(mut w: world.World) {\n    " + item[1] + "\n}", d.wild_map(random.Random(2)))


with ThreadPoolExecutor(3) as pool:
    for name, (dll, problem) in pool.map(refuse, BAD.items()):
        print(f"{'REFUSED ' if problem else 'ACCEPTED'} {name}: {str(problem)[:130]!r}")
        assert problem
s = d.Director(Path(sys.argv[1]).resolve(), Fake())
s.publish(0, *s.first())
for n in (1, 2):
    s.publish(n, *(s.invent(1) if n == 1 else s.simple(2, "check")))
assert s.history[1]["title"] == "Lanternmere"
print("all ok")
