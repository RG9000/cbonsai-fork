#!/usr/bin/env python3
"""Record the demo GIFs used in the README.

Runs the real ./cbonsai in a pseudo-terminal, replays a scripted session
(including simulated mouse clicks and key presses), interprets the terminal
output into a coloured screen grid and renders each frame with Pillow.

    make && python3 docs/record_gifs.py [petals|snip|restart|forest ...]

Needs Pillow (python3-pil). Overlays that are not part of cbonsai's own output
- the command caption, click rings and the Return key badge - are drawn by this
script so the interactions are visible.
"""
import copy
import fcntl
import os
import pty
import re
import select
import struct
import sys
import termios
import time

from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
BINARY = os.path.join(HERE, '..', 'cbonsai')
FONT_PATHS = [
    os.path.expanduser('~/.local/share/fonts/JetBrainsMonoNerd/JetBrainsMonoNerdFontMono-Regular.ttf'),
    '/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf',
]
FRAME_SECONDS = 0.1
CELL_W, CELL_H, FONT_SIZE = 9, 18, 15
BG = (24, 24, 32)
FG = (205, 205, 210)

ANSI = [  # 0-15
    (28, 28, 36), (204, 85, 85), (60, 150, 70), (176, 122, 58),
    (74, 123, 208), (176, 95, 176), (74, 166, 166), (192, 192, 192),
    (110, 110, 120), (255, 107, 107), (118, 214, 112), (230, 178, 92),
    (110, 160, 240), (220, 130, 220), (110, 210, 210), (240, 240, 240),
]


def hexrgb(h):
    return tuple(int(h[i:i + 2], 16) for i in (1, 3, 5))


# The Forest terminal colour scheme (same as the starship/fastfetch theme).
FOREST = {
    'bg': hexrgb('#0F2A22'), 'fg': hexrgb('#E4EFD8'), 'caption': hexrgb('#9FB5A5'),
    'ansi': [hexrgb(h) for h in (
        '#1A3A30', '#E0694F', '#7FBF4D', '#D9B45A', '#4F8FB0', '#B07A9E', '#3F9C8F', '#C9D8BF',
        '#3F5F52', '#F08A70', '#A6E05A', '#F1E6A8', '#7FB8D6', '#D29CC0', '#6FD0BF', '#F2F8E8')],
}
DEFAULT = {'bg': BG, 'fg': FG, 'caption': (130, 130, 145), 'ansi': ANSI}


def color_for(index, bold, scheme=DEFAULT):
    if index is None:
        return scheme['fg']
    if bold and index < 8:
        index += 8
    if index < 16:
        return scheme['ansi'][index]
    if index < 232:
        index -= 16
        steps = [0, 95, 135, 175, 215, 255]
        return (steps[index // 36], steps[(index // 6) % 6], steps[index % 6])
    grey = 8 + (index - 232) * 10
    return (grey, grey, grey)


class Screen:
    """Just enough of a terminal to follow what ncurses emits."""

    def __init__(self, rows, cols):
        self.rows, self.cols = rows, cols
        self.blank = (' ', None, False)
        self.grid = [[self.blank] * cols for _ in range(rows)]
        self.y = self.x = 0
        self.top, self.bot = 0, rows - 1
        self.fg, self.bold = None, False
        self.last = ' '

    def put(self, ch):
        if 0 <= self.y < self.rows and 0 <= self.x < self.cols:
            self.grid[self.y][self.x] = (ch, self.fg, self.bold)
        self.x += 1
        self.last = ch

    def scroll(self, up):
        if up:
            del self.grid[self.top]
            self.grid.insert(self.bot, [self.blank] * self.cols)
        else:
            del self.grid[self.bot]
            self.grid.insert(self.top, [self.blank] * self.cols)

    def feed(self, data):
        text = data.decode('utf-8', 'replace')
        i = 0
        while i < len(text):
            c = text[i]
            if c == '\x1b':
                m = re.match(r'\x1b\[([?0-9;<>]*)([@-~])', text[i:])
                if m:
                    self.csi(m.group(1), m.group(2))
                    i += m.end()
                    continue
                if text[i + 1:i + 2] == 'M':
                    if self.y == self.top:
                        self.scroll(False)
                    else:
                        self.y -= 1
                    i += 2
                    continue
                m = re.match(r'\x1b[()][A-Za-z0-9]', text[i:])
                i += m.end() if m else 2
                continue
            if c == '\r':
                self.x = 0
            elif c == '\n':
                if self.y == self.bot:
                    self.scroll(True)
                else:
                    self.y += 1
            elif c == '\b':
                self.x = max(0, self.x - 1)
            elif c >= ' ':
                self.put(c)
            i += 1

    def sgr(self, params):
        nums = [int(v) if v else 0 for v in params.split(';')] if params else [0]
        k = 0
        while k < len(nums):
            n = nums[k]
            if n == 0:
                self.fg, self.bold = None, False
            elif n == 1:
                self.bold = True
            elif n == 22:
                self.bold = False
            elif 30 <= n <= 37:
                self.fg = n - 30
            elif n == 39:
                self.fg = None
            elif 90 <= n <= 97:
                self.fg = n - 90 + 8
            elif n == 38 and k + 2 < len(nums) and nums[k + 1] == 5:
                self.fg = nums[k + 2]
                k += 2
            k += 1

    def csi(self, a, f):
        if a and a[0] in '?<>':  # private modes, mouse reports
            return
        if f == 'm':
            self.sgr(a)
            return
        n = [int(v) if v else 0 for v in a.split(';')] if a else []

        def d(k, default=1):
            return n[k] if len(n) > k and n[k] else default

        if f == 'H':
            self.y, self.x = d(0) - 1, d(1) - 1
        elif f == 'd':
            self.y = d(0) - 1
        elif f == 'G':
            self.x = d(0) - 1
        elif f == 'A':
            self.y -= d(0)
        elif f == 'B':
            self.y += d(0)
        elif f == 'C':
            self.x += d(0)
        elif f == 'D':
            self.x -= d(0)
        elif f == 'X':
            for k in range(d(0)):
                if self.x + k < self.cols:
                    self.grid[self.y][self.x + k] = self.blank
        elif f == 'K':
            mode = d(0, 0)
            span = range(self.x, self.cols) if mode == 0 else range(0, self.x + 1) if mode == 1 else range(self.cols)
            for k in span:
                self.grid[self.y][k] = self.blank
        elif f == 'J':
            if d(0, 0) in (2, 3):
                self.grid = [[self.blank] * self.cols for _ in range(self.rows)]
            elif d(0, 0) == 0:
                for k in range(self.x, self.cols):
                    self.grid[self.y][k] = self.blank
                for yy in range(self.y + 1, self.rows):
                    self.grid[yy] = [self.blank] * self.cols
        elif f == 'r':
            self.top, self.bot = d(0) - 1, d(1, self.rows) - 1
            self.y = self.x = 0
        elif f == 'b':
            for _ in range(d(0)):
                self.put(self.last)
        elif f == 'M':
            for _ in range(d(0)):
                del self.grid[self.y]
                self.grid.insert(self.bot, [self.blank] * self.cols)
        elif f == 'L':
            for _ in range(d(0)):
                del self.grid[self.bot]
                self.grid.insert(self.y, [self.blank] * self.cols)
        elif f == 'P':
            row = self.grid[self.y]
            del row[self.x:self.x + d(0)]
            row.extend([self.blank] * (self.cols - len(row)))
        elif f == '@':
            row = self.grid[self.y]
            row[self.x:self.x] = [self.blank] * d(0)
            del row[self.cols:]

    def snapshot(self):
        return [tuple(row) for row in self.grid]

    def text(self):
        return [''.join(cell[0] for cell in row).rstrip() for row in self.grid]


class Session:
    def __init__(self, args, rows=28, cols=80, caption='', scheme=DEFAULT):
        self.rows, self.cols, self.caption, self.scheme = rows, cols, caption, scheme
        self.screen = Screen(rows, cols)
        self.frames = []  # (snapshot, overlays)
        self.overlays = []  # dicts with kind, birth, ...
        env = dict(os.environ, TERM='xterm-256color')
        self.pid, self.fd = pty.fork()
        if self.pid == 0:
            os.execve(BINARY, ['cbonsai'] + args, env)
        fcntl.ioctl(self.fd, termios.TIOCSWINSZ, struct.pack('HHHH', rows, cols, 0, 0))
        self.start = time.time()
        self.next_frame = self.start

    def run(self, seconds):
        end = time.time() + seconds
        while time.time() < end:
            now = time.time()
            if now >= self.next_frame:
                self.capture(now)
                self.next_frame += FRAME_SECONDS
            wait = max(0.0, min(end, self.next_frame) - time.time())
            ready, _, _ = select.select([self.fd], [], [], min(wait, 0.02))
            if ready:
                try:
                    data = os.read(self.fd, 65536)
                except OSError:
                    return
                self.screen.feed(data)

    def capture(self, now):
        live = [o for o in self.overlays if now - o['birth'] < o['life']]
        self.overlays = live
        self.frames.append((self.screen.snapshot(), [dict(o, age=now - o['birth']) for o in live]))

    def click(self, y, x):
        """Left click at 0-based screen position (y, x)."""
        os.write(self.fd, f'\x1b[<0;{x + 1};{y + 1}M'.encode())
        self.run(0.08)
        os.write(self.fd, f'\x1b[<0;{x + 1};{y + 1}m'.encode())
        self.overlays.append({'kind': 'click', 'y': y, 'x': x, 'birth': time.time(), 'life': 0.5})

    def press_return(self):
        os.write(self.fd, b'\r')
        self.overlays.append({'kind': 'badge', 'label': 'Return', 'birth': time.time(), 'life': 0.9})

    def close(self):
        try:
            os.kill(self.pid, 9)
            os.waitpid(self.pid, 0)
        except OSError:
            pass


def load_font():
    for path in FONT_PATHS:
        if os.path.exists(path):
            return ImageFont.truetype(path, FONT_SIZE)
    raise SystemExit('no monospace font found')


def render(frame, font, caption, rows, cols, scheme=DEFAULT):
    snapshot, overlays = frame
    img = Image.new('RGB', (cols * CELL_W, rows * CELL_H), scheme['bg'])
    draw = ImageDraw.Draw(img)
    for y, row in enumerate(snapshot):
        for x, (ch, fg, bold) in enumerate(row):
            if ch != ' ':
                draw.text((x * CELL_W, y * CELL_H), ch, font=font, fill=color_for(fg, bold, scheme))

    if caption:
        draw.text((CELL_W, 4), caption, font=font, fill=scheme['caption'])

    for o in overlays:
        if o['kind'] == 'click':
            cx, cy = o['x'] * CELL_W + CELL_W // 2, o['y'] * CELL_H + CELL_H // 2
            radius = 8 + int(o['age'] * 40)
            shade = max(80, 255 - int(o['age'] * 300))
            draw.ellipse((cx - radius, cy - radius, cx + radius, cy + radius),
                         outline=(shade, shade, 120), width=2)
        elif o['kind'] == 'badge':
            label = o['label']
            width = font.getlength(label) + 24
            x1, y1 = cols * CELL_W - width - 14, rows * CELL_H - 34
            draw.rounded_rectangle((x1, y1, x1 + width, y1 + 24), radius=6,
                                   fill=(48, 48, 62), outline=(150, 150, 170), width=2)
            draw.text((x1 + 12, y1 + 3), label, font=font, fill=(235, 235, 245))
    return img


def write_gif(session, path, tail_seconds=1.5):
    font = load_font()
    images = [render(f, font, session.caption, session.rows, session.cols, session.scheme) for f in session.frames]
    # one shared palette keeps colours steady from frame to frame
    sample = images[::max(1, len(images) // 12)]
    montage = Image.new('RGB', (images[0].width, images[0].height * len(sample)))
    for k, im in enumerate(sample):
        montage.paste(im, (0, k * im.height))
    palette = montage.quantize(colors=64, method=Image.Quantize.MEDIANCUT)
    frames = [im.quantize(palette=palette, dither=Image.Dither.NONE) for im in images]
    durations = [int(FRAME_SECONDS * 1000)] * len(frames)
    durations[-1] += int(tail_seconds * 1000)
    frames[0].save(path, save_all=True, append_images=frames[1:], duration=durations,
                   loop=0, optimize=True, disposal=1)
    print(f'{path}: {len(frames)} frames, {os.path.getsize(path) / 1024:.0f} KiB')


def cells(session, chars, rows=None):
    """Positions on screen showing any of `chars`, within an optional row range."""
    text = session.screen.text()
    found = []
    for y, line in enumerate(text):
        if rows and not (rows[0] <= y <= rows[1]):
            continue
        for x, ch in enumerate(line):
            if ch in chars:
                found.append((y, x))
    return found


def record_petals(out):
    s = Session(['-l', '-P', '-t', '0.02', '-s', '5'], caption='cbonsai -lP')
    s.run(13.0)
    s.close()
    write_gif(s, out)


def record_forest(out):
    s = Session(['-l', '-P', '-y', 'forest', '-t', '0.02', '-s', '5'],
                caption='cbonsai -lP --theme forest', scheme=FOREST)
    s.run(13.0)
    s.close()
    write_gif(s, out)


def record_snip(out):
    s = Session(['-l', '-n', '-t', '0.012', '-s', '11'], caption='cbonsai -ln')
    s.run(6.0)  # let the tree finish growing
    centre = s.cols // 2

    # The cut branch and everything beyond it goes, then it regrows differently.
    def cut(rows, side, gap):
        wood = [p for p in cells(s, '/\\|~_', rows=rows) if (p[1] - centre) * side >= gap]
        if wood:
            s.click(*min(wood, key=lambda p: abs(p[1] - centre)))
            s.run(3.5)

    cut((14, 21), -1, 6)  # a shoot on the left
    cut((14, 21), 1, 4)   # a shoot on the right

    # the trunk itself, partway up: the whole crown above it grows back
    trunk = [p for p in cells(s, '/\\|~', rows=(11, 14)) if abs(p[1] - centre) <= 3]
    s.click(*min(trunk, key=lambda p: abs(p[0] - 13)))
    s.run(4.5)
    s.close()
    write_gif(s, out, tail_seconds=2.0)


def record_restart(out):
    s = Session(['-l', '-R', '-t', '0.02', '-s', '9'], caption='cbonsai -lR')
    s.run(4.0)  # growing...
    s.press_return()  # ...restart mid-growth
    s.run(10.0)  # new tree grows to completion
    s.run(3.0)  # and stays put
    s.press_return()  # restart the finished tree
    s.run(6.0)
    s.close()
    write_gif(s, out)


SCENES = {'forest': record_forest, 'petals': record_petals, 'snip': record_snip, 'restart': record_restart}

if __name__ == '__main__':
    names = sys.argv[1:] or list(SCENES)
    for name in names:
        SCENES[name](os.path.join(HERE, f'{name}.gif'))
