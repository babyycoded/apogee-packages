#!/usr/bin/python3
"""Draws the two pictures the effects need: bee.png for Swarm, construction.png for Construction.

Hyprimate's code is Apache-2.0, its artwork is not licensed, so Apogee draws its own. GPL-3.0-or-later.
The builder takes the ready PNG files; run this only to change them:  python make-art.py
Construction parts are joined at the anchors from src/window/construction/ConstructionArt.hpp.
"""
import math, pathlib
import cairo
from PIL import Image

HERE = pathlib.Path(__file__).parent
INK, WHITE, SNOW, STEEL = "#141820", "#ffffff", "#d9dee8", "#8d97a8"
BLUE, DEEP, NAVY, AMBER, SKIN, WOOD = "#0051ff", "#0039b8", "#1f2f52", "#ffb020", "#e3a57c", "#c08a52"


def rgb(c): return [int(c[i:i + 2], 16) / 255 for i in (1, 3, 5)]


def save(surface, name):
    w, h = surface.get_width(), surface.get_height()
    Image.frombuffer("RGBa", (w, h), bytes(surface.get_data()), "raw", "BGRa", surface.get_stride(), 1).convert("RGBA").save(HERE / name, optimize=True)


# ---------------------------------------------------------------- bee: 4 x 2 frames of one wing beat, head up, a plain silhouette
def bee(c, beat):
    def blob(x, y, rx, ry, turn=0.0):
        c.save(); c.translate(x, y); c.rotate(turn); c.scale(rx, ry); c.arc(0, 0, 1, 0, 2 * math.pi); c.restore(); c.fill()
    def line(width, *points):
        c.set_line_width(width); c.move_to(*points[0]); c.curve_to(*points[1], *points[2], *points[3]); c.stroke()
    c.set_source_rgb(0, 0, 0); c.set_line_cap(cairo.LINE_CAP_ROUND)
    blob(0, -98, 40, 32); blob(0, -38, 56, 52)                                     # head, thorax
    c.move_to(-62, 28); c.curve_to(-78, 92, -40, 158, 0, 190); c.curve_to(40, 158, 78, 92, 62, 28)
    c.curve_to(46, -14, -46, -14, -62, 28); c.fill()                               # abdomen, down to the sting
    for s in (-1, 1):
        line(10, (s * 14, -120), (s * 18, -150), (s * 36, -168), (s * 60, -172))   # antennae
        line(12, (s * 44, -56), (s * 78, -86), (s * 84, -108), (s * 78, -134))     # front legs
        line(12, (s * 50, 30), (s * 92, 66), (s * 100, 92), (s * 94, 132))         # back legs
        for x, y, long, wide, rest, swing in ((38, -52, 172, 43, -.30, .34), (42, -14, 126, 33, .30, .26)):
            a = rest + swing * beat                                                # fore and hind wing
            c.save(); c.translate(s * x, y); c.scale(s, 1); c.rotate(a); blob(long / 2, 0, long / 2, wide); c.restore()


def swarm():
    size = 444
    sheet = cairo.ImageSurface(cairo.FORMAT_ARGB32, size * 4, size * 2)
    for i in range(8):
        c = cairo.Context(sheet); c.translate(size * (i % 4 + .5), size * (i // 4 + .5)); c.scale(.98, .98)
        bee(c, math.cos(2 * math.pi * i / 8))
    save(sheet, "bee.png")


# ---------------------------------------------------------------- construction: 8 x 4 cells of 64 texels, the middle 56 x 56 are used
class Cell:
    def __init__(self, sheet, col, row):
        self.c = cairo.Context(sheet); self.c.rectangle(col * 64 + 4, row * 64 + 4, 56, 56); self.c.clip(); self.c.translate(col * 64, row * 64)
        self.c.set_line_join(cairo.LINE_JOIN_ROUND); self.c.set_line_cap(cairo.LINE_CAP_ROUND)

    def paint(self, fill, edge=2.6):
        if edge: self.c.set_source_rgb(*rgb(INK)); self.c.set_line_width(edge * 2); self.c.stroke_preserve()
        self.c.set_source_rgb(*rgb(fill)); self.c.fill()

    def poly(self, fill, *points, edge=2.6):
        for p in points: self.c.line_to(*p)
        self.c.close_path(); self.paint(fill, edge)

    def box(self, fill, x, y, w, h, r=3, edge=2.6):
        for px, py, a in ((x + w - r, y + r, -90), (x + w - r, y + h - r, 0), (x + r, y + h - r, 90), (x + r, y + r, 180)):
            self.c.arc(px, py, r, math.radians(a), math.radians(a + 90))
        self.c.close_path(); self.paint(fill, edge)

    def disc(self, fill, x, y, r, edge=2.6): self.c.new_sub_path(); self.c.arc(x, y, r, 0, 2 * math.pi); self.paint(fill, edge)

    def line(self, color, width, *points):
        for p in points: self.c.line_to(*p)
        self.c.set_source_rgb(*rgb(color)); self.c.set_line_width(width); self.c.stroke()

    def limb(self, fill, a, b, width, cuff=None):
        self.line(INK, width + 5.2, a, b); self.line(fill, width, a, b)
        if cuff: self.line(cuff, width, (b[0], b[1] - 7), (b[0], b[1] - 5))

    def shadow(self, color, core, alpha):
        g = cairo.RadialGradient(32, 32, 0, 32, 32, 27); r = rgb(color)
        for stop, a in ((0, alpha), (core, alpha), ((1 + core) / 2, alpha * .42), (1, 0)): g.add_color_stop_rgba(stop, *r, a)
        self.c.set_source(g); self.c.paint()


def construction():
    sheet = cairo.ImageSurface(cairo.FORMAT_ARGB32, 512, 256)
    cell = lambda col, row: Cell(sheet, col, row)
    p = cell(0, 0)                                                                 # head, looks right
    p.limb(SKIN, (34, 44), (34, 53), 9); p.disc(SKIN, 35, 36, 13)
    p.disc(INK, 43, 36, 1.9, 0); p.line(INK, 1.8, (40, 43), (45, 42))
    p.c.arc(32, 28, 18, math.pi, 2 * math.pi); p.c.close_path(); p.paint(WHITE)
    p.box(WHITE, 11, 26, 45, 5, 2.4); p.box(BLUE, 28, 11, 8, 15, 2, 0); p.disc(BLUE, 27, 38, 4.6, 2)
    p = cell(1, 0)                                                                 # torso
    p.box(BLUE, 17, 11, 26, 45, 9); p.box(AMBER, 20, 13, 6, 26, 2, 0); p.box(AMBER, 34, 13, 6, 26, 2, 0)
    p.box(SNOW, 18, 33, 24, 5, 1, 0); p.box(INK, 17, 45, 26, 4, 1, 0)
    for (col, row), fill, width, a, b, cuff in (
            ((2, 0), BLUE, 14, (31, 18), (32, 47), None), ((3, 0), BLUE, 12, (31, 17), (31, 47), SNOW),
            ((4, 0), DEEP, 14, (31, 17), (31, 47), None), ((5, 0), DEEP, 12, (31, 17), (31, 47), STEEL),
            ((6, 0), "#33496f", 17, (31, 17), (31, 47), None), ((7, 0), "#33496f", 14, (31, 18), (31, 48), SNOW),
            ((0, 1), NAVY, 17, (31, 17), (31, 47), None), ((1, 1), NAVY, 14, (31, 17), (31, 47), STEEL)):
        cell(col, row).limb(fill, a, b, width, cuff)
    for col, fill, sole in ((2, "#6b4a30", 53), (3, "#4d3726", 52)):               # boots
        p = cell(col, 1); p.poly(fill, (18, 22), (34, 22), (36, 35), (50, 39), (53, 47), (18, 47)); p.box(INK, 16, 46, 39, sole - 46, 2, 1)
    p = cell(4, 1)                                                                 # glove, fingers to the right
    p.box(AMBER, 26, 23, 22, 20, 7); p.box(AMBER, 40, 25, 15, 7, 3, 1.6); p.box(AMBER, 40, 34, 14, 7, 3, 1.6)
    p.box(AMBER, 30, 16, 9, 13, 4, 1.6); p.box(SNOW, 16, 24, 11, 18, 3)
    p = cell(5, 1)                                                                 # hammer, strikes with the right face
    p.box(BLUE, 28, 20, 8, 36, 3); p.box(INK, 28, 42, 8, 12, 3, 0); p.box(STEEL, 14, 12, 34, 14, 3); p.box(SNOW, 45, 10, 7, 18, 2)
    p = cell(6, 1)                                                                 # nut
    p.poly(STEEL, *((33 + 22 * math.cos(math.radians(a)), 30 + 22 * math.sin(math.radians(a))) for a in range(0, 360, 60)))
    p.disc(SNOW, 33, 30, 13, 0); p.disc(INK, 33, 30, 8, 0)
    p = cell(7, 1)                                                                 # timber
    p.box(WOOD, 7, 13, 50, 41, 2); p.box("#dcaa72", 7, 9, 50, 6, 1)
    for y, x in ((22, 12), (30, 20), (38, 10), (46, 24)): p.line("#8f6236", 1.8, (x, y), (x + 27, y + 1))
    p = cell(0, 2)                                                                 # crane tracks
    p.box(SNOW, 18, 16, 28, 18, 4); p.box(BLUE, 12, 28, 40, 9, 3); p.box(INK, 7, 37, 50, 18, 9)
    for x in (17, 27, 37, 47): p.disc(STEEL, x, 46, 4.2, 0)
    p = cell(1, 2)                                                                 # cab
    p.box(WHITE, 9, 9, 42, 44, 6); p.box("#7fb2ff", 25, 14, 22, 20, 3, 2); p.box(BLUE, 9, 40, 42, 8, 1, 0); p.line(WHITE, 2.4, (31, 29), (39, 18))
    p = cell(2, 2)                                                                 # pulley
    p.disc(SNOW, 32, 32, 22); p.disc(BLUE, 32, 32, 15, 1.4); p.disc(WHITE, 32, 32, 6, 1.4)
    p = cell(3, 2)                                                                 # hook
    p.box(BLUE, 23, 8, 18, 13, 4)
    for color, width in ((INK, 13), (SNOW, 7.6)):
        p.c.move_to(32, 23); p.c.line_to(32, 30); p.c.arc(32, 42, 12, math.radians(-90), math.radians(165))
        p.c.set_source_rgb(*rgb(color)); p.c.set_line_width(width); p.c.stroke()
    p = cell(4, 2)                                                                 # counterweight
    p.box(NAVY, 8, 12, 48, 40, 4)
    for x in (14, 28, 42): p.poly(AMBER, (x, 46), (x + 7, 46), (x + 12, 32), (x + 5, 32), edge=0)
    p = cell(5, 2)                                                                 # sling eye
    p.disc(SNOW, 33, 19, 12); p.disc(INK, 33, 19, 5.5, 0); p.box(BLUE, 17, 33, 32, 21, 4)
    cell(6, 2).shadow("#39425a", .05, .62); cell(7, 2).shadow("#10141d", .45, .85)
    save(sheet, "construction.png")


swarm(); construction()
