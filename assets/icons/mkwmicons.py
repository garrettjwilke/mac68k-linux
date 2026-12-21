#!/usr/bin/env python3
"""
The programs' icons (32x32, 1 bit): the desktop's windows, minimized tiles,
Dock, and the Apps lists. Drawn here, or drawn by hand: ../icons/NAME-tile.png
(or .bmp; 32x32, darker than mid-gray is black; other sizes are fitted to
32x32) takes the place of the one drawn here. Any *-tile.png/.bmp in ../icons
not named here is added automatically as an icon for the program NAME (lower
case), so a new app only needs its tile file. Written, with a mask for each
(what's inside its outline), to microwindows/src/nanox/wmicons.h.

    ./mkwmicons.py            write the header
    ./mkwmicons.py --show     print them as text, to look at
"""
import math
import os
import re
import struct
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))

N = 32


class Icon:
    def __init__(self):
        self.p = [[0] * N for _ in range(N)]

    def set(self, x, y, v=1):
        if 0 <= x < N and 0 <= y < N:
            self.p[y][x] = v

    def hline(self, x0, x1, y, v=1):
        for x in range(x0, x1 + 1):
            self.set(x, y, v)

    def vline(self, x, y0, y1, v=1):
        for y in range(y0, y1 + 1):
            self.set(x, y, v)

    def rect(self, x0, y0, x1, y1, v=1):
        self.hline(x0, x1, y0, v)
        self.hline(x0, x1, y1, v)
        self.vline(x0, y0, y1, v)
        self.vline(x1, y0, y1, v)

    def fill(self, x0, y0, x1, y1, v=1):
        for y in range(y0, y1 + 1):
            self.hline(x0, x1, y, v)

    def line(self, x0, y0, x1, y1, v=1):
        n = max(abs(x1 - x0), abs(y1 - y0), 1)
        for i in range(n + 1):
            self.set(round(x0 + (x1 - x0) * i / n), round(y0 + (y1 - y0) * i / n), v)

    def disc(self, cx, cy, rx, ry=None, v=1):
        ry = rx if ry is None else ry
        for y in range(N):
            for x in range(N):
                if ((x - cx) / rx) ** 2 + ((y - cy) / ry) ** 2 <= 1.0:
                    self.set(x, y, v)

    def ring(self, cx, cy, rx, ry=None, v=1):
        ry = rx if ry is None else ry
        for i in range(720):
            a = i * math.pi / 360
            self.set(round(cx + rx * math.cos(a)), round(cy + ry * math.sin(a)), v)

    def patch(self, x, y, rows):
        for j, r in enumerate(rows):
            for i, c in enumerate(r):
                if c == '#':
                    self.set(x + i, y + j, 1)
                elif c == 'o':
                    self.set(x + i, y + j, 0)


def terminal():
    ic = Icon()
    ic.rect(2, 2, 29, 23)
    ic.rect(3, 3, 28, 22)
    ic.fill(6, 6, 25, 19)
    # a prompt, white on the black screen: ">" and the cursor
    ic.patch(9, 9, ["oo...", ".oo..", "..oo.", ".oo..", "oo..."])
    ic.hline(15, 19, 13, 0)
    ic.hline(15, 19, 14, 0)
    # the stand
    ic.fill(12, 24, 19, 26)
    ic.rect(6, 27, 25, 29)
    return ic


def frogsurf():
    ic = Icon()
    # the head (a thick outline), the eyes on top of it
    ic.disc(16, 20, 14, 9)
    ic.disc(16, 20, 12.6, 7.6, 0)
    for cx in (8, 24):
        ic.disc(cx, 10, 6)
        ic.disc(cx, 10, 4.6, v=0)
        ic.disc(cx, 10.5, 2.2)
    # its smile and nostrils
    for x in range(7, 26):
        ic.set(x, round(21 + 3.2 * math.sin((x - 7) * math.pi / 18)))
    ic.set(13, 17)
    ic.set(19, 17)
    return ic


def nugedit():
    ic = Icon()
    # a page with its corner turned down
    ic.vline(4, 1, 30)
    ic.hline(4, 25, 30)
    ic.vline(25, 8, 30)
    ic.hline(4, 18, 1)
    ic.line(18, 1, 25, 8)
    ic.vline(18, 1, 8)
    ic.hline(18, 25, 8)
    for y in (6, 10, 14, 18, 22):
        ic.hline(7, 15 if y == 6 else 22, y)
    # a pencil across it
    for d in range(3):
        ic.line(12 + d, 27, 28 + d, 11)
    ic.line(11, 29, 12, 26)
    ic.line(11, 29, 14, 28)
    ic.line(27, 10, 31, 14)
    ic.line(28, 10, 31, 13)
    return ic


def nugmon():
    ic = Icon()
    ic.rect(1, 3, 30, 28)
    ic.hline(2, 29, 22)
    # a CPU graph, and "CPU" under it
    heights = [3, 6, 4, 9, 14, 8, 5, 12, 17, 11, 6, 4, 9, 15, 10, 7, 13, 16, 8, 5, 3, 6, 11, 14, 7, 4, 3, 5]
    for i, h in enumerate(heights):
        ic.vline(2 + i, 22 - h, 21)
    ic.patch(4, 23, ["###.###.#.#", "#...#.#.#.#", "#...###.#.#", "#...#...#.#", "###.#...###"])
    return ic


def eyes():
    # two eyes (as the app: a thick outline, a round pupil), looking aside
    ic = Icon()
    for cx in (8.5, 22.5):
        ic.disc(cx, 15.5, 7.5, 13.5)
        ic.disc(cx, 15.5, 5.6, 11.6, v=0)
        ic.disc(cx + 1.5, 18, 2.4)
    return ic


def calculator():
    ic = Icon()
    ic.rect(5, 1, 26, 30)
    ic.rect(6, 2, 25, 29)
    ic.fill(9, 5, 22, 10)
    ic.patch(18, 6, ["ooo", "o.o", "o.o", "o.o"])
    ic.hline(18, 20, 9, 0)
    for r in range(4):
        for c in range(4):
            x, y = 9 + c * 4, 13 + r * 4
            ic.fill(x, y, x + 2, y + 2)
    return ic


def landmine():
    ic = Icon()
    for a in range(8):
        t = a * math.pi / 4
        ic.line(16, 17, round(16 + 14 * math.cos(t)), round(17 + 14 * math.sin(t)))
        ic.line(16, 17, round(16.5 + 14 * math.cos(t)), round(17.5 + 14 * math.sin(t)))
    ic.disc(16, 17, 9)
    ic.fill(11, 12, 13, 14, 0)
    ic.set(12, 15, 0)
    return ic


def doubles():
    ic = Icon()
    ic.rect(2, 2, 29, 29)
    for i in range(1, 4):
        ic.vline(2 + i * 7, 2, 29)
        ic.hline(2, 29, 2 + i * 7)
    digits = {"1": [".#.", "##.", ".#.", ".#.", "###"],
              "2": ["##.", "..#", ".#.", "#..", "###"],
              "4": ["#.#", "#.#", "###", "..#", "..#"],
              "8": ["###", "#.#", "###", "#.#", "###"]}
    for (c, r, d, inv) in [(0, 0, "2", 0), (1, 1, "1", 0), (3, 0, "4", 0), (2, 2, "8", 1),
                           (0, 3, "1", 0), (3, 3, "2", 0)]:
        x, y = 3 + c * 7, 3 + r * 7
        if inv:
            ic.fill(x, y, x + 5, y + 5)
        ic.patch(x + 2, y + 1, [s.replace('#', 'o' if inv else '#').replace('.', '#' if inv else '.') for s in digits[d]])
    return ic


def floppysaver():
    ic = Icon()
    # a 3.5" disk: its outline, the notched corner, the shutter and label
    ic.hline(2, 29, 2)
    ic.vline(2, 2, 29)
    ic.hline(2, 29, 29)
    ic.vline(29, 5, 29)
    ic.line(26, 2, 29, 5)
    ic.fill(9, 2, 23, 11)
    ic.fill(19, 4, 21, 9, 0)
    ic.rect(6, 15, 25, 29)
    for y in (19, 22, 25):
        ic.hline(9, 22, y)
    ic.fill(3, 26, 4, 27)
    return ic


def nuggetinstall():
    ic = Icon()
    # a 3.5" disk (as FloppySaver's, smaller, low right) and an arrow down
    # into it: Nugget Linux going onto a disk
    ic.hline(9, 29, 10)
    ic.vline(9, 10, 30)
    ic.hline(9, 29, 30)
    ic.vline(29, 13, 30)
    ic.line(26, 10, 29, 13)
    ic.fill(14, 10, 24, 16)
    ic.fill(21, 11, 22, 15, 0)
    ic.rect(12, 20, 26, 30)
    for y in (23, 26):
        ic.hline(14, 24, y)
    # the arrow, over the disk's top left, outlined in white
    for y in range(0, 12):
        ic.hline(2, 8, y, 0)
    ic.fill(3, 0, 7, 9, 0)
    ic.fill(4, 0, 6, 8)
    for j in range(5):
        ic.hline(1 + j - 1, 9 - j + 1, 9 + j, 0)
        ic.hline(1 + j, 9 - j, 9 + j)
    return ic


def wallpaper():
    ic = Icon()
    # a framed picture of the desktop: a pattern in it (diamonds), and a
    # little window on it
    ic.rect(2, 4, 29, 27)
    ic.rect(3, 5, 28, 26)
    for y in range(6, 26):
        for x in range(4, 28):
            if (x + y) % 4 == 0 or (x - y) % 4 == 0:
                ic.set(x, y)
    ic.fill(13, 10, 25, 21, 0)
    ic.rect(13, 10, 25, 21)
    ic.hline(13, 25, 12)
    return ic


def solitaire():
    # Solitaire: two cards fanned, a spade on the front one
    ic = Icon()
    ic.fill(3, 2, 19, 25, 0)
    ic.rect(3, 2, 19, 25)              # the back card, behind
    for y in range(4, 24, 2):           # (its back's pattern)
        for x in range(5 + (y // 2) % 2, 18, 2):
            ic.set(x, y)
    ic.fill(11, 6, 28, 30, 0)          # the front card
    ic.rect(11, 6, 28, 30)
    ic.rect(12, 7, 27, 29)
    ic.disc(17, 18, 3.2, 2.8)           # the spade: two lobes, a point, a stem
    ic.disc(22, 18, 3.2, 2.8)
    for i in range(6):
        ic.hline(16 + i // 2, 23 - i // 2, 16 - i)
    ic.vline(19, 19, 24)
    ic.vline(20, 19, 24)
    ic.hline(17, 22, 25)
    return ic


def lisaquest():
    # LisaQuest: a knight's helmet over two crossed swords
    ic = Icon()
    for i in range(22):                 # the swords, corner to corner
        ic.set(4 + i, 5 + i); ic.set(5 + i, 5 + i)
        ic.set(27 - i, 5 + i); ic.set(26 - i, 5 + i)
    ic.fill(3, 22, 9, 24); ic.fill(22, 22, 28, 24)    # their guards
    ic.fill(9, 8, 22, 21, 0)            # (the helmet's ground)
    ic.disc(15.5, 13, 6.5, 6.5)         # the helmet
    ic.fill(9, 13, 22, 21)
    ic.fill(11, 13, 20, 14, 0)          # its visor's slit
    ic.fill(15, 15, 16, 20, 0)          # its nose guard's edges
    ic.set(15, 15); ic.set(16, 15)
    ic.fill(14, 4, 17, 7)               # its crest
    return ic


def bubbles():
    # Bubbles: a cluster of bubbles hanging from the ceiling, the launcher's arrow
    ic = Icon()
    ic.hline(0, 31, 0)                  # the ceiling
    def bubble(cx, cy, kind):
        ic.disc(cx, cy, 4.4)
        ic.disc(cx, cy, 3.4, v=0)
        for y in range(int(cy) - 4, int(cy) + 5):
            for x in range(int(cx) - 4, int(cx) + 5):
                if ((x - cx) ** 2 + (y - cy) ** 2) <= 3.4 ** 2:
                    if kind == 0 or (kind == 2 and (x + y) % 2) or (kind == 3 and y % 2):
                        ic.set(x, y)
        if kind == 0:                   # a highlight
            ic.set(int(cx) - 1, int(cy) - 2, 0); ic.set(int(cx) - 2, int(cy) - 1, 0)
        if kind == 1:
            ic.disc(cx, cy, 1.2)
    bubble(5.5, 6, 0); bubble(15.5, 6, 1); bubble(25.5, 6, 2)
    bubble(10.5, 15, 3); bubble(20.5, 15, 0)
    ic.fill(15, 23, 16, 31)             # the arrow, up
    for i, y in enumerate(range(19, 23)):
        ic.hline(15 - i, 16 + i, y)
    return ic


def chuckapuck():
    # Chuck-a-Puck: the table in perspective, its far goal, the puck and a
    # paddle
    ic = Icon()
    ic.line(9, 3, 22, 3)                # the far end
    ic.line(9, 3, 1, 29)                # the sides
    ic.line(22, 3, 30, 29)
    ic.line(1, 29, 30, 29)              # the near end
    ic.hline(13, 18, 3, 0)              # the far goal (a gap)
    for x in range(6, 26, 3):           # the middle line, dashed
        ic.hline(x, x + 1, 13)
    ic.disc(17.5, 9, 2.4, 1.4)          # the puck
    ic.disc(12, 22, 5, 3)               # your paddle: a ring, a knob
    ic.disc(12, 22, 3.6, 1.8, v=0)
    ic.disc(12, 22, 1.4, 0.8)
    return ic


def nugirc():
    # NugIRC: two speech balloons, one behind the other -- talk
    ic = Icon()
    def outline(x0, y0, x1, y1):
        ic.hline(x0 + 2, x1 - 2, y0); ic.hline(x0 + 2, x1 - 2, y1)
        ic.vline(x0, y0 + 2, y1 - 2); ic.vline(x1, y0 + 2, y1 - 2)
        ic.set(x0 + 1, y0 + 1); ic.set(x1 - 1, y0 + 1)
        ic.set(x0 + 1, y1 - 1); ic.set(x1 - 1, y1 - 1)
    # behind: black, its tail down at the left
    ic.fill(2, 3, 19, 12); ic.fill(1, 4, 20, 11); outline(1, 2, 20, 13)
    for i, y in enumerate(range(14, 18)):
        ic.hline(4, 7 - i, y)
    # in front: white, its tail down at the right
    ic.fill(10, 11, 30, 25, 0)
    outline(11, 12, 30, 24)
    ic.hline(24, 26, 24, 0)
    ic.line(23, 24, 27, 28); ic.line(27, 24, 27, 28)
    for y in (16, 19):                                  # its words
        ic.hline(15, 26, y)
    ic.hline(15, 21, 22)
    return ic


def nugmud():
    # NugMUD: a castle's tower -- battlements, a window, an arched door
    ic = Icon()
    for x0 in (7, 14, 21):                              # the battlements
        ic.rect(x0, 3, x0 + 3, 7)
    ic.hline(7, 24, 8)
    ic.rect(9, 8, 22, 29)                               # the tower
    ic.fill(15, 13, 16, 17)                             # a window
    ic.fill(13, 23, 18, 29)                             # the door, arched
    ic.hline(14, 17, 22)
    ic.hline(2, 29, 29)                                 # the ground
    return ic


def facets():
    # Facets: a cut gem -- its table, its crown's facets, its point
    ic = Icon()
    ic.line(9, 6, 22, 6)                # the table (the flat top)
    ic.line(9, 6, 3, 13)                # the crown's sides
    ic.line(22, 6, 28, 13)
    ic.line(3, 13, 28, 13)              # the girdle
    ic.line(3, 13, 15, 28)              # the pavilion, to the point
    ic.line(28, 13, 15, 28)
    ic.line(9, 6, 12, 13)               # facets
    ic.line(15, 6, 12, 13)
    ic.line(15, 6, 19, 13)
    ic.line(22, 6, 19, 13)
    ic.line(12, 13, 15, 28)
    ic.line(19, 13, 15, 28)
    for y in range(7, 13):              # the left facet shaded
        for x in range(4, 12):
            if (x + y) % 2 == 0 and x >= 9 - (y - 6) * 6 // 7 and x <= 9 + (y - 6) * 3 // 7:
                ic.set(x, y)
    return ic


def bricks():
    # Bricks: a wall, a ball, a paddle
    ic = Icon()
    ic.rect(1, 1, 30, 30)
    for row in range(3):
        y = 4 + row * 4
        off = 0 if row % 2 == 0 else 4
        for x in range(3 - off, 29, 8):
            x0, x1 = max(x, 3), min(x + 6, 28)
            if x1 > x0 and not (row == 2 and x0 > 18):
                ic.fill(x0, y, x1, y + 2)
    ic.disc(20, 19, 1.6)                # the ball
    ic.fill(9, 26, 20, 27)              # the paddle
    return ic


def paint():
    # Scribble, the paint program: a picture (a hill, a sun) and a brush
    # across its corner
    ic = Icon()
    ic.rect(1, 3, 25, 25)
    ic.rect(2, 4, 24, 24)
    for x in range(3, 24):      # the hill
        y = round(19 - 6 * math.sin((x - 3) / 21 * math.pi))
        ic.vline(x, y, 23)
    ic.disc(19, 9, 2.6)         # the sun
    # the brush: its handle down to its tip, at the bottom right
    for i in range(11):
        x, y = 30 - i, 15 + i
        ic.set(x, y)
        ic.set(x - 1, y)
        ic.set(x, y + 1)
    ic.fill(17, 26, 20, 29)     # the bristles
    ic.set(16, 30)
    ic.set(17, 30)
    ic.set(16, 31)
    return ic


# ---- the games' icons, from their own art (userland/nugapp's headers) ----

APPS_DIR = os.path.join(HERE, "..", "..", "src", "apps")


def _find_app_file(path):
    for d in sorted(os.listdir(APPS_DIR)):
        cand = os.path.join(APPS_DIR, d, path)
        if os.path.exists(cand):
            return cand
    raise FileNotFoundError(path)


def c_numbers(path, name):
    """the numbers in the C array called name, in order"""
    import re
    src = open(_find_app_file(path)).read()
    i = src.index(name + "[")
    body = src[src.index("{", i):src.index("};", i)]
    body = re.sub(r"/\*.*?\*/", "", body, flags=re.S)	# (not a comment's numbers)
    return [int(v, 0) for v in re.findall(r"0x[0-9a-fA-F]+|\b\d+\b", body)]


def c_frame(path, table, frame):
    """a frame table's row for frame (its comment's name): its numbers"""
    import re
    src = open(_find_app_file(path)).read()
    i = src.index(table + "[")
    m = re.search(r"\{([^}]*)\},\s*/\* %s \*/" % frame, src[i:])
    return [int(v) for v in m.group(1).split(",")]


DITHER = [lambda x, y: 0, lambda x, y: (x & 1) == 0 and (y & 1) == 0,
          lambda x, y: (x + y) & 1 == 0, lambda x, y: 1]


def actionguy():
    # Super Action Guy: the guy himself, standing (his tile, twice its size)
    ic = Icon()
    t = c_numbers("agart.h", "tiles")
    k = c_numbers("agart.h", "tix")[260]        # (its place: only the tiles used are kept)
    for r in range(16):
        w = t[k * 16 + r]
        for c in range(16):
            if w >> (15 - c) & 1:
                ic.fill(2 * c, 2 * r, 2 * c + 1, 2 * r + 1)
    return ic


def moof():
    # Legend of Moof: Moof, the famous dog wizard (his picture, twice its size)
    ic = Icon()
    names = open(_find_app_file("moof_art.h")).read()
    ox, oy, w, h, off = c_frame("moof_art.h", "qa_frame", "MOOF")
    pix = c_numbers("moof_art.h", "qa_pix")
    bw, mw = (w + 3) // 4, (w + 7) // 8
    x0, y0 = (32 - 2 * w) // 2, (32 - 2 * h) // 2
    for y in range(h):
        for x in range(w):
            m = pix[off + h * bw + y * mw + x // 8] >> (7 - x % 8) & 1
            sh = pix[off + y * bw + x // 4] >> (2 * (3 - x % 4)) & 3
            if not m:
                continue
            for dy in (0, 1):
                for dx in (0, 1):
                    X, Y = x0 + 2 * x + dx, y0 + 2 * y + dy
                    ic.set(X, Y, 1 if DITHER[sh](X, Y) else 0)
    return ic


def borrowcar():
    # Great Borrow Car 6: the police car (on loan), from above, at an angle
    # -- the first game's (a CC0 car sheet's), kept here as its pixels: the
    # game now is the city's, whose art isn't in the tree
    ic = Icon()
    rows = (
        "...................###..........",
        "................#######.........",
        "...............#########........",
        "..............###.#..####.......",
        ".............###..##..####......",
        "..............#.#..##..####.....",
        ".............#.###..##..####....",
        "............#.#####..##..####...",
        "...........#.##.####..##..####..",
        "..........#.#....####..##..###..",
        ".........#.#......####..##.###..",
        "........#.#..##....####..####...",
        ".....###.##..###....####...##...",
        "....###.##....##.....####.###...",
        "...###..#.......##....##.###....",
        "...##..###......###..##.###.....",
        "...####.###......##..#.#.#......",
        "..######.###........#.#.........",
        "..#######.###......#.#..........",
        "..########.###...##.#...........",
        "...########.###.##.#............",
        "....########.####.#.............",
        ".....########.#..#..............",
        "......########..##..............",
        ".......#######.###..............",
        "........#########...............",
        ".........#######................",
        "..........###...................")
    for y, r in enumerate(rows):
        for x, c in enumerate(r):
            if c == "#":
                ic.set(x, y + 2)
    return ic


def timeguy():
    # Time Guy 3D: down a corridor (its walls in perspective), the pistol
    ic = Icon()
    ic.rect(0, 2, 31, 29)                       # the view
    ic.rect(11, 10, 20, 19)                     # the corridor's far end
    ic.line(0, 2, 11, 10); ic.line(31, 2, 20, 10)
    ic.line(0, 29, 11, 19); ic.line(31, 29, 20, 19)
    for y in range(20, 29):                     # the floor: gray
        for x in range(1, 31):
            if (x + y) & 1 and x >= 11 - (y - 19) * 11 // 10 and x <= 20 + (y - 19) * 11 // 10:
                ic.set(x, y)
    ic.fill(12, 17, 19, 28, 0)                  # (the pistol's ground: white round it)
    ic.fill(15, 18, 16, 23)                     # the pistol: its barrel, its sight
    ic.set(15, 17, 0)
    ic.fill(13, 23, 18, 28)                     # its body and grip
    ic.fill(14, 25, 17, 26, 0)                  # (a glint on it)
    ic.hline(13, 18, 25)
    return ic


def doom():
    # DOOM (its launcher): the word, white on black, dripping -- the user's
    # pixel art (2026-12-10), cell for cell: a black band, the letters in it
    ic = Icon()
    ic.fill(0, 7, 31, 23)
    word = [                                    # (columns 3..28, rows 10..20)
        "#####.#####.#####.###..###",
        "##.##.##.##.##.##.########",
        "##.##.##.##.##.##.########",
        "##.##.##.##.##.##.##.##.##",
        "##.##.##.##.##.##.##.##.##",
        "##.##.##.##.##.##.##.##.##",
        "####..#####.#####.##.##.##",
        "###...####..####..##.##.##",
        "##.....##....##...#..##.##",
        "#.....................#.##",
        "#.......................##",
    ]
    for r, row in enumerate(word):
        for c, ch in enumerate(row):
            if ch == "#":
                ic.set(3 + c, 10 + r, 0)
    return ic


def gbemu():
    # GB Emu: a handheld, upright -- its screen (a hill, the sun), the pad,
    # A and B on a slant, select and start, the speaker's slots, its
    # bottom right corner rounded off
    ic = Icon()
    ic.hline(6, 25, 0)
    ic.vline(6, 0, 31)
    ic.vline(25, 0, 25)
    for x, y in ((24, 26), (23, 27), (22, 28), (21, 29), (20, 30)):
        ic.set(x, y)
    ic.hline(6, 19, 31)
    inside = [                  # (x 7..24: the screen, its bezel, the controls)
        "..................",   # 1
        ".################.",   # 2
        ".##............##.",   # 3
        ".##........##..##.",   # 4  (the sun)
        ".##.......####.##.",   # 5
        ".##........##..##.",   # 6
        ".##............##.",   # 7
        ".##....#.......##.",   # 8  (a hill)
        ".##...###......##.",   # 9
        ".##..#####.....##.",   # 10
        ".##.#######....##.",   # 11
        ".################.",   # 12
        ".################.",   # 13
        "..................",   # 14
        "..................",   # 15
        "..................",   # 16
        "...##........##...",   # 17 (the pad; A)
        "...##.......####..",   # 18
        ".######.....####..",   # 19
        ".######..##..##...",   # 20 (B)
        "...##...####......",   # 21
        "...##...####......",   # 22
        ".........##.......",   # 23
        "..................",   # 24
        "..................",   # 25
        "....##..##........",   # 26 (select, start)
        "..........#..#....",   # 27 (the speaker)
        ".........#..#.....",   # 28
        "........#..#......",   # 29
    ]
    for j, row in enumerate(inside):
        for i, c in enumerate(row):
            if c == '#':
                ic.set(7 + i, 1 + j)
    return ic


def folder():
    # as the file manager draws a folder (nxfiles.c, make_icons): Lisa
    # style, a plain body, a rounded tab on its top edge
    ic = Icon()
    ic.rect(0, 9, 31, 27)
    ic.hline(4, 11, 6)
    ic.hline(2, 3, 7)
    ic.hline(12, 13, 7)
    ic.hline(1, 2, 8)
    ic.hline(13, 14, 8)
    return ic


def network():
    # two computers and the cable between them
    ic = Icon()
    for x0 in (1, 18):
        ic.rect(x0, 4, x0 + 12, 15)
        ic.rect(x0 + 2, 6, x0 + 10, 12)
        ic.fill(x0 + 4, 16, x0 + 8, 17)
        ic.rect(x0 - 1, 18, x0 + 13, 20)
    ic.vline(7, 21, 26)
    ic.vline(24, 21, 26)
    ic.hline(7, 24, 26)
    ic.fill(14, 25, 17, 28)
    return ic


def settings():
    # three sliders, as a control panel's
    ic = Icon()
    ic.rect(2, 2, 29, 29)
    for x, k in ((8, 9), (16, 19), (24, 13)):
        ic.vline(x, 6, 25)
        ic.fill(x - 3, k - 2, x + 3, k + 2)
        ic.fill(x - 2, k - 1, x + 2, k + 1, 0)
        ic.hline(x - 2, x + 2, k)
    return ic


def generic():
    ic = Icon()
    # any other program: a window (its title bar, close box, contents)
    ic.rect(2, 4, 29, 27)
    ic.rect(3, 5, 28, 26)
    ic.hline(4, 27, 11)
    for y in (6, 8, 10):
        ic.hline(11, 26, y)
    ic.rect(5, 6, 9, 10)
    ic.hline(5, 9, 6)
    return ic


def png_grid(path):
    """PNG -> (w, h, black[y][x]): anything darker than mid-gray is black,
    transparent pixels are white."""
    d = open(path, 'rb').read()
    assert d[:8] == b'\x89PNG\r\n\x1a\n', path
    i, idat, plte, trns = 8, b'', None, b''
    while i < len(d):
        n, t = struct.unpack('>I4s', d[i:i + 8])
        c = d[i + 8:i + 8 + n]
        if t == b'IHDR':
            w, h, bd, ct, _, _, il = struct.unpack('>IIBBBBB', c)
        elif t == b'PLTE':
            plte = c
        elif t == b'tRNS':
            trns = c
        elif t == b'IDAT':
            idat += c
        elif t == b'IEND':
            break
        i += 12 + n
    assert il == 0, "%s: not interlaced" % path
    chans = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[ct]
    bpp = max(1, chans * bd // 8)
    stride = (w * chans * bd + 7) // 8
    raw = zlib.decompress(idat)
    prev = bytearray(stride)
    out = []
    for y in range(h):
        f = raw[y * (stride + 1)]
        r = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for x in range(stride):
            a = r[x - bpp] if x >= bpp else 0
            b = prev[x]
            c = prev[x - bpp] if x >= bpp else 0
            if f == 1:
                r[x] = (r[x] + a) & 255
            elif f == 2:
                r[x] = (r[x] + b) & 255
            elif f == 3:
                r[x] = (r[x] + (a + b) // 2) & 255
            elif f == 4:
                pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                r[x] = (r[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        prev = r
        row = []
        for x in range(w):
            def sample(k):	# channel k of pixel x, scaled to 0..255
                if bd == 8:
                    return r[x * chans + k]
                if bd == 16:
                    return r[(x * chans + k) * 2]
                bit = (x * chans + k) * bd
                v = (r[bit // 8] >> (8 - bd - bit % 8)) & ((1 << bd) - 1)
                return v * 255 // ((1 << bd) - 1)
            alpha = 255
            if ct == 3:
                idx = sample(0) * ((1 << bd) - 1) // 255
                lum = sum(plte[idx * 3:idx * 3 + 3]) // 3
                alpha = trns[idx] if idx < len(trns) else 255
            elif ct in (2, 6):
                lum = (sample(0) + sample(1) + sample(2)) // 3
                if ct == 6:
                    alpha = sample(chans - 1)
            else:
                lum = sample(0)
                if ct == 4:
                    alpha = sample(chans - 1)
            row.append(alpha >= 128 and lum < 128)
        out.append(row)
    return w, h, out


def bmp_grid(path):
    """Windows BMP (uncompressed 1, 4, 8, 16, 24 or 32 bit) -> the same."""
    d = open(path, 'rb').read()
    assert d[:2] == b'BM' and len(d) >= 54, "%s: not a BMP" % path
    off = struct.unpack_from('<I', d, 10)[0]
    dib = struct.unpack_from('<I', d, 14)[0]
    assert dib >= 40, "%s: unsupported BMP header" % path
    w, h, _, bpp, comp = struct.unpack_from('<iiHHI', d, 18)
    top_down = h < 0
    h = abs(h)
    assert w > 0 and h > 0, "%s: empty BMP" % path
    assert comp == 0 or (comp == 3 and bpp == 32), "%s: compressed BMP not supported" % path
    masks = struct.unpack_from('<IIII', d, 54) if comp == 3 else None
    stride = ((w * bpp + 31) // 32) * 4
    pal = []
    if bpp <= 8:
        colors = struct.unpack_from('<I', d, 46)[0]
        p = 14 + dib
        for i in range(colors or 1 << bpp):
            b, g, r = d[p + i * 4:p + i * 4 + 3]
            pal.append((r + g + b) // 3)

    def unmask(v, m):
        if not m:
            return 0
        shift = (m & -m).bit_length() - 1
        return ((v & m) >> shift) * 255 // (m >> shift)

    out = []
    for y in range(h):
        rowb = d[off + (y if top_down else h - 1 - y) * stride:]
        row = []
        for x in range(w):
            alpha, lum = 255, 0
            if bpp == 1:
                lum = pal[(rowb[x >> 3] >> (7 - (x & 7))) & 1]
            elif bpp == 4:
                v = rowb[x >> 1]
                lum = pal[v >> 4 if x % 2 == 0 else v & 15]
            elif bpp == 8:
                lum = pal[rowb[x]]
            elif bpp == 16:
                v = struct.unpack_from('<H', rowb, x * 2)[0]
                if masks:
                    lum = sum(unmask(v, masks[k]) for k in range(3)) // 3
                else:
                    lum = (((v >> 10) & 31) * 255 // 31 + ((v >> 5) & 31) * 255 // 31 +
                           (v & 31) * 255 // 31) // 3
            elif bpp == 24:
                b, g, r = rowb[x * 3:x * 3 + 3]
                lum = (r + g + b) // 3
            elif bpp == 32:
                v = struct.unpack_from('<I', rowb, x * 4)[0]
                if masks:
                    lum = sum(unmask(v, masks[k]) for k in range(3)) // 3
                    if masks[3]:
                        alpha = unmask(v, masks[3])
                else:
                    b, g, r = rowb[x * 4:x * 4 + 3]
                    lum = (r + g + b) // 3
            else:
                raise AssertionError("%s: %d-bit BMP not supported" % (path, bpp))
            row.append(alpha >= 128 and lum < 128)
        out.append(row)
    return w, h, out


def read_image(path):
    """a PNG or BMP as a 32x32 Icon (darker than mid-gray is black;
    other sizes are fitted to 32x32)"""
    d = open(path, 'rb').read(8)
    if d[:8] == b'\x89PNG\r\n\x1a\n':
        w, h, black = png_grid(path)
    elif d[:2] == b'BM':
        w, h, black = bmp_grid(path)
    else:
        raise AssertionError("%s: not a PNG or BMP" % path)
    ic = Icon()
    if (w, h) == (N, N):
        for y in range(N):
            for x in range(N):
                if black[y][x]:
                    ic.set(x, y)
        return ic
    scale = min(N / w, N / h)
    tw, th = max(1, min(N, round(w * scale))), max(1, min(N, round(h * scale)))
    ox, oy = (N - tw) // 2, (N - th) // 2
    for y in range(th):
        sy = min(h - 1, int((y + 0.5) * h / th))
        for x in range(tw):
            sx = min(w - 1, int((x + 0.5) * w / tw))
            if black[sy][sx]:
                ic.set(ox + x, oy + y)
    return ic


def mask_of(ic):
    """what's inside the icon's outline: all but the white reached from
    the edges"""
    out = [[0] * N for _ in range(N)]
    todo = [(x, y) for x in range(N) for y in (0, N - 1)] + \
           [(x, y) for y in range(N) for x in (0, N - 1)]
    while todo:
        x, y = todo.pop()
        if 0 <= x < N and 0 <= y < N and not out[y][x] and not ic.p[y][x]:
            out[y][x] = 1
            todo += [(x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)]
    m = Icon()
    m.p = [[1 - out[y][x] for x in range(N)] for y in range(N)]
    return m


ICONS = [
    ("GENERIC", generic), ("TERMINAL", terminal), ("FROGSURF", frogsurf),
    ("NUGEDIT", nugedit), ("NUGMON", nugmon), ("EYES", eyes),
    ("CALCULATOR", calculator), ("LANDMINE", landmine), ("DOUBLES", doubles),
    ("FLOPPYSAVER", floppysaver), ("FOLDER", folder), ("NETWORK", network),
    ("SETTINGS", settings), ("ABOUT", generic), ("NUGGETINSTALL", nuggetinstall),
    ("WALLPAPER", wallpaper), ("PAINT", paint), ("SOLITAIRE", solitaire), ("BRICKS", bricks), ("FACETS", facets), ("LISAQUEST", lisaquest), ("BUBBLES", bubbles),
    ("CHUCKAPUCK", chuckapuck), ("NUGIRC", nugirc), ("NUGMUD", nugmud),
    ("ACTIONGUY", actionguy), ("TIMEGUY", timeguy), ("MOOF", moof), ("BORROWCAR", borrowcar),
    ("DOOM", doom), ("GBEMU", gbemu),
]


# the file manager's names for the programs (its Apps folder, /bin), lower
# case: their icons
NAMES = [
    ("terminal", "TERMINAL"), ("nugterm", "TERMINAL"), ("nxterm", "TERMINAL"), ("frogsurf", "FROGSURF"),
    ("nugedit", "NUGEDIT"), ("nugmon", "NUGMON"), ("eyes", "EYES"),
    ("xeyes", "EYES"), ("calculator", "CALCULATOR"), ("nxcalc", "CALCULATOR"),
    ("landmine", "LANDMINE"), ("nxmine", "LANDMINE"), ("doubles", "DOUBLES"),
    ("nxdoubles", "DOUBLES"), ("floppysaver", "FLOPPYSAVER"),
    ("network", "NETWORK"), ("settings", "SETTINGS"), ("about", "ABOUT"),
    ("nuginstall", "NUGGETINSTALL"), ("nuggetinstall", "NUGGETINSTALL"),
    ("wallpaper", "WALLPAPER"), ("scribble", "PAINT"), ("solitaire", "SOLITAIRE"), ("bricks", "BRICKS"), ("facets", "FACETS"), ("lisaquest", "LISAQUEST"), ("bubbles", "BUBBLES"),
    ("chuck-a-puck", "CHUCKAPUCK"), ("nugirc", "NUGIRC"), ("nugmud", "NUGMUD"),
    ("super action guy", "ACTIONGUY"), ("time guy 3d", "TIMEGUY"), ("legend of moof", "MOOF"),
    ("great borrow car 6", "BORROWCAR"), ("doom", "DOOM"),
    ("gb emu", "GBEMU"),
]


def words(ic):
    out = []
    for row in ic.p:
        for half in (row[:16], row[16:]):
            w = 0
            for v in half:
                w = w << 1 | v
            out.append("0x%04x" % w)
    return out


def table(name, made):
    out = ["static const GR_BITMAP %s[WMI_COUNT][64] = {" % name]
    for n, ic in made:
        w = words(ic)
        out.append("\t{\t/* %s */" % n)
        for i in range(0, 64, 8):
            out.append("\t\t" + ", ".join(w[i:i + 8]) + ",")
        out.append("\t},")
    return out + ["};", ""]


TILE_RE = re.compile(r'^(.+)-tile\.(png|bmp)$', re.I)


def tile_path(base):
    base = base.lower()
    for ext in ('.png', '.bmp'):
        p = os.path.join(HERE, base + "-tile" + ext)
        if os.path.exists(p):
            return p
    return None


def extra_tiles(taken):
    """icons/NAME-tile.png or .bmp for any other program: an icon of its
    own, and the program NAME -> it (so future apps need only drop a file)"""
    found = {}
    d = HERE
    for fn in sorted(os.listdir(d)):
        m = TILE_RE.match(fn)
        if not m:
            continue
        base = m.group(1).lower()
        if base.upper() in taken:
            continue
        is_png = fn.lower().endswith('.png')
        if base not in found or is_png:		# (.png wins over .bmp)
            found[base] = (os.path.join(d, fn), is_png)
    extra, used = [], set(taken)
    for base in sorted(found):
        s = re.sub(r'[^A-Za-z0-9]', '_', base).upper()
        if not s or s[0].isdigit():
            s = 'APP_' + s
        ident, k = s, 2
        while ident in used or ident == 'COUNT':
            ident = '%s_%d' % (s, k)
            k += 1
        used.add(ident)
        extra.append((ident, base, found[base][0]))
    return extra


def main():
    extra = extra_tiles({n for n, _ in ICONS} | {n for n, _ in NAMES})
    made = []
    for name, fn in ICONS:
        p = tile_path(name)
        made.append((name, read_image(p) if p else fn()))
    for ident, _, path in extra:
        made.append((ident, read_image(path)))
    if "--show" in sys.argv:
        for name, ic in made:
            print(name)
            for row in ic.p:
                print("".join("#" if v else "." for v in row))
            print()
        return
    names = list(NAMES) + [(base, ident) for ident, base, _ in extra]
    out = [
        "/* the programs' icons, 32x32, and their masks: made by desktop/mkwmicons.py",
        " * (from icons/NAME-tile.png or .bmp, where there's one) */",
        "enum {",
    ]
    out += ["\tWMI_%s," % name for name, _ in made]
    out += ["\tWMI_COUNT", "};", ""]
    out += table("wm_icons", made)
    out += table("wm_masks", [(n, mask_of(ic)) for n, ic in made])
    out += ["/* the programs, by name (lower case): their icons */",
            "static const struct { const char *name; unsigned char icon; } wm_icon_names[] = {"]
    out += ['\t{ "%s", WMI_%s },' % nm for nm in names]
    out += ["};"]
    out_dir = os.path.join(HERE, "..", "..", "build", "sdk", "include")
    for i, a in enumerate(sys.argv[1:], 1):
        if a == "--out" and i + 1 < len(sys.argv):
            out_dir = sys.argv[i + 1]
    os.makedirs(out_dir, exist_ok=True)
    with open(os.path.join(out_dir, "wmicons.h"), "w") as f:
        f.write("\n".join(out) + "\n")
    # the About box's picture: assets/icons/actionretro-logo.png, 64x64
    logo = os.path.join(HERE, "actionretro-logo.png")
    if os.path.exists(logo):
        global N
        N = 64
        ic = read_image(logo)
        N = 32
        w = []
        for row in ic.p:
            for q in range(4):
                v = 0
                for b in row[q * 16:q * 16 + 16]:
                    v = v << 1 | b
                w.append("0x%04x" % v)
        lines = ["/* the About box's picture, 64x64: made by assets/icons/mkwmicons.py from",
                 " * assets/icons/actionretro-logo.png */",
                 "static const GR_BITMAP about_logo[64 * 4] = {"]
        for i in range(0, len(w), 8):
            lines.append("\t" + ", ".join(w[i:i + 8]) + ",")
        lines.append("};")
        with open(os.path.join(out_dir, "aboutlogo.h"), "w") as f:
            f.write("\n".join(lines) + "\n")


main()
