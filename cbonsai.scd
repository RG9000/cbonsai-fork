cbonsai(6)

# NAME

cbonsai - grow bonsai trees in your terminal

# SYNOPSIS

cbonsai [OPTION]...

# DESCRIPTION

cbonsai is a beautifully random bonsai tree generator.

# OPTIONS

*-l*, *--live*
	live mode: show each step of growth

*-t*, *--time*=_TIME_
	in live mode, wait TIME secs between steps of growth (must be larger than 0) [default: 0.03]

*-i*, *--infinite*
	infinite mode: keep growing trees

*-w*, *--wait*=_TIME_
	in infinite mode, wait TIME between each tree generation [default: 4.00]

*-S*, *--screensaver*
	screensaver mode; equivalent to -liWC and quit on any keypress

*-m*, *--message*=_STR_
	attach message next to the tree

*-T*, *--text-origin*=_ROW,COL_
	display text read from standard input at ROW, COL

*-b*, *--base*=_INT_
	ascii-art plant base to use, 0 is none

*-g*, *--geometry*=_ROW,COL_
	place the plant base at ROW, COL

*-c*, *--leaf*=_LIST_
	list of comma-delimited strings randomly chosen for leaves [default: &]

*-k*, *--color*=_LIST_
	list of 4 comma-delimited color indices (0-255) for each of dark leaves, dark wood,
	light leaves, and light wood, in that order [default: 2,3,10,11]

*-y*, *--theme*=_NAME_
	colour theme: _classic_ (default), _forest_, or a file at
	~/.config/cbonsai/themes/_NAME_.theme with lines of _key = colour_ (keys: leaf_dark,
	wood_dark, leaf_light, wood_light, text, petal_pink, petal_red; colour: #rrggbb or
	0-255). _list_ shows the available themes. *-k* overrides the tree colours

*-M*, *--multiplier*=_INT_
	branch multiplier; higher -> more branching (0-20) [default: 5]

*-L*, *--life*=_INT_
	life; higher -> more growth (0-200) [default: 32]

*-n*, *--snip*
	enable the mouse: click a leaf to snip it off, or click a branch to snip it
	off together with everything growing beyond it. A snipped branch regrows from
	the cut, differently each time

*-P*, *--petals*
	let pink and red petals fall while the tree grows (implies *-l*)

*-R*, *--restart*
	press Return at any time, even while a tree is growing, to start a new one. A
	finished tree stays on screen until then; other keys are ignored and *q* quits.
	Implies *-i*

*-p*, *--print*
	print tree to terminal when finished

*-s*, *--seed*=_INT_
	seed random number generator

*-W*, *--save*=_FILE_
	save progress to file [default: ~/.cache/cbonsai]

*-C*, *--load*=_FILE_
	load progress from file [default: ~/.cache/cbonsai]

*-v*, *--verbose*
	increase output verbosity

*-h*, *--help*
	show help

*-V*, *--version*
	show version

# AUTHORS

Maintained by John Allbritten <me@johnallbritten.com>, who is assisted by other
open source contributors. For more information about cbonsai development, see
<https://gitlab.com/jallbrit/cbonsai>.
