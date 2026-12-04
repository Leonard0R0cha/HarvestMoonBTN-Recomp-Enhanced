#!/usr/bin/env python3
"""Draws the button prompt images (hmbtn.ini buttonprompts) into dist-template/button-styles/:

  ps/<button>.png    cross circle square triangle: PlayStation symbols on a dark button; l1 r1 l2 r2:
                     the shoulder buttons, their names on a dark pill
  xbox/<name>.png    each SDL controller button (a b x y leftshoulder ... lefttrigger righttrigger)
  pc/<name>.png      key caps, one for each SDL key name (Return, Space, X, Keypad 8, ...)

The game shows the one bound first to each PS button (key_* / pad_* in hmbtn.ini) in place of the
font's PS glyphs. Each is an 80x80 RGBA square: the game puts it over the glyph's box (texpack.c
button_cell; L1 R1 L2 R2, written as two letters, over both). Only shapes, letters and colours: no
logos or artwork of anyone's.

A file's name is the binding's name: lower case, a space as '-', any other character but a-z 0-9
as '_' and its hex code ("Right Shift" -> right-shift, "/" -> _2f). texpack.c names them the same.

  python tools/button_styles.py          (needs Pillow; the text in Arial Bold or DejaVu Sans Bold)
"""
import os
import sys
from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, 'dist-template', 'button-styles')
SIZE = 80               # the image (the glyph box: 8 texels wide in the 8x12 font, 10 in the 12x12)
SS = 4                  # drawn this much larger, then shrunk: smooth edges
S = SIZE * SS


def file_name(name):
    return ''.join(c if c.isalnum() and c.isascii() else '-' if c == ' ' else '_%02x' % ord(c)
                   for c in name.lower())


def font(px):
    for f in ('arialbd.ttf', 'DejaVuSans-Bold.ttf', 'C:/Windows/Fonts/arialbd.ttf',
              '/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf'):
        try:
            return ImageFont.truetype(f, px)
        except OSError:
            pass
    return ImageFont.load_default(px)


def canvas():
    im = Image.new('RGBA', (S, S), (0, 0, 0, 0))
    return im, ImageDraw.Draw(im)


def done(im, path):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    im.resize((SIZE, SIZE), Image.LANCZOS).save(path, optimize=True)


def p(v):                # 0..1 of the image -> pixels of the canvas
    return v * S


def text(d, s, cx, cy, size, fill, maxw):
    f = font(int(size))
    while d.textlength(s, font=f) > maxw and size > 8:
        size *= 0.92
        f = font(int(size))
    d.text((cx, cy), s, font=f, fill=fill, anchor='mm')


def disc(d, face=(34, 37, 43), rim=(150, 156, 166)):
    """a round button: a light rim, a dark face"""
    d.ellipse([p(.02), p(.02), p(.98), p(.98)], fill=rim)
    d.ellipse([p(.08), p(.08), p(.92), p(.92)], fill=face)


def pill(d, face=(34, 37, 43), rim=(150, 156, 166), top=.14, bottom=.86):
    """a shoulder button / small key: a rounded rectangle"""
    d.rounded_rectangle([p(.02), p(top), p(.98), p(bottom)], radius=p(.2), fill=rim)
    d.rounded_rectangle([p(.08), p(top + .06), p(.92), p(bottom - .06)], radius=p(.15), fill=face)


def arrow(d, cx, cy, size, angle, fill):
    """a solid arrow pointing at angle (0 right, 90 up), size: its length"""
    import math
    pts = [(.5, 0), (0, .45), (0, .17), (-.5, .17), (-.5, -.17), (0, -.17), (0, -.45)]
    a = math.radians(angle)
    out = []
    for x, y in pts:
        x, y = x * size, y * size
        out.append((cx + x * math.cos(a) + y * math.sin(a), cy - x * math.sin(a) + y * math.cos(a)))
    d.polygon(out, fill=fill)


WHITE = (238, 240, 244)


# ------------------------------------------------------------------ PlayStation
PS_COLOURS = {'cross': (120, 170, 255), 'circle': (255, 96, 104), 'square': (240, 130, 220),
              'triangle': (70, 210, 160)}


def ps(button):
    im, d = canvas()
    if button in PS_COLOURS:
        disc(d)
    c, w = PS_COLOURS.get(button), p(.1)
    if button == 'cross':
        d.line([p(.27), p(.27), p(.73), p(.73)], fill=c, width=int(w))
        d.line([p(.27), p(.73), p(.73), p(.27)], fill=c, width=int(w))
    elif button == 'circle':
        d.ellipse([p(.24), p(.24), p(.76), p(.76)], outline=c, width=int(w))
    elif button == 'square':
        d.rectangle([p(.27), p(.27), p(.73), p(.73)], outline=c, width=int(w))
    elif button == 'triangle':
        d.polygon([(p(.5), p(.22)), (p(.78), p(.7)), (p(.22), p(.7))], outline=c, width=int(w))
    else:                                   # l1 r1 l2 r2
        pill(d, top=.2, bottom=.8)
        text(d, button.upper(), p(.5), p(.51), p(.4), WHITE, p(.7))
    return im


# ------------------------------------------------------------------ Xbox (by SDL button name)
XBOX_FACE = {'a': (90, 200, 70), 'b': (240, 70, 70), 'x': (70, 140, 255), 'y': (250, 200, 40)}
XBOX_LABEL = {'leftshoulder': 'LB', 'rightshoulder': 'RB', 'lefttrigger': 'LT', 'righttrigger': 'RT',
              'leftstick': 'LS', 'rightstick': 'RS', 'misc1': 'M1', 'paddle1': 'P1', 'paddle2': 'P2',
              'paddle3': 'P3', 'paddle4': 'P4', 'touchpad': 'TP'}


def xbox(name):
    im, d = canvas()
    if name in XBOX_FACE:
        disc(d)
        text(d, name.upper(), p(.5), p(.53), p(.66), XBOX_FACE[name], p(.66))
    elif name in ('start', 'back', 'guide'):
        disc(d)
        if name == 'start':                 # Menu: three lines
            for y in (.37, .5, .63):
                d.rounded_rectangle([p(.3), p(y - .035), p(.7), p(y + .035)], radius=p(.03), fill=WHITE)
        elif name == 'back':                # View: two overlapping windows
            d.rounded_rectangle([p(.25), p(.27), p(.6), p(.58)], radius=p(.04), outline=WHITE, width=int(p(.055)))
            d.rounded_rectangle([p(.4), p(.42), p(.75), p(.73)], radius=p(.04), fill=(34, 37, 43))
            d.rounded_rectangle([p(.4), p(.42), p(.75), p(.73)], radius=p(.04), outline=WHITE, width=int(p(.055)))
        else:                               # Guide: a ring
            d.ellipse([p(.3), p(.3), p(.7), p(.7)], outline=WHITE, width=int(p(.07)))
    elif name.startswith('dp'):             # the D-pad: an arrow
        disc(d)
        arrow(d, p(.5), p(.5), p(.5), {'dpright': 0, 'dpup': 90, 'dpleft': 180, 'dpdown': 270}[name], WHITE)
    else:
        pill(d, top=.2, bottom=.8)
        text(d, XBOX_LABEL.get(name, name[:2].upper()), p(.5), p(.51), p(.4), WHITE, p(.7))
    return im


XBOX_NAMES = ['a', 'b', 'x', 'y', 'back', 'guide', 'start', 'leftstick', 'rightstick', 'leftshoulder',
              'rightshoulder', 'dpup', 'dpdown', 'dpleft', 'dpright', 'misc1', 'paddle1', 'paddle2', 'paddle3',
              'paddle4', 'touchpad', 'lefttrigger', 'righttrigger']


# ------------------------------------------------------------------ PC key caps (by SDL key name)
KEYS = ([chr(c) for c in range(ord('A'), ord('Z') + 1)] + [str(n) for n in range(10)]
        + ['F%d' % n for n in range(1, 13)]
        + ['Return', 'Escape', 'Backspace', 'Tab', 'Space', '-', '=', '[', ']', '\\', '#', ';', "'", '`', ',',
           '.', '/', 'CapsLock', 'PrintScreen', 'ScrollLock', 'Pause', 'Insert', 'Home', 'PageUp', 'Delete',
           'End', 'PageDown', 'Right', 'Left', 'Down', 'Up', 'Numlock', 'Keypad /', 'Keypad *', 'Keypad -',
           'Keypad +', 'Keypad Enter', 'Keypad .', 'Left Ctrl', 'Left Shift', 'Left Alt', 'Left GUI',
           'Right Ctrl', 'Right Shift', 'Right Alt', 'Right GUI', 'Application']
        + ['Keypad %d' % n for n in range(10)])
KEY_LABEL = {'Escape': 'Esc', 'CapsLock': 'Caps', 'PrintScreen': 'PrSc', 'ScrollLock': 'ScrL', 'Pause': 'Paus',
             'Insert': 'Ins', 'Home': 'Home', 'PageUp': 'PgUp', 'Delete': 'Del', 'End': 'End',
             'PageDown': 'PgDn', 'Numlock': 'Num', 'Left Ctrl': 'Ctrl', 'Right Ctrl': 'Ctrl', 'Left Alt': 'Alt',
             'Right Alt': 'Alt', 'Left GUI': 'Win', 'Right GUI': 'Win', 'Application': 'Menu'}
INK = (40, 42, 48)


def key_cap(name):
    im, d = canvas()
    # the cap: a dark outline, a grey side below, a light top
    d.rounded_rectangle([p(.03), p(.03), p(.97), p(.97)], radius=p(.16), fill=(46, 48, 54))
    d.rounded_rectangle([p(.08), p(.08), p(.92), p(.92)], radius=p(.12), fill=(150, 154, 162))
    d.rounded_rectangle([p(.12), p(.1), p(.88), p(.8)], radius=p(.1), fill=(236, 237, 240))
    cx, cy = p(.5), p(.45)
    base = name[7:] if name.startswith('Keypad ') else name
    w = int(p(.07))
    if base in ('Up', 'Down', 'Left', 'Right'):
        arrow(d, cx, cy, p(.46), {'Right': 0, 'Up': 90, 'Left': 180, 'Down': 270}[base], INK)
    elif base in ('Return', 'Enter'):         # a bent arrow
        d.line([p(.67), p(.27), p(.67), p(.5), p(.38), p(.5)], fill=INK, width=w, joint='curve')
        d.polygon([(p(.25), p(.5)), (p(.42), p(.37)), (p(.42), p(.63))], fill=INK)
    elif base == 'Backspace':                 # a long arrow to the left
        d.line([p(.36), p(.45), p(.74), p(.45)], fill=INK, width=w)
        d.polygon([(p(.24), p(.45)), (p(.42), p(.31)), (p(.42), p(.59))], fill=INK)
    elif base == 'Tab':                       # an arrow to a bar
        d.line([p(.26), p(.45), p(.6), p(.45)], fill=INK, width=w)
        d.polygon([(p(.7), p(.45)), (p(.52), p(.31)), (p(.52), p(.59))], fill=INK)
        d.line([p(.74), p(.29), p(.74), p(.61)], fill=INK, width=w)
    elif base.endswith('Shift'):              # a hollow arrow up
        d.polygon([(p(.5), p(.2)), (p(.75), p(.46)), (p(.61), p(.46)), (p(.61), p(.68)), (p(.39), p(.68)),
                   (p(.39), p(.46)), (p(.25), p(.46))], outline=INK, width=int(p(.055)))
    elif base == 'Space':                     # the space mark: a bracket open at the top
        d.line([p(.25), p(.36), p(.25), p(.56), p(.75), p(.56), p(.75), p(.36)], fill=INK, width=w, joint='curve')
    else:
        label = KEY_LABEL.get(name, base)
        text(d, label, cx, cy, p(.64 if len(label) == 1 else .42 if len(label) == 2 else .32), INK, p(.66))
    if name.startswith('Keypad '):            # a keypad key: a little dot in its corner
        d.ellipse([p(.7), p(.62), p(.78), p(.7)], fill=INK)
    return im


def main():
    for b in list(PS_COLOURS) + ['l1', 'r1', 'l2', 'r2']:
        done(ps(b), os.path.join(OUT, 'ps', b + '.png'))
    for n in XBOX_NAMES:
        done(xbox(n), os.path.join(OUT, 'xbox', file_name(n) + '.png'))
    for k in KEYS:
        done(key_cap(k), os.path.join(OUT, 'pc', file_name(k) + '.png'))
    # a sheet of all of them, to look at (not packaged)
    if '--sheet' in sys.argv:
        files = [os.path.join(dp, f) for dp, _, fs in os.walk(OUT) for f in sorted(fs) if f.endswith('.png')]
        cols = 16
        sheet = Image.new('RGBA', (cols * 64, (len(files) + cols - 1) // cols * 64), (200, 180, 140, 255))
        for i, f in enumerate(files):
            im = Image.open(f).resize((60, 60), Image.LANCZOS)
            sheet.paste(im, (i % cols * 64 + 2, i // cols * 64 + 2), im)
        sheet.save(sys.argv[sys.argv.index('--sheet') + 1])
    assert file_name('Right Shift') == 'right-shift' and file_name('/') == '_2f' and file_name('X') == 'x'


if __name__ == '__main__':
    main()
