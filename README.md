# cbonsai (fork)

> **Note:** the changes in this fork were vibe coded with an AI assistant (Claude), so treat them accordingly and expect rough edges. All credit for cbonsai itself goes to the original author, [John Allbritten](https://gitlab.com/jallbrit/cbonsai), and the contributors to the upstream project. This fork only adds a few features on top of their work.

A personal fork of [cbonsai](https://gitlab.com/jallbrit/cbonsai), the bonsai tree generator for the terminal written in C with `ncurses`. It is not intended to be merged back upstream, so the history is kept but the upstream remote cannot be pushed to.

Everything cbonsai does still works: static and live growth, infinite and screensaver modes, custom leaves and colours, messages, seeds and saved progress. This fork adds two things.

## What's new

### Keep the tree until you restart it (`-R`, `--restart`)

![Pressing Return restarts the tree mid-growth, a finished tree stays until Return is pressed](docs/restart.gif)

Press Return at any time, even while a tree is still growing, to throw it away and start a new one. A finished tree stays on screen until you press Return; there is no timer. Other keys are ignored and `q` quits. It implies infinite mode.

### Falling petals (`-P`, `--petals`)

![Pink and red petals falling while a tree grows](docs/petals.gif)

Pink and red petals drift down from the top of the window while the tree grows. They fall at different speeds and sway as they go, and they keep falling after the tree is finished and between trees in infinite mode. `-P` implies live mode (`-l`).

Petals use their own random number generator, so a given `--seed` produces exactly the same tree with or without them.

### Snipping and regrowth (`-n`, `--snip`)

![Cutting a branch on the left, one on the right and then the trunk: each cut regrows differently](docs/snip.gif)

Turns on the mouse. Click a part of the tree to cut it:

- **Leaf:** only that leaf is removed.
- **Branch:** that piece of wood is removed along with everything that grows beyond it, and a new branch then grows from the cut. It has the same kind and size as the one you cut, but a different shape each time.

A click counts if it lands within one cell of a character. You can snip while the tree is still growing, snip regrown wood again, and resize the window without losing your cuts. The regrown branches come back identical after a resize.

Cuts are not saved by `--save`, and each new tree in infinite mode starts uncut.

In the recording above the ring marks each click: a branch on the left, a branch on the right, then the trunk. The ring is drawn by the recording script, not by cbonsai.

`-n` is a flag because mouse reporting changes how the terminal behaves, for example text selection with the mouse usually needs Shift held.

## Building

You need a C compiler, `make`, and the ncurses development files.

```bash
# Debian / Ubuntu
sudo apt install build-essential libncurses-dev

# Fedora
sudo dnf install ncurses-devel

git clone <this repository> cbonsai-fork
cd cbonsai-fork
make
./cbonsai -li -P -n
```

To install, run `make install PREFIX=~/.local` for your own user or `sudo make install` for everyone. The man page needs `scdoc`; without it the build still works but skips the man page.

## Usage

```
Usage: cbonsai [OPTION]...

Options:
  -l, --live             live mode: show each step of growth
  -t, --time=TIME        in live mode, wait TIME secs between
                           steps of growth (must be larger than 0) [default: 0.03]
  -i, --infinite         infinite mode: keep growing trees
  -w, --wait=TIME        in infinite mode, wait TIME between each tree
                           generation [default: 4.00]
  -S, --screensaver      screensaver mode; equivalent to -li and
                           quit on any keypress
  -m, --message=STR      attach message next to the tree
  -T, --text-origin=ROW,COL
                           display text from stdin at row ROW, column COL
  -g, --geometry=ROW,COL
                           place the plant base at row ROW, column COL
  -b, --base=INT         ascii-art plant base to use, 0 is none
  -c, --leaf=LIST        list of comma-delimited strings randomly chosen
                           for leaves [default: &]
  -k, --color=LIST       list of 4 comma-delimited color indices (0-255) for
                           each of dark leaves, dark wood, light leaves, and
                           light wood, in that order [default: 2,3,10,11]
  -y, --theme=NAME       colour theme: classic, forest, or a file in
                           ~/.config/cbonsai/themes/NAME.theme; 'list' shows
                           them [default: classic]; -k overrides its tree colours
  -M, --multiplier=INT   branch multiplier; higher -> more
                           branching (0-20) [default: 5]
  -L, --life=INT         life; higher -> more growth (0-200) [default: 32]
  -n, --snip             click a leaf to snip it off, or a branch to snip it off
                           and let it regrow differently
  -P, --petals           let pink and red petals fall while the tree grows
                           (implies -l)
  -R, --restart          press Return at any time, even while growing, to
                           start a new tree; a finished tree stays until then
                           (implies -i)
  -p, --print            print tree to terminal when finished
  -s, --seed=INT         seed random number generator
  -W, --save=FILE        save progress to file [default: $XDG_CACHE_HOME/cbonsai or $HOME/.cache/cbonsai]
  -C, --load=FILE        load progress from file [default: $XDG_CACHE_HOME/cbonsai]
  -v, --verbose          increase output verbosity
  -h, --help             show help
  -V, --version          show version
```

A few combinations to try:

```bash
./cbonsai -li -P                 # endless trees with falling petals
./cbonsai -lR -M 8 -L 40         # Return restarts at any time; a finished tree stays put
./cbonsai -li -P -n              # the same, and you can cut the tree with the mouse
./cbonsai -l -n -M 8 -L 40       # a bigger, bushier tree to snip
./cbonsai -S -P                  # petals in screensaver mode (any key quits)
```

Quit with `q` (or any key in screensaver mode).

## Regenerating the GIFs

The GIFs in `docs/` are recorded from the real program by a script, so they can be redone after a change:

```bash
sudo apt install python3-pil     # the only dependency
make
python3 docs/record_gifs.py      # or: petals, snip, restart, forest
```

It runs `./cbonsai` in a pseudo-terminal, replays a scripted session (clicks and key presses included), follows the terminal output into a colour screen grid and renders each frame with Pillow. The command caption, click rings and the Return key badge are overlays added by the script. Colours use the script's own palette rather than your terminal's.

## How it works

The tree is grown step by step from a seeded random number generator, so a seed always gives the same tree. This fork records every cell it draws, along with the cell it grew from, which is what makes clicking possible: a cut removes a cell and everything descended from it. Cells have stable identities, so cuts can be replayed after a window resize.

A regrown branch is grown with a separate random stream seeded from the cell it replaces. That is why it differs from the branch it replaced while leaving the rest of the tree untouched.

## Credits and licence

cbonsai is by [John Allbritten](https://gitlab.com/jallbrit/cbonsai) and contributors, itself a port of [bonsai.sh](https://gitlab.com/jallbrit/bonsai.sh). This fork keeps the upstream history and its licence, the GNU General Public License v3.0, in `LICENSE`. Changes in this fork are marked by the commit history.


## Themes (fork addition)

![The built-in forest theme on a Forest-coloured terminal, with petals falling](docs/forest.gif)

`-y NAME` / `--theme=NAME` picks a colour theme. `classic` (the default) is the
original look, which follows your terminal's palette. `forest` is built in: moss
and lime leaves, bark-brown and gold wood. `cbonsai --theme list` shows every
theme, including your own.

Your own themes are plain text files at `~/.config/cbonsai/themes/NAME.theme`
(or `$XDG_CONFIG_HOME/cbonsai/themes/`). Each line is `key = colour`, `#` at the
start of a line is a comment, and any key you leave out keeps its classic colour.
A colour is `#rrggbb` or a palette index 0-255:

```
leaf_dark   = #7fbf4d
wood_dark   = #6b4f2f
leaf_light  = #a6e05a
wood_light  = #d9b45a
text        = #3f5f52
petal_pink  = #e8a0b8
petal_red   = #e0694f
```

`#rrggbb` colours are mapped to the nearest of the 256 standard terminal colours (so
they work in any terminal, but are approximate). `-k` still
overrides the four tree colours of any theme. An example is in
`themes/example.theme`.
