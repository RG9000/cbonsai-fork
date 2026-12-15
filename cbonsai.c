#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 500
#endif

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdint.h>
#include <signal.h>
#include <stdlib.h>
#include <curses.h>
#include <locale.h>
#include <panel.h>
#include <getopt.h>
#include <time.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>
#include <ctype.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <dirent.h>

#ifndef CBONSAI_VERSION
#define CBONSAI_VERSION "unknown"
#endif

#define COLOR_WOOD_BRIGHT COLOR_PAIR(4)
#define COLOR_WOOD_DARK COLOR_PAIR(2)
#define COLOR_LEAF_BRIGHT COLOR_PAIR(3)
#define COLOR_LEAF_DARK COLOR_PAIR(1)
#define COLOR_TEXT COLOR_PAIR(5)
#define COLOR_PETAL_PINK COLOR_PAIR(6)
#define COLOR_PETAL_RED COLOR_PAIR(7)

#define MAX_PETALS 256

enum branchType {trunk, shootLeft, shootRight, dying, dead};
enum growthResult {growthComplete, growthResize};
enum inputResult {inputContinue, inputQuit, inputResize, inputHandled, inputRestart};

#define SNIP_REACH 1	// how many cells away from a click still count as a hit

volatile sig_atomic_t resizePending = 0;

void markResize(int signalNumber) {
	(void) signalNumber;
	resizePending = 1;
}

struct petal {
	int y, x;
	int fallDelay;	// frames between each step down
	int tick;
	int sway;	// -1 or 1, preferred horizontal drift
	int red;
	char glyph;
	cchar_t under;	// cell content hidden beneath the petal
};

// Petals are drawn straight onto the tree window and use their own random
// number generator, so they never disturb the tree's seeded growth.
struct petalField {
	struct petal petals[MAX_PETALS];
	int count;
	int drawn;
	unsigned int rng;
};

// Every cell of the tree is recorded so it can be snipped later. `parent` is the
// node it grew from, which lets a snipped branch take everything beyond it along.
struct treeNode {
	int y, x;
	int width;	// display width of str
	int parent;
	unsigned char leaf;
	unsigned char drawn;
	unsigned char state;	// 0 alive, 1 snipped leaf, 2 snipped branch (or beyond one)
	unsigned char marked;	// this very cell was snipped as a branch
	unsigned char type;	// enum branchType of the branch it belongs to
	int life;	// life the branch had when it reached this cell, plus the step itself
	int fromY, fromX;	// where the branch stood before stepping onto this cell
	unsigned long long key;	// stable identity, the same on every replay
	char *str;
	attr_t attrs;
	short pair;
};

// Each cell has a stable key, so snips survive the replay done after a resize.
// Cells of the original tree are numbered in growth order; cells of a regrown
// branch get keys derived from the cell it replaced.
struct snipMark {
	unsigned long long key;
	unsigned char kind;	// 1 leaf, 2 branch
};

struct snipState {
	struct treeNode *nodes;
	int count;
	int capacity;
	struct snipMark *marks;
	int markCount;
	int markCapacity;
	unsigned long long originalSeq;	// next key for the original tree
	int regrowing;
	unsigned long long keyRoot;	// key of the cell the current regrowth replaces
	unsigned long long regrowSeq;
};

// A colour theme: seven colours, each either a palette index or an RGB value.
// Slots follow the colour pairs: dark leaves, dark wood, light leaves, light
// wood, text, pink petals, red petals.
#define THEME_COLORS 7
struct themeColor {
	int rgb;	// 0xRRGGBB, or -1 to use index
	int index;	// palette index 0-255 when rgb is -1
};

struct theme {
	struct themeColor c[THEME_COLORS];
};

struct config {
	int restart;
	int restartRequested;	// Return was pressed: abandon the tree being grown
	int regrowMode;	// 0 normal growth, 1 animated regrowth, 2 silent regrowth (replay)
	struct counters *counters;
	int snip;
	struct snipState snipState;
	int petalsEnabled;
	int live;
	int infinite;
	int screensaver;
	int printTree;
	int verbosity;
	int lifeStart;
	int multiplier;
	int baseType;
	int baseWidth;
	int baseHeight;
	int baseOriginX;
	int baseOriginY;
	int automaticBasePosition;
	int growthHeight;
	int textOriginX;
	int textOriginY;
	int seed;
	int leavesSize;
	int save;
	int load;
	int targetBranchCount;

	double timeWait;
	float timeStep;

	char* message;
	char* text;
	char* leaves[64];
	int colors[4];
	int colorsGiven;	// -k was used: overrides the first four theme colours
	int useTheme;	// a theme other than the classic colours was chosen
	struct theme theme;
	char* saveFile;
	char* loadFile;
	struct petalField petalField;
};

struct ncursesObjects {
	WINDOW* baseWin;
	WINDOW* treeWin;
	WINDOW* messageBorderWin;
	WINDOW* messageWin;

	PANEL* basePanel;
	PANEL* treePanel;
	PANEL* messageBorderPanel;
	PANEL* messagePanel;
};

struct counters {
	int branches;
	int shoots;
	int shootCounter;
	int growthSteps;
	int replayUntil;
};

void delObjects(struct ncursesObjects *objects) {
	if (!objects) return;

	// Delete panels before their windows. ncurses accepts NULL in some
	// implementations, but that is not portable across curses libraries.
	if (objects->basePanel) {
		del_panel(objects->basePanel);
		objects->basePanel = NULL;
	}
	if (objects->treePanel) {
		del_panel(objects->treePanel);
		objects->treePanel = NULL;
	}
	if (objects->messageBorderPanel) {
		del_panel(objects->messageBorderPanel);
		objects->messageBorderPanel = NULL;
	}
	if (objects->messagePanel) {
		del_panel(objects->messagePanel);
		objects->messagePanel = NULL;
	}

	if (objects->baseWin) {
		delwin(objects->baseWin);
		objects->baseWin = NULL;
	}
	if (objects->treeWin) {
		delwin(objects->treeWin);
		objects->treeWin = NULL;
	}
	if (objects->messageBorderWin) {
		delwin(objects->messageBorderWin);
		objects->messageBorderWin = NULL;
	}
	if (objects->messageWin) {
		delwin(objects->messageWin);
		objects->messageWin = NULL;
	}
}

void snipFree(struct config *conf);
enum snipResult {snipMiss, snipHit, snipResize};
int snipClick(struct config *conf, struct ncursesObjects *objects, int y, int x);
void petalsRestore(struct config *conf, WINDOW* win);

static void initThemePairs(const struct config* conf, int bg);

void quit(struct config *conf, struct ncursesObjects *objects, int returnCode) {
	snipFree(conf);
	delObjects(objects);
	free(conf->saveFile);
	free(conf->loadFile);
	free(conf->text);
	exit(returnCode);
}

int saveToFile(char* fname, int seed, int branchCount) {
	FILE *fp = fopen(fname, "w");

	if (!fp) {
		printf("error: file was not opened properly for writing: %s\n", fname);
		return 1;
	}

	fprintf(fp, "%d %d", seed, branchCount);
	fclose(fp);

	return 0;
}

// load seed and counter from file
int loadFromFile(struct config *conf) {
	FILE* fp = fopen(conf->loadFile, "r");

	if (!fp) {
		printf("error: file was not opened properly for reading: %s\n", conf->loadFile);
		return 1;
	}

	int seed, targetBranchCount;
	if (fscanf(fp, "%i %i", &seed, &targetBranchCount) != 2) {
		printf("error: save file could not be read\n");
		return 1;
	}

	conf->seed = seed;
	conf->targetBranchCount = targetBranchCount;

	fclose(fp);

	return 0;
}

void finish(const struct config *conf, struct counters *myCounters) {
	refresh();
	endwin();	// delete ncurses screen
	if (conf->save)
		saveToFile(conf->saveFile, conf->seed, myCounters->branches);
}

void printHelp(void) {
	printf("%s",
		"Usage: cbonsai [OPTION]...\n"
	        "\n"
	        "cbonsai is a beautifully random bonsai tree generator.\n"
	        "\n"
	        "Options:\n"
	        "  -l, --live             live mode: show each step of growth\n"
	        "  -t, --time=TIME        in live mode, wait TIME secs between\n"
	        "                           steps of growth (must be larger than 0) [default: 0.03]\n"
	        "  -i, --infinite         infinite mode: keep growing trees\n"
	        "  -w, --wait=TIME        in infinite mode, wait TIME between each tree\n"
	        "                           generation [default: 4.00]\n"
	        "  -S, --screensaver      screensaver mode; equivalent to -li and\n"
	        "                           quit on any keypress\n"
	        "  -m, --message=STR      attach message next to the tree\n"
        "  -T, --text-origin=ROW,COL\n"
        "                           display text from stdin at row ROW, column COL\n"
        "  -g, --geometry=ROW,COL\n"
        "                           place the plant base at row ROW, column COL\n"
	        "  -b, --base=INT         ascii-art plant base to use, 0 is none\n"
	        "  -c, --leaf=LIST        list of comma-delimited strings randomly chosen\n"
	        "                           for leaves [default: &]\n"
	        "  -k, --color=LIST       list of 4 comma-delimited color indices (0-255) for\n"
	        "                           each of dark leaves, dark wood, light leaves, and\n"
	        "                           light wood, in that order [default: 2,3,10,11]\n"
	        "  -y, --theme=NAME       colour theme: classic, forest, or a file in\n"
	        "                           ~/.config/cbonsai/themes/NAME.theme; 'list' shows\n"
	        "                           them [default: classic]; -k overrides its tree colours\n"
	        "  -M, --multiplier=INT   branch multiplier; higher -> more\n"
	        "                           branching (0-20) [default: 5]\n"
	        "  -L, --life=INT         life; higher -> more growth (0-200) [default: 32]\n"
	        "  -n, --snip             click a leaf to snip it off, or a branch to snip it off\n"
	        "                           and let it regrow differently\n"
	        "  -P, --petals           let pink and red petals fall while the tree grows\n"
	        "                           (implies -l)\n"
	        "  -R, --restart          press Return at any time, even while growing, to\n"
	        "                           start a new tree; a finished tree stays until then\n"
	        "                           (implies -i)\n"
	        "  -p, --print            print tree to terminal when finished\n"
	        "  -s, --seed=INT         seed random number generator\n"
	        "  -W, --save=FILE        save progress to file [default: $XDG_CACHE_HOME/cbonsai or $HOME/.cache/cbonsai]\n"
	        "  -C, --load=FILE        load progress from file [default: $XDG_CACHE_HOME/cbonsai]\n"
	        "  -v, --verbose          increase output verbosity\n"
	        "  -h, --help             show help\n"
	        "  -V, --version          show version\n"
    );
}

void drawBase(WINDOW* baseWin, int baseType) {
	// draw base art
	switch(baseType) {
	case 1:
		wattron(baseWin, A_BOLD | COLOR_TEXT);
		wprintw(baseWin, "%s", ":");
		wattron(baseWin, COLOR_LEAF_BRIGHT);
		wprintw(baseWin, "%s", "___________");
		wattron(baseWin, COLOR_WOOD_BRIGHT);
		wprintw(baseWin, "%s", "./~~~\\.");
		wattron(baseWin, COLOR_LEAF_BRIGHT);
		wprintw(baseWin, "%s", "___________");
		wattron(baseWin, COLOR_TEXT);
		wprintw(baseWin, "%s", ":");

		mvwprintw(baseWin, 1, 0, "%s", " \\                           / ");
		mvwprintw(baseWin, 2, 0, "%s", "  \\_________________________/ ");
		mvwprintw(baseWin, 3, 0, "%s", "  (_)                     (_)");

		wattroff(baseWin, A_BOLD);
		break;
	case 2:
		wattron(baseWin, COLOR_TEXT);
		wprintw(baseWin, "%s", "(");
		wattron(baseWin, COLOR_LEAF_BRIGHT);
		wprintw(baseWin, "%s", "---");
		wattron(baseWin, COLOR_WOOD_BRIGHT);
		wprintw(baseWin, "%s", "./~~~\\.");
		wattron(baseWin, COLOR_LEAF_BRIGHT);
		wprintw(baseWin, "%s", "---");
		wattron(baseWin, COLOR_TEXT);
		wprintw(baseWin, "%s", ")");

		mvwprintw(baseWin, 1, 0, "%s", " (           ) ");
		mvwprintw(baseWin, 2, 0, "%s", "  (_________)  ");
		break;
	}
}

void drawWins(const struct config *conf, struct ncursesObjects *objects) {
	// clean up old objects
	delObjects(objects);
	// create windows
	objects->baseWin = NULL;
	objects->basePanel = NULL;
	if (conf->baseWidth > 0 && conf->baseHeight > 0) {
		objects->baseWin = newwin(conf->baseHeight, conf->baseWidth,
				conf->baseOriginY, conf->baseOriginX);
		if (objects->baseWin) {
			objects->basePanel = new_panel(objects->baseWin);
			drawBase(objects->baseWin, conf->baseType);
		}
	}

	objects->treeWin = newwin(conf->baseOriginY, getmaxx(stdscr), 0, 0);
	objects->treePanel = new_panel(objects->treeWin);
}

// Source of randomness for growth. Normally the seeded global generator, but a
// regrowing branch swaps in a private stream so it grows differently without
// disturbing the random numbers the rest of the tree is built from.
unsigned long long *regrowRng = NULL;

int rnd(void) {
	if (!regrowRng) return rand();
	unsigned long long z = (*regrowRng += 0x9e3779b97f4a7c15ULL);
	z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
	z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
	return (int) ((z ^ (z >> 31)) & 0x7fffffff);
}

// roll (randomize) a given die
void roll(int *dice, int mod) { *dice = rnd() % mod; }

int takeResizeEvent(int key) {
	if (resizePending
#ifdef KEY_RESIZE
			|| key == KEY_RESIZE
#endif
	) {
		resizePending = 0;
		return 1;
	}
	return 0;
}

// Check for key presses and terminal resizes without handling either here.
int classifyKey(struct config *conf, struct ncursesObjects *objects, int key) {
	if (takeResizeEvent(key)) return inputResize;
	if (conf->snip && key == KEY_MOUSE) {
		// one KEY_MOUSE can stand for several queued events: take them all
		MEVENT event;
		while (getmouse(&event) == OK) {
			if ((event.bstate & (BUTTON1_PRESSED | BUTTON1_CLICKED)) &&
					snipClick(conf, objects, event.y, event.x) == snipResize)
				return inputResize;	// the window changed while a branch regrew
		}
		return inputHandled;
	}
	if ((conf->screensaver && key != ERR) || key == 'q') return inputQuit;
	if (conf->restart && (key == '\n' || key == '\r' || key == KEY_ENTER)) return inputRestart;
	return inputContinue;
}

int checkKeyPress(struct config *conf, struct ncursesObjects *objects) {
	return classifyKey(conf, objects, wgetch(stdscr));
}

// display changes
void updateScreen(float timeStep) {
	update_panels();
	doupdate();

	// convert given time into seconds and nanoseconds and sleep
	struct timespec ts;
	ts.tv_sec = timeStep / 1;
	ts.tv_nsec = (timeStep - ts.tv_sec) * 1000000000;
	nanosleep(&ts, NULL);	// sleep for given time
}

// based on type of tree, determine what color a branch should be
void chooseColor(enum branchType type, WINDOW* treeWin) {
	switch(type) {
	case trunk:
	case shootLeft:
	case shootRight:
		if (rnd() % 2 == 0) wattron(treeWin, A_BOLD | COLOR_WOOD_BRIGHT);
		else wattron(treeWin, COLOR_WOOD_DARK);
		break;

	case dying:
		if (rnd() % 10 == 0) wattron(treeWin, A_BOLD | COLOR_LEAF_BRIGHT);
		else wattron(treeWin, COLOR_LEAF_BRIGHT);
		break;

	case dead:
		if (rnd() % 3 == 0) wattron(treeWin, A_BOLD | COLOR_LEAF_DARK);
		else wattron(treeWin, COLOR_LEAF_DARK);
		break;
	}
}

// determine change in X and Y coordinates of a given branch
void setDeltas(enum branchType type, int life, int age, int multiplier, int *returnDx, int *returnDy) {
	int dx = 0;
	int dy = 0;
	int dice;
	switch (type) {
	case trunk: // trunk

		// new or dead trunk
		if (age <= 2 || life < 4) {
			dy = 0;
			dx = (rnd() % 3) - 1;
		}
		// young trunk should grow wide
		else if (age < (multiplier * 3)) {

			// every (multiplier * 0.8) steps, raise tree to next level
			if (age % (int) (multiplier * 0.5) == 0) dy = -1;
			else dy = 0;

			roll(&dice, 10);
			if (dice >= 0 && dice <=0) dx = -2;
			else if (dice >= 1 && dice <= 3) dx = -1;
			else if (dice >= 4 && dice <= 5) dx = 0;
			else if (dice >= 6 && dice <= 8) dx = 1;
			else if (dice >= 9 && dice <= 9) dx = 2;
		}
		// middle-aged trunk
		else {
			roll(&dice, 10);
			if (dice > 2) dy = -1;
			else dy = 0;
			dx = (rnd() % 3) - 1;
		}
		break;

	case 1: // left shoot: trend left and little vertical movement
		roll(&dice, 10);
		if (dice >= 0 && dice <= 1) dy = -1;
		else if (dice >= 2 && dice <= 7) dy = 0;
		else if (dice >= 8 && dice <= 9) dy = 1;

		roll(&dice, 10);
		if (dice >= 0 && dice <=1) dx = -2;
		else if (dice >= 2 && dice <= 5) dx = -1;
		else if (dice >= 6 && dice <= 8) dx = 0;
		else if (dice >= 9 && dice <= 9) dx = 1;
		break;

	case 2: // right shoot: trend right and little vertical movement
		roll(&dice, 10);
		if (dice >= 0 && dice <= 1) dy = -1;
		else if (dice >= 2 && dice <= 7) dy = 0;
		else if (dice >= 8 && dice <= 9) dy = 1;

		roll(&dice, 10);
		if (dice >= 0 && dice <=1) dx = 2;
		else if (dice >= 2 && dice <= 5) dx = 1;
		else if (dice >= 6 && dice <= 8) dx = 0;
		else if (dice >= 9 && dice <= 9) dx = -1;
		break;

	case 3: // dying: discourage vertical growth(?); trend left/right (-3,3)
		roll(&dice, 10);
		if (dice >= 0 && dice <=1) dy = -1;
		else if (dice >= 2 && dice <=8) dy = 0;
		else if (dice >= 9 && dice <=9) dy = 1;

		roll(&dice, 15);
		if (dice >= 0 && dice <=0) dx = -3;
		else if (dice >= 1 && dice <= 2) dx = -2;
		else if (dice >= 3 && dice <= 5) dx = -1;
		else if (dice >= 6 && dice <= 8) dx = 0;
		else if (dice >= 9 && dice <= 11) dx = 1;
		else if (dice >= 12 && dice <= 13) dx = 2;
		else if (dice >= 14 && dice <= 14) dx = 3;
		break;

	case 4: // dead: fill in surrounding area
		roll(&dice, 10);
		if (dice >= 0 && dice <= 2) dy = -1;
		else if (dice >= 3 && dice <= 6) dy = 0;
		else if (dice >= 7 && dice <= 9) dy = 1;
		dx = (rnd() % 3) - 1;
		break;
	}

	*returnDx = dx;
	*returnDy = dy;
}

char* chooseString(const struct config *conf, enum branchType type, int life, int dx, int dy) {
	char* branchStr;

	const unsigned int maxStrLen = 32;

	branchStr = malloc(maxStrLen);
	strcpy(branchStr, "?");	// fallback character

	if (life < 4) type = dying;

	switch(type) {
	case trunk:
		if (dy == 0) strcpy(branchStr, "/~");
		else if (dx < 0) strcpy(branchStr, "\\|");
		else if (dx == 0) strcpy(branchStr, "/|\\");
		else if (dx > 0) strcpy(branchStr, "|/");
		break;
	case shootLeft:
		if (dy > 0) strcpy(branchStr, "\\");
		else if (dy == 0) strcpy(branchStr, "\\_");
		else if (dx < 0) strcpy(branchStr, "\\|");
		else if (dx == 0) strcpy(branchStr, "/|");
		else if (dx > 0) strcpy(branchStr, "/");
		break;
	case shootRight:
		if (dy > 0) strcpy(branchStr, "/");
		else if (dy == 0) strcpy(branchStr, "_/");
		else if (dx < 0) strcpy(branchStr, "\\|");
		else if (dx == 0) strcpy(branchStr, "/|");
		else if (dx > 0) strcpy(branchStr, "/");
		break;
	case dying:
	case dead:
		strncpy(branchStr, conf->leaves[rnd() % conf->leavesSize], maxStrLen - 1);
		branchStr[maxStrLen - 1] = '\0';
	}

	return branchStr;
}

// ---- snipping -------------------------------------------------------------

#define SNIP_KEY_REGROWN (1ULL << 63)

int branch(struct config *conf, struct ncursesObjects *objects, struct counters *myCounters,
		int y, int x, enum branchType type, int life, int parentNode);

unsigned long long mixKey(unsigned long long a, unsigned long long b) {
	unsigned long long z = a + 0x9e3779b97f4a7c15ULL * (b + 1);
	z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
	z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
	return z ^ (z >> 31);
}

void snipClearNodes(struct config *conf) {
	struct snipState *st = &conf->snipState;
	for (int i = 0; i < st->count; i++) free(st->nodes[i].str);
	st->count = 0;
	st->originalSeq = 0;
	st->regrowing = 0;
	st->keyRoot = 0;
	st->regrowSeq = 0;
}

// Forget the nodes and every snip: used for a brand new tree (not a replay).
void snipReset(struct config *conf) {
	snipClearNodes(conf);
	conf->snipState.markCount = 0;
}

void snipFree(struct config *conf) {
	struct snipState *st = &conf->snipState;
	snipClearNodes(conf);
	free(st->nodes);
	free(st->marks);
	memset(st, 0, sizeof(*st));
}

unsigned char snipFindMark(const struct snipState *st, unsigned long long key) {
	for (int i = 0; i < st->markCount; i++)
		if (st->marks[i].key == key) return st->marks[i].kind;
	return 0;
}

int snipAddMark(struct snipState *st, unsigned long long key, unsigned char kind) {
	if (st->markCount == st->markCapacity) {
		int capacity = st->markCapacity ? st->markCapacity * 2 : 64;
		struct snipMark *marks = realloc(st->marks, capacity * sizeof(*marks));
		if (!marks) return 0;
		st->marks = marks;
		st->markCapacity = capacity;
	}
	st->marks[st->markCount].key = key;
	st->marks[st->markCount].kind = kind;
	st->markCount++;
	return 1;
}

// Record a freshly grown cell and return its index (or -1 if out of memory).
// The node's state says whether it should be drawn at all.
int snipAddNode(struct config *conf, int y, int x, int parent, int leaf, int drawn,
		const char *str, attr_t attrs, short pair, int type, int life, int fromY, int fromX) {
	struct snipState *st = &conf->snipState;
	if (st->count == st->capacity) {
		int capacity = st->capacity ? st->capacity * 2 : 1024;
		struct treeNode *nodes = realloc(st->nodes, capacity * sizeof(*nodes));
		if (!nodes) return -1;
		st->nodes = nodes;
		st->capacity = capacity;
	}

	int index = st->count;
	struct treeNode *node = &st->nodes[index];
	memset(node, 0, sizeof(*node));
	node->str = strdup(str);
	if (!node->str) return -1;
	st->count++;

	node->y = y;
	node->x = x;
	node->parent = parent;
	node->leaf = leaf;
	node->drawn = drawn;
	node->attrs = attrs;
	node->pair = pair;
	node->type = type;
	node->life = life;
	node->fromY = fromY;
	node->fromX = fromX;
	node->key = st->regrowing ? (mixKey(st->keyRoot, st->regrowSeq++) | SNIP_KEY_REGROWN)
			: st->originalSeq++;

	wchar_t wide[64];
	size_t length = mbstowcs(wide, str, 63);
	int width = 1;
	if (length != (size_t) -1) {
		wide[length] = L'\0';
		width = wcswidth(wide, length);
	}
	node->width = width > 0 ? width : 1;

	unsigned char mark = snipFindMark(st, node->key);
	if (mark == 1) node->state = 1;
	else if (mark == 2) {
		node->state = 2;
		node->marked = 1;
	} else if (parent >= 0 && st->nodes[parent].state == 2) node->state = 2;
	return index;
}

// Grow a new branch from the cell that `index` was cut from, using the same
// kind of branch and life but a private random stream so it comes out
// different. `animate` shows it growing; otherwise it is drawn silently (replay).
int regrowNode(struct config *conf, struct ncursesObjects *objects, int index, int animate) {
	struct snipState *st = &conf->snipState;
	struct counters *counters = conf->counters;
	if (!counters) return growthComplete;
	struct treeNode cut = st->nodes[index];

	struct counters savedCounters = *counters;
	int savedMode = conf->regrowMode;
	int savedRegrowing = st->regrowing;
	unsigned long long savedRoot = st->keyRoot, savedSeq = st->regrowSeq;
	unsigned long long *savedRng = regrowRng;

	unsigned long long stream = mixKey(cut.key, (unsigned long long) conf->seed);
	regrowRng = &stream;
	// the shoot direction counters must not depend on when the branch regrows
	counters->shoots = 0;
	counters->shootCounter = (int) (mixKey(cut.key, 1) & 0x7fffffff);
	st->regrowing = 1;
	st->keyRoot = cut.key;
	st->regrowSeq = 0;
	conf->regrowMode = animate ? 1 : 2;

	// growth polls for input between steps, so it must never block on a timeout
	// left behind by whatever loop the click arrived in
	int savedDelay = wgetdelay(stdscr);
	nodelay(stdscr, TRUE);

	int result = branch(conf, objects, counters, cut.fromY, cut.fromX,
			(enum branchType) cut.type, cut.life, cut.parent);

	timeout(savedDelay);

	regrowRng = savedRng;
	st->regrowing = savedRegrowing;
	st->keyRoot = savedRoot;
	st->regrowSeq = savedSeq;
	conf->regrowMode = savedMode;
	*counters = savedCounters;	// the rest of the tree must not notice
	return result;
}

// Draw every cell that is still alive.
void snipRedraw(struct config *conf, WINDOW *win) {
	struct snipState *st = &conf->snipState;
	attr_t oldAttrs;
	short oldPair;
	wattr_get(win, &oldAttrs, &oldPair, NULL);
	// original cells first, regrown ones on top, so a replay looks the same
	for (int pass = 0; pass < 2; pass++) {
		for (int i = 0; i < st->count; i++) {
			struct treeNode *node = &st->nodes[i];
			if (!node->drawn || node->state != 0) continue;
			if (((node->key & SNIP_KEY_REGROWN) != 0) != pass) continue;
			wattr_set(win, node->attrs, node->pair, NULL);
			mvwprintw(win, node->y, node->x, "%s", node->str);
		}
	}
	wattr_set(win, oldAttrs, oldPair, NULL);
}

// Snip whatever was clicked at screen position (y, x). A leaf goes alone; a
// piece of wood takes everything that grows beyond it, and a new branch then
// grows in its place.
int snipClick(struct config *conf, struct ncursesObjects *objects, int y, int x) {
	struct snipState *st = &conf->snipState;
	WINDOW *win = objects->treeWin;
	if (!win || y < 0 || y >= getmaxy(win)) return snipMiss;

	// closest living cell wins; ties go to the newest (outermost) one
	int best = -1, bestDistance = SNIP_REACH + 1;
	for (int i = 0; i < st->count; i++) {
		struct treeNode *node = &st->nodes[i];
		if (!node->drawn || node->state != 0) continue;
		int dx = 0;
		if (x < node->x) dx = node->x - x;
		else if (x >= node->x + node->width) dx = x - (node->x + node->width - 1);
		int dy = abs(y - node->y);
		int distance = dx > dy ? dx : dy;
		if (distance <= bestDistance) {
			best = i;
			bestDistance = distance;
		}
	}
	if (best < 0 || bestDistance > SNIP_REACH) return snipMiss;

	unsigned char kind = st->nodes[best].leaf ? 1 : 2;
	if (!snipAddMark(st, st->nodes[best].key, kind)) return snipMiss;

	petalsRestore(conf, win);	// petals may be hiding cells we are about to redraw

	// mark the node, and for wood everything that already grew beyond it
	st->nodes[best].state = kind;
	st->nodes[best].marked = kind == 2;
	int *gone = malloc((st->count - best) * sizeof(*gone));
	int goneCount = 0;
	if (gone) gone[goneCount++] = best;
	if (kind == 2) {
		for (int i = best + 1; i < st->count; i++) {
			struct treeNode *node = &st->nodes[i];
			if (node->state == 0 && node->parent >= 0 && st->nodes[node->parent].state == 2) {
				node->state = 2;
				if (gone) gone[goneCount++] = i;
			}
		}
	}

	// blank the removed cells, then redraw survivors that shared those cells
	for (int i = 0; i < goneCount; i++) {
		struct treeNode *node = &st->nodes[gone[i]];
		if (node->drawn) mvwprintw(win, node->y, node->x, "%*s", node->width, "");
	}
	free(gone);
	snipRedraw(conf, win);

	update_panels();
	doupdate();

	if (kind == 2) {
		int result = regrowNode(conf, objects, best, conf->live);
		petalsRestore(conf, win);
		snipRedraw(conf, win);
		update_panels();
		doupdate();
		if (result == growthResize) return snipResize;
	}
	return snipHit;
}

unsigned int petalRand(struct petalField *field) {
	unsigned int x = field->rng;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	field->rng = x;
	return x;
}

// Forget all petals. Used whenever the tree window is recreated.
void petalsReset(struct config *conf) {
	struct petalField *field = &conf->petalField;
	field->count = 0;
	field->drawn = 0;
	if (field->rng == 0) field->rng = (unsigned int) time(NULL) ^ 0x9e3779b9u;
}

// Put back whatever the petals were covering. Restoring in reverse order
// keeps overlapping petals correct.
void petalsRestore(struct config *conf, WINDOW* win) {
	struct petalField *field = &conf->petalField;
	if (!field->drawn || !win) return;
	for (int i = field->count - 1; i >= 0; i--) {
		struct petal *pt = &field->petals[i];
		mvwadd_wch(win, pt->y, pt->x, &pt->under);
	}
	field->drawn = 0;
}

// Move every petal one frame, spawn new ones at the top, and draw them.
void petalsAdvance(struct config *conf, WINDOW* win) {
	struct petalField *field = &conf->petalField;
	if (!win) return;
	petalsRestore(conf, win);

	int maxY, maxX;
	getmaxyx(win, maxY, maxX);
	if (maxY < 2 || maxX < 1) return;

	// move existing petals, dropping those that land or leave the window
	int kept = 0;
	for (int i = 0; i < field->count; i++) {
		struct petal pt = field->petals[i];
		if (++pt.tick >= pt.fallDelay) {
			pt.tick = 0;
			pt.y++;
			unsigned int r = petalRand(field) % 4;
			if (r == 0) pt.x += pt.sway;
			else if (r == 1) pt.x -= pt.sway;
		}
		if (pt.y >= maxY - 1 || pt.x < 0 || pt.x >= maxX) continue;
		field->petals[kept++] = pt;
	}
	field->count = kept;

	// spawn new petals along the top edge
	int target = maxX / 5;
	if (target > MAX_PETALS) target = MAX_PETALS;
	if (target < 1) target = 1;
	if (field->count < target && petalRand(field) % 2 == 0) {
		struct petal *pt = &field->petals[field->count++];
		memset(pt, 0, sizeof(*pt));
		pt->y = 0;
		pt->x = petalRand(field) % maxX;
		pt->fallDelay = 1 + petalRand(field) % 3;
		pt->sway = (petalRand(field) % 2) ? 1 : -1;
		pt->red = petalRand(field) % 3 == 0;
		static const char glyphs[] = {'*', '*', 'o', '.', ','};
		pt->glyph = glyphs[petalRand(field) % sizeof(glyphs)];
	}

	// draw, remembering what is underneath
	for (int i = 0; i < field->count; i++) {
		struct petal *pt = &field->petals[i];
		mvwin_wch(win, pt->y, pt->x, &pt->under);
		wattron(win, A_BOLD | (pt->red ? COLOR_PETAL_RED : COLOR_PETAL_PINK));
		mvwaddch(win, pt->y, pt->x, (chtype) pt->glyph);
		wattroff(win, A_BOLD | COLOR_PETAL_RED | COLOR_PETAL_PINK);
	}
	field->drawn = field->count > 0;
}

// Wait up to `seconds` for input, with petals falling meanwhile. Snip clicks are
// handled on the spot and do not extend the wait. In restart mode there is no
// deadline: only Return ends the wait.
int waitForInput(struct config *conf, struct ncursesObjects *objects, double seconds) {
	struct timespec start, now;
	clock_gettime(CLOCK_MONOTONIC, &start);
	int frameMs = conf->timeStep * 1000;
	if (frameMs < 1) frameMs = 1;

	while (true) {
		int waitMs = conf->petalsEnabled ? frameMs : 100;	// poll so resizes are noticed
		if (!conf->restart) {
			clock_gettime(CLOCK_MONOTONIC, &now);
			double remaining = seconds - ((now.tv_sec - start.tv_sec) + (now.tv_nsec - start.tv_nsec) / 1e9);
			if (remaining <= 0) return inputContinue;
			waitMs = remaining * 1000 + 1;
			if (conf->petalsEnabled && waitMs > frameMs) waitMs = frameMs;
		}
		timeout(waitMs);

		int key = wgetch(stdscr);
		int input = classifyKey(conf, objects, key);
		if (input == inputResize || input == inputQuit) return input;
		if (input == inputHandled) continue;
		if (input == inputRestart) return inputContinue;
		if (key != ERR) {
			if (!conf->restart) return inputContinue;
			continue;	// restart mode: only Return ends the wait
		}

		if (conf->petalsEnabled) {
			petalsAdvance(conf, objects->treeWin);
			update_panels();
			doupdate();
		}
	}
}

int branch(struct config *conf, struct ncursesObjects *objects, struct counters *myCounters,
		int y, int x, enum branchType type, int life, int parentNode) {
	myCounters->branches++;
	int last = parentNode;	// previous cell of this branch, or where it forked from
	int dx = 0;
	int dy = 0;
	int age = 0;
	int shootCooldown = conf->multiplier;

	while (life > 0) {
		int input = checkKeyPress(conf, objects);
		if (input == inputQuit) {
			finish(conf, myCounters);
			quit(conf, objects, 0);
		}
		if (input == inputResize) return growthResize;
		if (input == inputRestart) {
			// unwind like a resize, but main starts a fresh tree instead of a replay
			conf->restartRequested = 1;
			return growthResize;
		}

		petalsRestore(conf, objects->treeWin);	// let the tree draw over any petal
		life--;		// decrement remaining life counter
		age = conf->lifeStart - life;

		setDeltas(type, life, age, conf->multiplier, &dx, &dy);

		// Use the original tree height during replay. A resize should relocate
		// the tree, not change the random growth decisions already made.
		if (dy > 0 && y > (conf->growthHeight - 2)) dy--;

		// near-dead branch should branch into a lot of leaves
		if (life < 3) {
			if (branch(conf, objects, myCounters, y, x, dead, life, last) == growthResize)
				return growthResize;
		}

		// dying trunk should branch into a lot of leaves
		else if (type == trunk && life < (conf->multiplier + 2)) {
			if (branch(conf, objects, myCounters, y, x, dying, life, last) == growthResize)
				return growthResize;
		}

		// dying shoot should branch into a lot of leaves
		else if ((type == shootLeft || type == shootRight) && life < (conf->multiplier + 2)) {
			if (branch(conf, objects, myCounters, y, x, dying, life, last) == growthResize)
				return growthResize;
		}

		// trunks should re-branch if either randomly, or upon every multiplier steps
		else if (type == trunk && (((rnd() % 3) == 0) || (life % conf->multiplier == 0))) {

			// if trunk is branching and not about to die, create another trunk with random life
			if ((rnd() % 8 == 0) && life > 7) {
				shootCooldown = conf->multiplier * 2;
				if (branch(conf, objects, myCounters, y, x, trunk, life + (rnd() % 5 - 2), last) == growthResize)
					return growthResize;
			}

			// otherwise create a shoot
			else if (shootCooldown <= 0) {
				shootCooldown = conf->multiplier * 2;

				int shootLife = life + conf->multiplier;
				myCounters->shoots++;
				myCounters->shootCounter++;
				if (conf->verbosity) mvwprintw(objects->treeWin, 4, 5, "shoots: %02d", myCounters->shoots);

				if (branch(conf, objects, myCounters, y, x,
						(myCounters->shootCounter % 2) + 1, shootLife, last) == growthResize)
					return growthResize;
			}
		}
		shootCooldown--;

		if (conf->verbosity > 0) {
			mvwprintw(objects->treeWin, 5, 5, "dx: %02d", dx);
			mvwprintw(objects->treeWin, 6, 5, "dy: %02d", dy);
			mvwprintw(objects->treeWin, 7, 5, "type: %d", type);
			mvwprintw(objects->treeWin, 8, 5, "shootCooldown: % 3d", shootCooldown);
		}

		int fromY = y, fromX = x;
		x += dx;
		y += dy;

		chooseColor(type, objects->treeWin);
		char *branchStr = chooseString(conf, type, life, dx, dy);

		wchar_t wc = 0;
		mbrtowc(&wc, branchStr, 32, NULL);
		int width = wcwidth(wc);
		int drawIt = width > 0 && x % width == 0;
		int nodeState = 0;
		if (conf->snip) {
			attr_t nodeAttrs;
			short nodePair;
			wattr_get(objects->treeWin, &nodeAttrs, &nodePair, NULL);
			int isLeaf = life < 4 || type == dying || type == dead;
			int node = snipAddNode(conf, y, x, last, isLeaf, drawIt, branchStr, nodeAttrs, nodePair,
					type, life + 1, fromY, fromX);
			if (node >= 0) {
				last = node;
				nodeState = conf->snipState.nodes[node].state;
				// a branch snipped earlier regrows here, when a replay reaches it
				if (conf->snipState.nodes[node].marked && !isLeaf) {
					if (regrowNode(conf, objects, node, 0) == growthResize) {
						free(branchStr);
						return growthResize;
					}
				}
			}
		}
		if (drawIt && nodeState == 0)
			mvwprintw(objects->treeWin, y, x, "%s", branchStr);

		wattroff(objects->treeWin, A_BOLD);
		free(branchStr);

		// Regrowth is not part of the tree's own growth, so it is not counted.
		if (conf->regrowMode == 0) myCounters->growthSteps++;
		// Growth beyond a snipped branch is invisible, so don't wait for it.
		int animate = conf->regrowMode == 1 ||
			(conf->regrowMode == 0 && myCounters->growthSteps >= myCounters->replayUntil &&
				!(conf->load && myCounters->branches < conf->targetBranchCount));
		if (conf->live && nodeState == 0 && animate) {
			if (conf->petalsEnabled) petalsAdvance(conf, objects->treeWin);
			updateScreen(conf->timeStep);
		}
	}
	return growthComplete;
}

struct messageLine {
	wchar_t *characters;
	size_t length;
	size_t capacity;
	int width;
};

struct messageLayout {
	wchar_t **lines;
	size_t count;
	size_t capacity;
	int width;
};

void freeMessageLayout(struct messageLayout *layout) {
	for (size_t i = 0; i < layout->count; i++)
		free(layout->lines[i]);
	free(layout->lines);
}

int appendToMessageLine(struct messageLine *line, wchar_t character, int width) {
	if (line->length + 1 >= line->capacity) {
		size_t capacity = line->capacity ? line->capacity * 2 : 32;
		if (capacity > SIZE_MAX / sizeof(*line->characters)) return 1;

		wchar_t *characters = realloc(line->characters, capacity * sizeof(*characters));
		if (!characters) return 1;

		line->characters = characters;
		line->capacity = capacity;
	}

	line->characters[line->length++] = character;
	line->characters[line->length] = L'\0';
	line->width += width;
	return 0;
}

int addMessageLine(struct messageLayout *layout, struct messageLine *line) {
	if (layout->count == layout->capacity) {
		size_t capacity = layout->capacity ? layout->capacity * 2 : 8;
		if (capacity > SIZE_MAX / sizeof(*layout->lines)) return 1;

		wchar_t **lines = realloc(layout->lines, capacity * sizeof(*lines));
		if (!lines) return 1;

		layout->lines = lines;
		layout->capacity = capacity;
	}

	wchar_t *characters = malloc((line->length + 1) * sizeof(*characters));
	if (!characters) return 1;
	if (line->length) memcpy(characters, line->characters, line->length * sizeof(*characters));
	characters[line->length] = L'\0';

	layout->lines[layout->count++] = characters;
	if (line->width > layout->width) layout->width = line->width;
	line->length = 0;
	line->width = 0;
	return 0;
}

void normalizeMessageCharacter(wchar_t *character, int *width) {
	if (iswcntrl(*character) || (*width = wcwidth(*character)) < 0) {
		*character = L'?';
		*width = 1;
	}
}

int appendWrappedCharacter(struct messageLayout *layout, struct messageLine *line,
		wchar_t character, int maxWidth) {
	int width;
	normalizeMessageCharacter(&character, &width);
	if (width > maxWidth) {
		character = L'?';
		width = 1;
	}

	if (width > 0 && line->width > 0 && line->width + width > maxWidth) {
		if (addMessageLine(layout, line) != 0) return 1;
	}

	return appendToMessageLine(line, character, width);
}

int appendMessageWord(struct messageLayout *layout, struct messageLine *line,
		const struct messageLine *word, int addSpace, int maxWidth) {
	int wordWidth = 0;
	for (size_t i = 0; i < word->length; i++) {
		wchar_t character = word->characters[i];
		int width;
		normalizeMessageCharacter(&character, &width);
		if (width > maxWidth) width = 1;
		wordWidth += width;
	}

	if (addSpace && line->length) {
		if (line->width + 1 + wordWidth > maxWidth) {
			if (addMessageLine(layout, line) != 0) return 1;
		} else if (appendToMessageLine(line, L' ', 1) != 0) {
			return 1;
		}
	}

	for (size_t i = 0; i < word->length; i++) {
		if (appendWrappedCharacter(layout, line, word->characters[i], maxWidth) != 0)
			return 1;
	}
	return 0;
}

int flushMessageWord(struct messageLayout *layout, struct messageLine *line,
		struct messageLine *word, int *addSpace, int maxWidth) {
	if (!word->length) return 0;
	if (appendMessageWord(layout, line, word, *addSpace, maxWidth) != 0) return 1;

	word->length = 0;
	word->width = 0;
	*addSpace = 0;
	return 0;
}

// Wrap UTF-8 message text before creating windows so layout and rendering use
// the same display widths. Horizontal whitespace becomes one separator; newlines
// and blank lines are preserved.
int layoutMessage(const char *message, int maxWidth, struct messageLayout *layout) {
	struct messageLine line = {0};
	struct messageLine word = {0};
	mbstate_t state = {0};
	const char *cursor = message;
	int addSpace = 0;
	int previousWasCarriageReturn = 0;

	while (*cursor) {
		wchar_t character;
		size_t bytes = mbrtowc(&character, cursor, MB_CUR_MAX, &state);
		if (bytes == (size_t) -1 || bytes == (size_t) -2) {
			character = L'?';
			bytes = 1;
			memset(&state, 0, sizeof(state));
		} else if (bytes == 0) {
			break;
		}
		cursor += bytes;

		if (character == L'\r' || character == L'\n') {
			if (character == L'\n' && previousWasCarriageReturn) {
				previousWasCarriageReturn = 0;
				continue;
			}
			if (flushMessageWord(layout, &line, &word, &addSpace, maxWidth) != 0 ||
					addMessageLine(layout, &line) != 0)
				goto error;
			previousWasCarriageReturn = character == L'\r';
			addSpace = 0;
			continue;
		}
		previousWasCarriageReturn = 0;

		if (iswspace(character)) {
			if (flushMessageWord(layout, &line, &word, &addSpace, maxWidth) != 0)
				goto error;
			addSpace = line.length > 0;
			continue;
		}

		int width = wcwidth(character);
		if (appendToMessageLine(&word, character, width > 0 ? width : 0) != 0)
			goto error;
	}

	if (flushMessageWord(layout, &line, &word, &addSpace, maxWidth) != 0)
		goto error;
	if (line.length || !layout->count) {
		if (addMessageLine(layout, &line) != 0) goto error;
	}

	free(line.characters);
	free(word.characters);
	return 0;

error:
	free(line.characters);
	free(word.characters);
	freeMessageLayout(layout);
	memset(layout, 0, sizeof(*layout));
	return 1;
}

// Create ncurses windows to contain the already-laid-out message and its box.
int createMessageWindows(struct ncursesObjects *objects, int contentWidth, int contentHeight) {
	int maxY, maxX;
	getmaxyx(stdscr, maxY, maxX);

	// A border needs two columns on each side and two rows for its top and
	// bottom. Refuse to create it if the terminal cannot contain one.
	if (maxX < 5 || maxY < 3) {
		fprintf(stderr, "error: terminal is too small to display the message\n");
		return 1;
	}

	int borderWidth = contentWidth + 4;
	int borderHeight = contentHeight + 2;
	int borderY = (maxY * 7) / 10 - 1;
	int borderX = (maxX * 7) / 10 - 2;

	if (borderY < 0) borderY = 0;
	if (borderX < 0) borderX = 0;
	if (borderY + borderHeight > maxY) borderY = maxY - borderHeight;
	if (borderX + borderWidth > maxX) borderX = maxX - borderWidth;

	WINDOW* messageBorderWin = newwin(borderHeight, borderWidth, borderY, borderX);
	if (!messageBorderWin) {
		fprintf(stderr, "error: could not create the message border window\n");
		return 1;
	}

	// Keep one blank column between each border and the content window.
	WINDOW* messageWin = newwin(contentHeight, contentWidth, borderY + 1, borderX + 2);
	if (!messageWin) {
		delwin(messageBorderWin);
		fprintf(stderr, "error: could not create the message window\n");
		return 1;
	}

	// Draw the box before exposing the windows through the object structure.
	wattron(messageBorderWin, COLOR_TEXT | A_BOLD);
	wborder(messageBorderWin, '|', '|', '-', '-', '+', '+', '+', '+');

	PANEL* messageBorderPanel = new_panel(messageBorderWin);
	if (!messageBorderPanel) {
		delwin(messageWin);
		delwin(messageBorderWin);
		fprintf(stderr, "error: could not create the message border panel\n");
		return 1;
	}

	PANEL* messagePanel = new_panel(messageWin);
	if (!messagePanel) {
		del_panel(messageBorderPanel);
		delwin(messageWin);
		delwin(messageBorderWin);
		fprintf(stderr, "error: could not create the message panel\n");
		return 1;
	}

	objects->messageBorderWin = messageBorderWin;
	objects->messageWin = messageWin;
	objects->messageBorderPanel = messageBorderPanel;
	objects->messagePanel = messagePanel;
	return 0;
}

int drawMessage(const struct config *conf, struct ncursesObjects *objects, const char* message) {
	if (!message) return 1;

	int maxY, maxX;
	getmaxyx(stdscr, maxY, maxX);
	if (maxX < 5 || maxY < 3) {
		fprintf(stderr, "error: terminal is too small to display the message\n");
		return 1;
	}

	int maxContentWidth = (maxX - 4) / 4;
	if (maxContentWidth < 1) maxContentWidth = 1;

	struct messageLayout layout = {0};
	if (layoutMessage(message, maxContentWidth, &layout) != 0) {
		fprintf(stderr, "error: could not lay out the message\n");
		return 1;
	}

	int contentWidth = layout.width ? layout.width : 1;
	int contentHeight = layout.count > (size_t) (maxY - 2)
		? maxY - 2
		: (int) layout.count;
	if (createMessageWindows(objects, contentWidth, contentHeight) != 0) {
		freeMessageLayout(&layout);
		return 1;
	}

	for (int y = 0; y < contentHeight; y++)
		mvwaddnwstr(objects->messageWin, y, 0, layout.lines[y], -1);

	// Make clipping visible instead of silently dropping lines on short terminals.
	if (layout.count > (size_t) contentHeight) {
		const char *marker = contentWidth >= 3 ? "..." : ".";
		int markerX = contentWidth - (int) strlen(marker);
		mvwaddnstr(objects->messageWin, contentHeight - 1, markerX, marker, -1);
	}

	if (conf->verbosity >= 2)
		mvwprintw(objects->treeWin, 11, 5, "message lines: %zu", layout.count);

	freeMessageLayout(&layout);
	return 0;
}

void setBaseGeometry(struct config *conf) {
	int rows, cols;
	switch(conf->baseType) {
	case 1:
		conf->baseWidth = 31;
		conf->baseHeight = 4;
		break;
	case 2:
		conf->baseWidth = 15;
		conf->baseHeight = 3;
		break;
	default:
		conf->baseWidth = 0;
		conf->baseHeight = 0;
		break;
	}

	getmaxyx(stdscr, rows, cols);
	if (conf->automaticBasePosition) {
		// A base wider or taller than the terminal cannot be placed in a
		// curses window. Hide it until the terminal is large enough again.
		if (conf->baseWidth > cols || conf->baseHeight > rows) {
			conf->baseWidth = 0;
			conf->baseHeight = 0;
		}
		conf->baseOriginY = rows - conf->baseHeight;
		conf->baseOriginX = (cols / 2) - (conf->baseWidth / 2);
	}
}

void init(struct config *conf, struct ncursesObjects *objects, int resizing) {
	if (resizing) {
		struct winsize terminalSize;
		if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &terminalSize) == 0 &&
				terminalSize.ws_row > 0 && terminalSize.ws_col > 0) {
			int currentRows, currentColumns;
			getmaxyx(stdscr, currentRows, currentColumns);
			if (currentRows != terminalSize.ws_row || currentColumns != terminalSize.ws_col)
				resizeterm(terminalSize.ws_row, terminalSize.ws_col);
		} else {
			resizeterm(0, 0);
		}
		clearok(curscr, TRUE);
		erase();
	} else {
		savetty();	// save terminal settings
		initscr();	// init ncurses screen
		noecho();	// don't echo input to screen
		curs_set(0);	// make cursor invisible
		cbreak();	// don't wait for new line to grab user input
		nodelay(stdscr, TRUE);	// force getch to be a non-blocking call
		keypad(stdscr, TRUE);

		// if terminal has color capabilities, use them
		if (has_colors()) {
			start_color();

			// use native background color when possible
			int bg = COLOR_BLACK;
			if (use_default_colors() != ERR) bg = -1;

			if (conf->useTheme) {
				initThemePairs(conf, bg);
			} else {
			// initialize color pairs
			int warnedAlready = 0;
			for(int id = 1; id <= 4; id++) {
				int color_id = conf->colors[id-1];

				// restrict color pallete in non-256color terminals
				if (COLORS < 256) {
					init_pair(id, color_id % 8, bg);
				} else {
					init_pair(id, color_id, bg);
				}

				if (!warnedAlready && COLORS < 256 && color_id >= 8) {
					endwin();
					printf("Warning: defaulting to 8-color support.\n");
					warnedAlready = 1;
					doupdate();
				}
			}

			// initialize COLOR_TEXT pair
			if (COLORS < 256) {
				init_pair(5, 7, bg);
			}
			else {
				init_pair(5, 8, bg);
			}

			// initialize petal pairs: pink and red
			if (COLORS < 256) {
				init_pair(6, COLOR_MAGENTA, bg);
				init_pair(7, COLOR_RED, bg);
			}
			else {
				init_pair(6, 218, bg);
				init_pair(7, 196, bg);
			}
			}
		} else {
			printf("%s", "Warning: terminal does not have color support.\n");
		}
	}

	nodelay(stdscr, TRUE);
	keypad(stdscr, TRUE);
	if (conf->snip) {
		// Ask for every button event, not just the ones used: ncurses can stall
		// on events that are reported by the terminal but not in the mask.
		mousemask(ALL_MOUSE_EVENTS, NULL);
		mouseinterval(0);	// report presses immediately
	}
	setBaseGeometry(conf);
	if (!resizing) conf->growthHeight = conf->baseOriginY;

	// define and draw windows, then create panels
	drawWins(conf, objects);
	petalsReset(conf);
	if (!resizing) snipReset(conf);
	drawMessage(conf, objects, conf->message);

	// If -T ROW,COL is specified then display the text in the windows
	if (conf->textOriginY >= 0 && conf->textOriginX >= 0) {
		mvprintw(conf->textOriginY, conf->textOriginX, "%s", conf->text);
		mvwprintw(objects->treeWin, conf->textOriginY, conf->textOriginX, "%s", conf->text);
	}
}

int growTree(struct config *conf, struct ncursesObjects *objects, struct counters *myCounters,
		int replayUntil) {
	int maxY, maxX;
	getmaxyx(objects->treeWin, maxY, maxX);

	// Reset deterministic state before an initial draw or replay.
	myCounters->shoots = 0;
	myCounters->branches = 0;
	myCounters->shootCounter = rand();
	myCounters->growthSteps = 0;
	myCounters->replayUntil = replayUntil;
	snipClearNodes(conf);

	if (conf->verbosity > 0) {
		mvwprintw(objects->treeWin, 2, 5, "maxX: %03d, maxY: %03d", maxX, maxY);
	}

	int result = branch(conf, objects, myCounters, conf->baseOriginY - 1,
			conf->baseOriginX + conf->baseWidth / 2, trunk, conf->lifeStart, -1);
	if (result == growthResize) return result;

	if (conf->snip) {
		petalsRestore(conf, objects->treeWin);
		snipRedraw(conf, objects->treeWin);
	}
	update_panels();
	doupdate();
	return growthComplete;
}

// Replay the current tree after a resize. Re-seeding and replaying its completed
// growth steps reconstructs the same shape at the new window position.
void redrawCurrentTree(struct config *conf, struct ncursesObjects *objects,
		struct counters *myCounters) {
	int result = growthResize;
	int replayUntil = myCounters->growthSteps;
	while (result == growthResize && !conf->restartRequested) {
		srand(conf->seed);
		init(conf, objects, 1);
		result = growTree(conf, objects, myCounters, replayUntil);
		// A second resize can interrupt replay before it reaches the saved
		// progress. Keep replaying to that checkpoint rather than treating the
		// partial reconstruction as the tree's new growth state.
		if (result == growthResize && myCounters->growthSteps > replayUntil)
			replayUntil = myCounters->growthSteps;
	}
}

// Pick a new seed for the next tree. Kept in conf->seed so that a resize replay
// rebuilds this tree rather than an earlier one. Uses the clock's nanoseconds so
// two restarts in the same second still differ.
void reseed(struct config *conf) {
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	conf->seed = (int) ((ts.tv_nsec ^ ts.tv_sec) & 0x7fffffff);
	if (conf->seed == 0) conf->seed = 1;
	srand(conf->seed);
}

// print stdscr to terminal window
void printstdscr(void) {
	int maxY, maxX;
	getmaxyx(stdscr, maxY, maxX);

	// loop through each character on stdscr
	for (int y = 0; y < maxY; y++) {
		for (int x = 0; x < maxX; x++) {
			// grab cchar_t from stdscr
			cchar_t c;
			mvwin_wch(stdscr, y, x, &c);

			// grab wchar_t from cchar_t
			wchar_t wch[128] = {0};
			attr_t attrs;
			short color_pair;
			getcchar(&c, wch, &attrs, &color_pair, 0);

			short fg;
			short bg;
			pair_content(color_pair, &fg, &bg);

			// enable bold if needed
			if(attrs & A_BOLD) printf("\033[1m");
			else printf("\033[0m");

			// enable correct color
			if (fg <= 0) printf("\033[0m");
			else if (fg >= 16) printf("\033[38;5;%him", fg);
			else if (fg <= 7) printf("\033[3%him", fg);
			else if (fg >= 8) printf("\033[9%him", fg - 8);

			// print wchar
			printf("%ls", wch);

			// if we're on the last char in the row, print a newline
			if (x == maxX - 1)
				printf("\n");

			short clen = wcslen(wch);
			short cwidth = 0;
			for (int i = 0; i < clen; ++i)
				cwidth += wcwidth(wch[i]);

			if (cwidth > 1)
				x += cwidth - 1;
		}
	}

	printf("\033[0m\n");
}

// ---- themes ----

static const char* const themeKeys[THEME_COLORS] = {
	"leaf_dark", "wood_dark", "leaf_light", "wood_light", "text", "petal_pink", "petal_red"
};

// The classic colours, as palette indices (text and petals are the 256-colour ones).
static const struct theme themeClassic = {{
	{-1, 2}, {-1, 3}, {-1, 10}, {-1, 11}, {-1, 8}, {-1, 218}, {-1, 196}
}};

// Built in: the Forest palette used across this machine's terminal setup.
static const struct theme themeForest = {{
	{0x7fbf4d, 0}, {-1, 94}, {0xa6e05a, 0}, {0xd9b45a, 0},
	{0x3f5f52, 0}, {0xe8a0b8, 0}, {0xe0694f, 0}
}};

static int themeNameValid(const char* name) {
	size_t n = strlen(name);
	if (n == 0 || n > 40) return 0;
	for (size_t i = 0; i < n; i++)
		if (!isalnum((unsigned char)name[i]) && name[i] != '-' && name[i] != '_') return 0;
	return 1;
}

// Directory holding user themes: $XDG_CONFIG_HOME/cbonsai/themes or ~/.config/cbonsai/themes.
static int themeDir(char* out, size_t size) {
	const char* xdg = getenv("XDG_CONFIG_HOME");
	const char* home = getenv("HOME");
	int n;
	if (xdg && *xdg) n = snprintf(out, size, "%s/cbonsai/themes", xdg);
	else if (home && *home) n = snprintf(out, size, "%s/.config/cbonsai/themes", home);
	else return 0;
	return n > 0 && (size_t)n < size;
}

// Parse "#rrggbb" or a palette index 0-255. Returns 1 on success.
static int parseThemeColor(const char* text, struct themeColor* out) {
	if (text[0] == '#') {
		if (strlen(text) != 7) return 0;
		for (int i = 1; i < 7; i++) if (!isxdigit((unsigned char)text[i])) return 0;
		out->rgb = (int)strtol(text + 1, NULL, 16);
		out->index = 0;
		return 1;
	}
	char* end;
	errno = 0;
	long v = strtol(text, &end, 10);
	if (end == text || *end != '\0' || errno == ERANGE || v < 0 || v > 255) return 0;
	out->rgb = -1;
	out->index = (int)v;
	return 1;
}

// Load a theme file; keys it does not set keep the classic colours.
// Returns 0 on success, otherwise prints an error and returns -1.
static int loadThemeFile(const char* path, const char* name, struct theme* theme) {
	FILE* f = fopen(path, "r");
	if (!f) {
		printf("error: unknown theme '%s' (try --theme list)\n", name);
		return -1;
	}
	*theme = themeClassic;
	char line[256];
	int lineNo = 0;
	while (fgets(line, sizeof(line), f)) {
		lineNo++;
		char* p = line;
		while (isspace((unsigned char)*p)) p++;
		if (*p == '\0' || *p == '#') continue;
		char* eq = strchr(p, '=');
		if (!eq) {
			printf("error: %s:%d: expected key = value\n", path, lineNo);
			fclose(f);
			return -1;
		}
		*eq = '\0';
		char* key = p;
		char* value = eq + 1;
		char* e = key + strlen(key);
		while (e > key && isspace((unsigned char)e[-1])) *--e = '\0';
		while (isspace((unsigned char)*value)) value++;
		e = value + strlen(value);
		while (e > value && isspace((unsigned char)e[-1])) *--e = '\0';
		int slot = -1;
		for (int i = 0; i < THEME_COLORS; i++)
			if (strcmp(key, themeKeys[i]) == 0) slot = i;
		if (slot < 0) {
			printf("error: %s:%d: unknown key '%s'\n", path, lineNo, key);
			fclose(f);
			return -1;
		}
		if (!parseThemeColor(value, &theme->c[slot])) {
			printf("error: %s:%d: invalid colour '%s' (use #rrggbb or 0-255)\n", path, lineNo, value);
			fclose(f);
			return -1;
		}
	}
	fclose(f);
	return 0;
}

// Resolve --theme NAME. "classic" leaves useTheme off. Returns 0 on success.
static int selectTheme(struct config* conf, const char* name) {
	if (strcmp(name, "classic") == 0) {
		conf->useTheme = 0;
		return 0;
	}
	if (strcmp(name, "forest") == 0) {
		conf->theme = themeForest;
		conf->useTheme = 1;
		return 0;
	}
	char dir[PATH_MAX];
	char path[PATH_MAX];
	if (!themeNameValid(name)) {
		printf("error: invalid theme name: '%s'\n", name);
		return -1;
	}
	if (!themeDir(dir, sizeof(dir)) || snprintf(path, sizeof(path), "%s/%s.theme", dir, name) >= (int)sizeof(path)) {
		printf("error: cannot locate the theme directory\n");
		return -1;
	}
	if (loadThemeFile(path, name, &conf->theme) != 0) return -1;
	conf->useTheme = 1;
	return 0;
}

static void listThemes(void) {
	printf("classic  (built in, the default)\nforest   (built in)\n");
	char dir[PATH_MAX];
	if (!themeDir(dir, sizeof(dir))) return;
	DIR* d = opendir(dir);
	if (!d) return;
	struct dirent* ent;
	while ((ent = readdir(d)) != NULL) {
		size_t n = strlen(ent->d_name);
		if (n > 6 && strcmp(ent->d_name + n - 6, ".theme") == 0) {
			char base[256];
			snprintf(base, sizeof(base), "%.*s", (int)(n - 6), ent->d_name);
			if (themeNameValid(base)) printf("%s  (%s/%s)\n", base, dir, ent->d_name);
		}
	}
	closedir(d);
}

// Closest xterm-256 palette index (6x6x6 cube or grey ramp) to 0xRRGGBB.
static int nearest256(int rgb) {
	static const int levels[6] = {0, 95, 135, 175, 215, 255};
	int r = (rgb >> 16) & 255, g = (rgb >> 8) & 255, b = rgb & 255;
	int best = 16, bestDist = INT_MAX;
	int comp[3] = {r, g, b}, cube[3] = {0, 0, 0};
	for (int k = 0; k < 3; k++) {
		int bd = INT_MAX;
		for (int i = 0; i < 6; i++) {
			int d = abs(comp[k] - levels[i]);
			if (d < bd) { bd = d; cube[k] = i; }
		}
	}
	best = 16 + 36 * cube[0] + 6 * cube[1] + cube[2];
	bestDist = 0;
	for (int k = 0; k < 3; k++) {
		int d = comp[k] - levels[cube[k]];
		bestDist += d * d;
	}
	// a clearly coloured value must not collapse to a grey
	int hi = r > g ? (r > b ? r : b) : (g > b ? g : b);
	int lo = r < g ? (r < b ? r : b) : (g < b ? g : b);
	if (hi - lo > 20) return best;
	for (int i = 0; i < 24; i++) {
		int v = 8 + 10 * i;
		int d = (r - v) * (r - v) + (g - v) * (g - v) + (b - v) * (b - v);
		if (d < bestDist) { bestDist = d; best = 232 + i; }
	}
	return best;
}

// Set colour pairs 1-7 from a theme. RGB colours use the nearest standard
// 256-colour palette entry: redefining palette slots is not honoured by every
// terminal (it leaves the slots at their default light greys).
static void initThemePairs(const struct config* conf, int bg) {
	for (int i = 0; i < THEME_COLORS; i++) {
		int idx;
		const struct themeColor* c = &conf->theme.c[i];
		if (conf->colorsGiven && i < 4) idx = conf->colors[i];
		else if (c->rgb < 0) idx = c->index;
		else idx = nearest256(c->rgb);
		if (COLORS < 256) idx %= 8;
		init_pair(i + 1, idx, bg);
	}
}

char* createDefaultCachePath(void) {
	char* result;
	size_t envlen;
	char* toAppend;

	// follow XDG Base Directory Specification for default cache file path
	const char* env_XDG_CACHE_HOME = getenv("XDG_CACHE_HOME");
	if (env_XDG_CACHE_HOME && (envlen = strlen(env_XDG_CACHE_HOME))) {
		toAppend = "/cbonsai";

		// create result buffer
		result = malloc(envlen + strlen(toAppend) + 1);
		strncpy(result, env_XDG_CACHE_HOME, envlen);
		strcpy(result + envlen, toAppend);
		return result;
	}

	// if we don't have $XDG_CACHE_HOME, try $HOME
	const char* env_HOME = getenv("HOME");
	if (env_HOME && (envlen = strlen(env_HOME))) {
		toAppend = "/.cache/cbonsai";

		// create result buffer
		result = malloc(envlen + strlen(toAppend) + 1);
		strncpy(result, env_HOME, envlen);
		strcpy(result + envlen, toAppend);
		return result;
	}

	// if we also don't have $HOME, just use ./cbonsai
	toAppend = "cbonsai";
	result = malloc(strlen(toAppend) + 1);
	strcpy(result, toAppend);
	return result;
}

/* Parse a string like "10,20" and set the values in the corresponding row and col args.
 * Returns 0 on errors and 1 on success.
 */
int parse_rowcol(const char *rowcol, int *row, int *col) {
	char *end;
	errno = 0;
	long parsedRow = strtol(rowcol, &end, 10);
	if (end == rowcol || *end != ',' || errno == ERANGE || parsedRow < 0 || parsedRow > INT_MAX)
		return 0;

	const char *column = end + 1;
	errno = 0;
	long parsedCol = strtol(column, &end, 10);
	if (end == column || *end != '\0' || errno == ERANGE || parsedCol < 0 || parsedCol > INT_MAX)
		return 0;

	*row = (int) parsedRow;
	*col = (int) parsedCol;
	return 1;
}

char *slurp_stdin(void) {
	size_t capacity = 2048;
	size_t length = 0;
	char *buf = malloc(capacity);
	if (!buf) return NULL;

	while (true) {
		if (length + 1 == capacity) {
			if (capacity > SIZE_MAX / 2) {
				free(buf);
				return NULL;
			}
			capacity *= 2;
			char *newBuf = realloc(buf, capacity);
			if (!newBuf) {
				free(buf);
				return NULL;
			}
			buf = newBuf;
		}

		size_t count = fread(buf + length, 1, capacity - length - 1, stdin);
		length += count;
		if (ferror(stdin)) {
			free(buf);
			return NULL;
		}
		if (feof(stdin)) {
			buf[length] = '\0';
			return buf;
		}
	}
}

int main(int argc, char* argv[]) {
	setlocale(LC_ALL, "");
	signal(SIGWINCH, markResize);

	struct config conf = {
		.restart = 0,
		.snip = 0,
		.petalsEnabled = 0,
		.live = 0,
		.infinite = 0,
		.screensaver = 0,
		.printTree = 0,
		.verbosity = 0,
		.lifeStart = 32,
		.multiplier = 5,
		.baseType = 1,
		.baseWidth = 0,
		.baseOriginY = -1,
		.baseOriginX = -1,
		.automaticBasePosition = 1,
		.growthHeight = 0,
		.textOriginY = -1,  // will be >= 0 if the -T option is used
		.textOriginX = -1,  // will be >= 0 if the -T option is used
		.seed = 0,
		.leavesSize = 0,
		.save = 0,
		.load = 0,
		.targetBranchCount = 0,

		.timeWait = 4,
		.timeStep = 0.03,

		.message = NULL,
		.text = NULL,
		.leaves = {0},
		.colors = {0, 0, 0, 0},
		.saveFile = createDefaultCachePath(),
		.loadFile = createDefaultCachePath(),
	};

	struct option long_options[] = {
		{"live", no_argument, NULL, 'l'},
		{"time", required_argument, NULL, 't'},
		{"infinite", no_argument, NULL, 'i'},
		{"wait", required_argument, NULL, 'w'},
		{"screensaver", no_argument, NULL, 'S'},
		{"message", required_argument, NULL, 'm'},
		{"text-origin", required_argument, NULL, 'T'},
		{"base", required_argument, NULL, 'b'},
		{"geometry", required_argument, NULL, 'g'},
		{"leaf", required_argument, NULL, 'c'},
		{"colors", required_argument, NULL, 'k'},
		{"theme", required_argument, NULL, 'y'},
		{"multiplier", required_argument, NULL, 'M'},
		{"life", required_argument, NULL, 'L'},
		{"snip", no_argument, NULL, 'n'},
		{"petals", no_argument, NULL, 'P'},
		{"restart", no_argument, NULL, 'R'},
		{"print", required_argument, NULL, 'p'},
		{"seed", required_argument, NULL, 's'},
		{"save", required_argument, NULL, 'W'},
		{"load", required_argument, NULL, 'C'},
		{"verbose", no_argument, NULL, 'v'},
		{"help", no_argument, NULL, 'h'},
		{"version", no_argument, NULL, 'V'},
		{0, 0, 0, 0}
	};

	struct ncursesObjects objects = { NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL };

	char leavesInput[128] = "&";
	char colorsInput[128] = "2,3,10,11";
	char themeInput[64] = "classic";

	// parse arguments
	int option_index = 0;
	int c;
	while ((c = getopt_long(argc, argv, ":lt:iw:Sm:T:b:g:c:k:y:M:L:npPRs:C:W:vVh", long_options, &option_index)) != -1) {
		switch (c) {
		case 'l':
			conf.live = 1;
			break;
		case 't':
			if (strtof(optarg, NULL) != 0) conf.timeStep = strtof(optarg, NULL);
			else {
				printf("error: invalid step time: '%s'\n", optarg);
				quit(&conf, &objects, 1);
			}
			if (conf.timeStep < 0) {
				printf("error: invalid step time: '%s'\n", optarg);
				quit(&conf, &objects, 1);
			}
			break;
		case 'i':
			conf.infinite = 1;
			break;
		case 'w':
			if (strtold(optarg, NULL) != 0) conf.timeWait = strtod(optarg, NULL);
			else {
				printf("error: invalid wait time: '%s'\n", optarg);
				quit(&conf, &objects, 1);
			}
			if (conf.timeWait < 0) {
				printf("error: invalid wait time: '%s'\n", optarg);
				quit(&conf, &objects, 1);
			}
			break;
		case 'S':
			conf.live = 1;
			conf.infinite = 1;

			conf.save = 1;
			conf.load = 1;

			conf.screensaver = 1;
			break;
		case 'm':
			conf.message = optarg;
			break;
		case 'T':
			if (!parse_rowcol(optarg, &conf.textOriginY, &conf.textOriginX)) {
				printf("error: failed parsing row,col: '%s'\n", optarg);
				quit(&conf, &objects, 1);
			}
			conf.text = slurp_stdin();
			if (conf.text == NULL) {
				printf("error: Failed reading text from stdin!\n");
				quit(&conf, &objects, 1);
			}
			if (!freopen(ctermid(NULL), "r", stdin)) {
				perror("error freopen process tty: ");
				quit(&conf, &objects, 1);
			}
			break;
		case 'b':
                        /* 0 can legitimately be returned, so we cannot check wether
                           strtold(optarg, NULL) != 0.  We need to set errno to zero
                           before the conversion attempt, and check it it changed
                           afterwards. */
                        errno = 0;
                        strtold(optarg, NULL);
                        if (!errno) conf.baseType = strtod(optarg, NULL);
			else {
				printf("error: invalid base index: '%s'\n", optarg);
				quit(&conf, &objects, 1);
			}
			break;
		case 'g':
			if (!parse_rowcol(optarg, &conf.baseOriginY, &conf.baseOriginX)) {
				printf("error: failed parsing row,col: '%s'\n", optarg);
				quit(&conf, &objects, 1);
			}
			conf.automaticBasePosition = 0;
			break;
		case 'c':
			strncpy(leavesInput, optarg, sizeof(leavesInput) - 1);
			leavesInput[sizeof(leavesInput) - 1] = '\0';
			break;
		case 'k':
			strncpy(colorsInput, optarg, sizeof(colorsInput) - 1);
			colorsInput[sizeof(colorsInput) - 1] = '\0';
			conf.colorsGiven = 1;
			break;
		case 'y':
			if (strcmp(optarg, "list") == 0) {
				listThemes();
				quit(&conf, &objects, 0);
			}
			strncpy(themeInput, optarg, sizeof(themeInput) - 1);
			themeInput[sizeof(themeInput) - 1] = '\0';
			break;
		case 'M':
			if (strtold(optarg, NULL) != 0) conf.multiplier = strtod(optarg, NULL);
			else {
				printf("error: invalid multiplier: '%s'\n", optarg);
				quit(&conf, &objects, 1);
			}
			if (conf.multiplier < 0) {
				printf("error: invalid multiplier: '%s'\n", optarg);
				quit(&conf, &objects, 1);
			}
			break;
		case 'L':
			if (strtold(optarg, NULL) != 0) conf.lifeStart = strtod(optarg, NULL);
			else {
				printf("error: invalid initial life: '%s'\n", optarg);
				quit(&conf, &objects, 1);
			}
			if (conf.lifeStart < 0) {
				printf("error: invalid initial life: '%s'\n", optarg);
				quit(&conf, &objects, 1);
			}
			break;
		case 'p':
			conf.printTree = 1;
			break;
		case 'R':
			conf.restart = 1;
			conf.infinite = 1;
			break;
		case 'n':
			conf.snip = 1;
			break;
		case 'P':
			conf.petalsEnabled = 1;
			conf.live = 1;	// petals fall while the tree grows
			break;
		case 's':
			if (strtold(optarg, NULL) != 0) conf.seed = strtod(optarg, NULL);
			else {
				printf("error: invalid seed: '%s'\n", optarg);
				quit(&conf, &objects, 1);
			}
			if (conf.seed < 0) {
				printf("error: invalid seed: '%s'\n", optarg);
				quit(&conf, &objects, 1);
			}
			break;
		case 'W':
			// skip argument if it's actually an option
			if (optarg[0] == '-') optind -= 1;
			else {
				free(conf.saveFile);
				size_t bufsize = strlen(optarg) + 1;
				conf.saveFile = malloc(bufsize);
				strncpy(conf.saveFile, optarg, bufsize - 1);
				conf.saveFile[bufsize - 1] = '\0';
			}

			conf.save = 1;
			break;
		case 'C':
			// skip argument if it's actually an option
			if (optarg[0] == '-') optind -= 1;
			else {
				free(conf.loadFile);
				size_t bufsize = strlen(optarg) + 1;
				conf.loadFile = malloc(bufsize);
				strncpy(conf.loadFile, optarg, bufsize - 1);
				conf.loadFile[bufsize - 1] = '\0';
			}

			conf.load = 1;
			break;
		case 'v':
			conf.verbosity++;
			break;

		// option has required argument, but it was not given
		case ':':
			switch (optopt) {
			case 'W':
				conf.save = 1;
				break;
			case 'C':
				conf.load = 1;
				break;
			default:
				printf("error: option requires an argument -- '%c'\n", optopt);
				printHelp();
				return 0;
				break;
			}
			break;

		// invalid option was given
		case '?':
			printf("error: invalid option -- '%c'\n", optopt);
			printHelp();
			return 0;
			break;

		case 'h':
			printHelp();
			return 0;
			break;

		case 'V':
			printf("cbonsai %s\n", CBONSAI_VERSION);
			return 0;
		}
	}

	if (selectTheme(&conf, themeInput) != 0) quit(&conf, &objects, 1);

	// delimit leaves on "," and add each token to the leaves[] list
	char *token = strtok(leavesInput, ",");
	while (token != NULL) {
		if (conf.leavesSize < 100) conf.leaves[conf.leavesSize] = token;
		token = strtok(NULL, ",");
		conf.leavesSize++;
	}

	// delimit colors on "," and add each color to the colors[] list
	token = strtok(colorsInput, ",");
	for(int i = 0; i<4; i++) {
		if (token == NULL) {
			printf("error: too few color indices provided\n");
			quit(&conf, &objects, 1);
		}
		char* temp;
		errno = 0;

		// parse each number
		long parsed = strtol(token, &temp, 0);
		if (temp == token || *temp != '\0' || errno == ERANGE || parsed < 0 || parsed >= 256) {
			printf("error: invalid color index: '%s'\n", token);
			quit(&conf, &objects, 1);
		} else {
			// add to list and continue
			conf.colors[i] = parsed;
			token = strtok(NULL, ",");
		}
	}
	if (token != NULL) {
		printf("error: too many color indices provided\n");
		quit(&conf, &objects, 1);
	}

	if (conf.load)
		loadFromFile(&conf);

	// seed random number generator
	if (conf.seed == 0) conf.seed = time(NULL);
	srand(conf.seed);

	struct counters myCounters;
	conf.counters = &myCounters;

	do {
		init(&conf, &objects, 0);
		int result = growTree(&conf, &objects, &myCounters, 0);
		if (result == growthResize && !conf.restartRequested)
			redrawCurrentTree(&conf, &objects, &myCounters);
		if (conf.restartRequested) {
			// Return was pressed while growing: drop this tree and start another
			conf.restartRequested = 0;
			reseed(&conf);
			continue;
		}
		if (conf.load) conf.targetBranchCount = 0;

		if (conf.infinite) {
			// Keep the completed tree visible until the timer expires. A resize
			// during this pause redraws the same completed tree and restarts the wait.
			while (true) {
				int input = waitForInput(&conf, &objects, conf.timeWait);
				if (input == inputQuit) {
					finish(&conf, &myCounters);
					quit(&conf, &objects, 0);
				}
				if (input == inputResize) {
					redrawCurrentTree(&conf, &objects, &myCounters);
					if (conf.restartRequested) {	// Return pressed during a replay or regrowth
						conf.restartRequested = 0;
						break;
					}
					continue;
				}
				if (input == inputHandled) continue;
				break;
			}

			// Seed the next tree independently after the current one is complete.
			reseed(&conf);
		}
	} while (conf.infinite);

	if (conf.printTree) {
		petalsRestore(&conf, objects.treeWin);
		finish(&conf, &myCounters);

		// overlay all windows onto stdscr
		if (objects.baseWin)
			overlay(objects.baseWin, stdscr);
		overlay(objects.treeWin, stdscr);
		if (objects.messageBorderWin)
			overwrite(objects.messageBorderWin, stdscr);
		if (objects.messageWin)
			overwrite(objects.messageWin, stdscr);

		printstdscr();
	} else {
		// Poll so resize events can be handled while waiting for a key.
		int pollMs = 100;
		if (conf.petalsEnabled && conf.timeStep * 1000 >= 1) pollMs = conf.timeStep * 1000;
		timeout(pollMs);
		keypad(stdscr, TRUE);
		while (true) {
			int key = wgetch(stdscr);
			if (takeResizeEvent(key)) {
				redrawCurrentTree(&conf, &objects, &myCounters);
				continue;
			}
			if (conf.snip && key == KEY_MOUSE) {
				// a window resize can arrive while a branch is regrowing
				if (classifyKey(&conf, &objects, key) == inputResize)
					redrawCurrentTree(&conf, &objects, &myCounters);
				continue;
			}
			if (key != ERR) {
				finish(&conf, &myCounters);
				break;
			}
			if (conf.petalsEnabled) {
				petalsAdvance(&conf, objects.treeWin);
				update_panels();
				doupdate();
			}
		}
	}

	quit(&conf, &objects, 0);
}
