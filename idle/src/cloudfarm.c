// cloudfarm: an idle typing game in the terminal.
//
// The corn pops words; type them before they fade to get clouds (☁).
// A cow walks from the left towards the corn; type what it says to send
// it back. If it reaches the corn, it eats it and nothing grows for a while.
// Clouds buy things: a kettle makes steam, a golem types for you, and so on.
// Type an item's name to buy it. Progress is saved; passive income keeps
// coming (in part) while the game is closed.

#define _POSIX_C_SOURCE 200809L
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <locale.h>
#include <math.h>
#include <ncurses.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "words.h"

#define CLOUD "\xe2\x98\x81"   // ☁ in UTF-8

// ---------------------------------------------------------------- config

static struct {
    double word_life, spawn_every, word_value, max_words, fly_secs;
    double cow_speed, cow_speedup, cow_push, cow_back_speed, cow_first_delay, cow_rest;
    double eat_secs, wilt_secs, shoo_value;
    double cost_growth, unlock_at, offline_cap_hours, offline_share, autosave_secs;
} cfg = {
    .word_life = 7, .spawn_every = 3.5, .word_value = 1, .max_words = 8, .fly_secs = 0.5,
    .cow_speed = 1.6, .cow_speedup = 0.25, .cow_push = 10, .cow_back_speed = 40,
    .cow_first_delay = 25, .cow_rest = 4,
    .eat_secs = 3, .wilt_secs = 60, .shoo_value = 1,
    .cost_growth = 1.15, .unlock_at = 0.5, .offline_cap_hours = 8, .offline_share = 0.5,
    .autosave_secs = 30,
};

enum { KETTLE, GOLEM, STALK, SCARECROW, SHEEP, STORM, VOLCANO, MOON, NITEMS };

typedef struct {
    const char *name;
    double cost;      // price of the first one
    double gives;     // what one gives, see 'what'
    const char *what; // printf format with gives (x100 when it has a %%)
    int n;            // how many we have
} Item;

static Item items[NITEMS] = {
    [KETTLE]    = {"kettle",    10,     0.2,  "steam: +%g" CLOUD "/s each", 0},
    [GOLEM]     = {"golem",     30,     0.7,  "types words for you, %g letters/s each", 0},
    [STALK]     = {"stalk",     75,     0.4,  "more corn: +%g%% words each", 0},
    [SCARECROW] = {"scarecrow", 150,    0.15, "the cow walks %g%% slower each", 0},
    [SHEEP]     = {"sheep",     500,    3,    "a sheep is basically a cloud: +%g" CLOUD "/s each", 0},
    [STORM]     = {"storm",     4000,   20,   "+%g" CLOUD "/s each", 0},
    [VOLCANO]   = {"volcano",   40000,  150,  "smoke counts: +%g" CLOUD "/s each", 0},
    [MOON]      = {"moon",      500000, 1200, "tides of clouds: +%g" CLOUD "/s each", 0},
};

static void cfg_set(const char *key, double v) {
    static const struct { const char *k; double *p; } keys[] = {
        {"word_life", &cfg.word_life}, {"spawn_every", &cfg.spawn_every},
        {"word_value", &cfg.word_value}, {"max_words", &cfg.max_words},
        {"fly_secs", &cfg.fly_secs}, {"cow_speed", &cfg.cow_speed},
        {"cow_speedup", &cfg.cow_speedup}, {"cow_push", &cfg.cow_push},
        {"cow_back_speed", &cfg.cow_back_speed}, {"cow_first_delay", &cfg.cow_first_delay},
        {"cow_rest", &cfg.cow_rest}, {"eat_secs", &cfg.eat_secs},
        {"wilt_secs", &cfg.wilt_secs}, {"shoo_value", &cfg.shoo_value},
        {"cost_growth", &cfg.cost_growth}, {"unlock_at", &cfg.unlock_at},
        {"offline_cap_hours", &cfg.offline_cap_hours}, {"offline_share", &cfg.offline_share},
        {"autosave_secs", &cfg.autosave_secs},
    };
    for (size_t i = 0; i < sizeof keys / sizeof *keys; i++)
        if (!strcmp(key, keys[i].k)) { *keys[i].p = v; return; }
    // item keys: kettle.cost, kettle.gives
    const char *dot = strchr(key, '.');
    if (dot)
        for (int i = 0; i < NITEMS; i++)
            if (strlen(items[i].name) == (size_t)(dot - key) && !strncmp(key, items[i].name, (size_t)(dot - key))) {
                if (!strcmp(dot + 1, "cost")) { items[i].cost = v; return; }
                if (!strcmp(dot + 1, "gives")) { items[i].gives = v; return; }
            }
    fprintf(stderr, "cloudfarm.ini: unknown key '%s' (ignored)\n", key);
}

// cloudfarm.ini: "key = number" lines, '#' comments, [sections] ignored.
// Looked for in $CLOUDFARM_INI, then the current folder, then next to the binary.
static void cfg_load(void) {
    char path[PATH_MAX];
    const char *env = getenv("CLOUDFARM_INI");
    FILE *f = NULL;
    if (env) f = fopen(env, "r");
    if (!f) f = fopen("cloudfarm.ini", "r");
    if (!f) {
        ssize_t n = readlink("/proc/self/exe", path, sizeof path - 32);
        if (n > 0) {
            path[n] = '\0';
            char *slash = strrchr(path, '/');
            if (slash) { strcpy(slash + 1, "cloudfarm.ini"); f = fopen(path, "r"); }
        }
    }
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        char *h = strchr(line, '#');
        if (h) *h = '\0';
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char *k = line, *v = eq + 1;
        while (isspace((unsigned char)*k)) k++;
        char *e = k + strlen(k);
        while (e > k && isspace((unsigned char)e[-1])) *--e = '\0';
        char *end;
        double d = strtod(v, &end);
        if (end == v || !*k) continue;
        cfg_set(k, d);
    }
    fclose(f);
}

// ---------------------------------------------------------------- state

#define MAXW 32
#define WORD_LEN 24

typedef struct {
    char text[WORD_LEN];
    double born;
    int sx, sy;     // where it popped out of the corn
    int x, y;       // where it lands
    int golem;      // letters the golem has typed
} Word;

typedef struct { char text[24]; int x, y; double born; int golem; } Pop;

static struct {
    double clouds, total;           // now / earned in all time
    long words, shoos, eaten, typos, by_golem;
} st;

static Word words[MAXW];
static int nwords;
static Pop pops[16];

static struct {
    int on, eating;
    double x;           // left edge of the sprite, in columns
    double back;        // columns still to go back
    double next_at;     // when it comes out (when !on)
    double eat_until;
    int shoo;           // index in SHOOS
} cow;

static double wilt_until, next_spawn, golem_prog, last_save;
static int golem_target = -1;   // index in words[]
static char buf[WORD_LEN];
static int blen;
static double typo_until;
static char msg[160];
static double msg_until;
static volatile sig_atomic_t quit;
static char save_path[PATH_MAX];

static double now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + ts.tv_nsec / 1e9;
}

static void say(double t, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    msg_until = t + 4;
}

static double price(int i) { return ceil(items[i].cost * pow(cfg.cost_growth, items[i].n)); }
static int unlocked(int i) { return items[i].n > 0 || st.total >= items[i].cost * cfg.unlock_at; }

static double passive_rate(void) {
    return items[KETTLE].n * items[KETTLE].gives + items[SHEEP].n * items[SHEEP].gives
         + items[STORM].n * items[STORM].gives + items[VOLCANO].n * items[VOLCANO].gives
         + items[MOON].n * items[MOON].gives;
}

// numbers: 12, 12.3, 1.2k, 3.4M ...
static const char *num(double v) {
    static char ring[8][32];
    static int k;
    char *s = ring[k++ & 7];
    static const char *suf[] = {"", "k", "M", "B", "T", "Qa", "Qi"};
    int i = 0;
    while (v >= 10000 && i < 6) { v /= 1000; i++; }
    if (i == 0 && v < 100 && v != floor(v)) snprintf(s, 32, "%.1f", v);
    else if (i == 0) snprintf(s, 32, "%.0f", floor(v));
    else snprintf(s, 32, "%.1f%s", v, suf[i]);
    return s;
}

// ---------------------------------------------------------------- save

static void save_init(void) {
    const char *env = getenv("CLOUDFARM_SAVE");
    if (env) { snprintf(save_path, sizeof save_path, "%s", env); return; }
    const char *xdg = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
    char dir[PATH_MAX - 32];
    if (xdg && *xdg) snprintf(dir, sizeof dir, "%s/typed_stories", xdg);
    else if (home) snprintf(dir, sizeof dir, "%s/.local/share/typed_stories", home);
    else { snprintf(save_path, sizeof save_path, "cloudfarm.sav"); return; }
    // mkdir -p
    for (char *p = dir + 1; *p; p++)
        if (*p == '/') { *p = '\0'; mkdir(dir, 0755); *p = '/'; }
    mkdir(dir, 0755);
    snprintf(save_path, sizeof save_path, "%s/cloudfarm.sav", dir);
}

static void save(void) {
    char tmp[PATH_MAX + 8];
    snprintf(tmp, sizeof tmp, "%s.tmp", save_path);
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    fprintf(f, "clouds %.6f\ntotal %.6f\nwords %ld\nshoos %ld\neaten %ld\ntypos %ld\nby_golem %ld\nsaved_at %lld\n",
            st.clouds, st.total, st.words, st.shoos, st.eaten, st.typos, st.by_golem, (long long)time(NULL));
    for (int i = 0; i < NITEMS; i++) fprintf(f, "item %s %d\n", items[i].name, items[i].n);
    if (fclose(f) == 0) rename(tmp, save_path);
}

// returns seconds since the last save (0 if none)
static double load(void) {
    FILE *f = fopen(save_path, "r");
    if (!f) return 0;
    char k[64], name[64];
    long long saved_at = 0;
    double v;
    int n;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "item %63s %d", name, &n) == 2) {
            for (int i = 0; i < NITEMS; i++)
                if (!strcmp(name, items[i].name)) items[i].n = n < 0 ? 0 : n;
            continue;
        }
        if (sscanf(line, "%63s %lf", k, &v) != 2) continue;
        if (!strcmp(k, "clouds")) st.clouds = v;
        else if (!strcmp(k, "total")) st.total = v;
        else if (!strcmp(k, "words")) st.words = (long)v;
        else if (!strcmp(k, "shoos")) st.shoos = (long)v;
        else if (!strcmp(k, "eaten")) st.eaten = (long)v;
        else if (!strcmp(k, "typos")) st.typos = (long)v;
        else if (!strcmp(k, "by_golem")) st.by_golem = (long)v;
        else if (!strcmp(k, "saved_at")) saved_at = (long long)v;
    }
    fclose(f);
    long long d = saved_at ? (long long)time(NULL) - saved_at : 0;
    return d > 0 ? (double)d : 0;
}

// ---------------------------------------------------------------- layout

// The cow, looking right (cowsay's cow, mirrored).
static const char *const COW[] = {
    "            ^__^",
    "    _______/(oo)",
    "/\\/(       /(__)",
    "   | w----||    ",
    "   ||     ||    ",
};
static const char *const COW_LEGS2 = "   /\\     /\\    ";
static const char *const COW_EAT[] = {
    "                ",
    "    _______     ",
    "/\\/(       \\    ",
    "   | w----||(oo)",
    "   ||     ||(__)",
};
#define COW_W 16
#define COW_H 5

static const char *const CORN[] = {
    "  \\|/  ",
    " (@@@) ",
    " (@@@) ",
    " \\(@)/ ",
    "   |   ",
    "   |   ",
};
static const char *const CORN_DEAD[] = {
    "       ",
    "       ",
    "    ,  ",
    "   _|  ",
    "  / |\\ ",
    "   |   ",
};
static const char *const STALK_ART[] = { " \\|/", " (@)", " \\|/", "  | " };
#define CORN_W 7
#define CORN_H 6

static int W, H;

static int ground(void) { return H - 5; }   // the row of the ground line
static int nstalks_drawn(void) { return items[STALK].n < 4 ? items[STALK].n : 4; }
// left edge of the corn patch: the cow eats when its nose gets here
static int corn_x(void) { return W - 2 - CORN_W - 4 * nstalks_drawn(); }
static int sky_top(void) { return 2; }
static int sky_bottom(void) { return ground() - COW_H - 4; }  // above the cow and its bubble

// ---------------------------------------------------------------- game

static void collect(int i, int by_golem, double t) {
    Word *w = &words[i];
    double v = (double)strlen(w->text) * cfg.word_value;
    st.clouds += v;
    st.total += v;
    st.words++;
    if (by_golem) st.by_golem++;
    for (int p = 0; p < 16; p++)
        if (pops[p].born == 0 || t - pops[p].born > 1) {
            snprintf(pops[p].text, sizeof pops[p].text, "+%s" CLOUD, num(v));
            pops[p].x = w->x; pops[p].y = w->y; pops[p].born = t; pops[p].golem = by_golem;
            break;
        }
    words[i] = words[--nwords];
    if (golem_target == i) golem_target = -1;
    else if (golem_target == nwords) golem_target = i;   // it was moved into slot i
}

static int word_alive(const char *s) {
    for (int i = 0; i < nwords; i++) if (!strcmp(words[i].text, s)) return 1;
    return 0;
}

static void spawn_word(double t) {
    if (nwords >= (int)cfg.max_words || nwords >= MAXW) return;
    int top = sky_top(), bot = sky_bottom(), cx = corn_x();
    if (bot < top) bot = top;
    const char *s = NULL;
    for (int tries = 0; tries < 20; tries++) {
        const char *c = WORDS[rand() % NWORDS];
        if (!word_alive(c)) { s = c; break; }
    }
    if (!s) return;
    int len = (int)strlen(s), x = 2, y = top;
    for (int tries = 0; tries < 30; tries++) {
        y = top + rand() % (bot - top + 1);
        int span = cx - len - 4;
        x = 2 + (span > 0 ? rand() % span : 0);
        int clash = 0;
        for (int i = 0; i < nwords; i++)
            if (words[i].y == y && x < words[i].x + (int)strlen(words[i].text) + 2 && words[i].x < x + len + 2) clash = 1;
        if (!clash) break;
    }
    Word *w = &words[nwords++];
    memset(w, 0, sizeof *w);
    snprintf(w->text, sizeof w->text, "%s", s);
    w->born = t;
    w->sx = cx + CORN_W / 2 + 4 * nstalks_drawn() - len / 2;
    w->sy = ground() - CORN_H - 1;
    w->x = x; w->y = y;
}

static double cow_speed(void) {
    return cfg.cow_speed * (1 + cfg.cow_speedup * log10(1 + st.total))
         * pow(1 - items[SCARECROW].gives, items[SCARECROW].n);
}

static void new_shoo(void) {
    int old = cow.shoo;
    do cow.shoo = rand() % NSHOOS; while (NSHOOS > 1 && cow.shoo == old);
}

static void tick(double t, double dt) {
    // words fade
    for (int i = 0; i < nwords; i++)
        if (t - words[i].born > cfg.word_life) {
            words[i] = words[--nwords];
            if (golem_target == i) golem_target = -1;
            else if (golem_target == nwords) golem_target = i;
            i--;
        }

    // the corn pops words, unless it was eaten
    int growing = t >= wilt_until && !cow.eating;
    if (!growing) next_spawn = t + 1;
    else if (t >= next_spawn) {
        spawn_word(t);
        next_spawn = t + cfg.spawn_every / (1 + items[STALK].n * items[STALK].gives);
    }

    // golems type the word that fades soonest
    if (items[GOLEM].n > 0) {
        golem_prog += items[GOLEM].n * items[GOLEM].gives * dt;
        for (;;) {
            if (golem_target < 0) {
                double oldest = 1e18;
                for (int i = 0; i < nwords; i++)
                    if (t - words[i].born >= cfg.fly_secs && words[i].born < oldest) { oldest = words[i].born; golem_target = i; }
            }
            if (golem_target < 0) { if (golem_prog > 1) golem_prog = 1; break; }  // nothing to type: don't bank letters
            if (golem_prog < 1) break;
            golem_prog -= 1;
            Word *w = &words[golem_target];
            if (++w->golem >= (int)strlen(w->text)) collect(golem_target, 1, t);
        }
    }

    // passive income
    double r = passive_rate() * dt;
    st.clouds += r;
    st.total += r;

    // the cow
    if (!cow.on) {
        if (t >= cow.next_at && t >= wilt_until) {
            cow.on = 1; cow.eating = 0; cow.x = -COW_W; cow.back = 0;
            new_shoo();
        }
    } else if (cow.eating) {
        if (t >= cow.eat_until) {
            cow.on = 0; cow.eating = 0;
            wilt_until = t + cfg.wilt_secs;
            cow.next_at = wilt_until + cfg.cow_rest;
            st.eaten++;
            say(t, "the cow ate the corn. nothing grows for %.0fs", cfg.wilt_secs);
        }
    } else if (cow.back > 0) {
        double m = cfg.cow_back_speed * dt;
        if (m > cow.back) m = cow.back;
        cow.x -= m;
        cow.back -= m;
        if (cow.x < -COW_W + 2) { cow.x = -COW_W + 2; cow.back = 0; }
    } else {
        cow.x += cow_speed() * dt;
        if (cow.x + COW_W >= corn_x()) {
            cow.x = corn_x() - COW_W;
            cow.eating = 1;
            cow.eat_until = t + cfg.eat_secs;
        }
    }
}

// ---------------------------------------------------------------- typing

// Calls f for each thing that can be typed right now. f returns 1 to stop.
typedef int (*TargetFn)(const char *s, int kind, int idx, void *ctx);
enum { T_WORD, T_SHOO, T_ITEM };

static int each_target(TargetFn f, void *ctx) {
    for (int i = 0; i < nwords; i++) if (f(words[i].text, T_WORD, i, ctx)) return 1;
    if (cow.on && !cow.eating && f(SHOOS[cow.shoo], T_SHOO, 0, ctx)) return 1;
    for (int i = 0; i < NITEMS; i++) if (unlocked(i) && f(items[i].name, T_ITEM, i, ctx)) return 1;
    return 0;
}

static int is_prefix_fn(const char *s, int kind, int idx, void *ctx) {
    (void)kind; (void)idx;
    const char *p = ctx;
    return !strncmp(s, p, strlen(p));
}
static int any_prefix(const char *p) { return each_target(is_prefix_fn, (void *)p); }

typedef struct { const char *p; int kind, idx; } Hit;
static int exact_fn(const char *s, int kind, int idx, void *ctx) {
    Hit *h = ctx;
    if (strcmp(s, h->p)) return 0;
    h->kind = kind; h->idx = idx;
    return 1;
}

static void clear_buf(void) { blen = 0; buf[0] = '\0'; }

static void complete(double t) {
    Hit h = {buf, -1, -1};
    if (!each_target(exact_fn, &h)) return;
    if (h.kind == T_WORD) {
        collect(h.idx, 0, t);
    } else if (h.kind == T_SHOO) {
        cow.back += cfg.cow_push;
        st.shoos++;
        st.clouds += cfg.shoo_value;
        st.total += cfg.shoo_value;
        new_shoo();
    } else {
        Item *it = &items[h.idx];
        double p = price(h.idx);
        if (st.clouds >= p) {
            st.clouds -= p;
            it->n++;
            say(t, "bought a %s (%d now)", it->name, it->n);
        } else {
            say(t, "a %s costs %s" CLOUD ", you have %s", it->name, num(p), num(st.clouds));
        }
    }
    clear_buf();
}

static void key(int ch, double t) {
    if (ch == 27) { clear_buf(); return; }
    if (ch == KEY_BACKSPACE || ch == 127 || ch == 8) { if (blen) buf[--blen] = '\0'; return; }
    if (ch == 23 || ch == 21) { clear_buf(); return; }   // ctrl+w, ctrl+u
    if (ch < 32 || ch > 126 || blen >= WORD_LEN - 1) return;
    ch = tolower(ch);
    if (ch == ' ' && blen == 0) return;
    buf[blen] = (char)ch;
    buf[blen + 1] = '\0';
    if (!any_prefix(buf)) {          // a typo: the letter doesn't go in
        buf[blen] = '\0';
        st.typos++;
        typo_until = t + 0.2;
        return;
    }
    blen++;
    complete(t);
}

// ---------------------------------------------------------------- drawing

enum { C_CLOUD = 1, C_CORN, C_WORD, C_TYPED, C_GOLEM, C_COW, C_DANGER, C_DIM, C_TYPO, C_GROUND };
#define DIM (COLOR_PAIR(C_DIM) | A_DIM)

static void put(int y, int x, const char *s, attr_t a) {
    if (y < 0 || y >= H) return;
    attron(a);
    for (; *s; s++, x++)
        if (x >= 0 && x < W && *s != '\x01') mvaddch(y, x, (unsigned char)*s);
    attroff(a);
}

// UTF-8 aware (for ☁): only clips on the left edge being >= 0
static void putu(int y, int x, const char *s, attr_t a) {
    if (y < 0 || y >= H || x < 0 || x >= W) return;
    attron(a);
    mvaddnstr(y, x, s, -1);
    attroff(a);
}

// sprites: spaces are transparent
static void sprite(int y, int x, const char *s, attr_t a) {
    if (y < 0 || y >= H) return;
    attron(a);
    for (; *s; s++, x++)
        if (*s != ' ' && x >= 0 && x < W) mvaddch(y, x, (unsigned char)*s);
    attroff(a);
}

static void draw_word(const Word *w, double t) {
    double age = t - w->born;
    int x = w->x, y = w->y;
    if (age < cfg.fly_secs) {            // flying out of the corn
        double k = age / cfg.fly_secs;
        x = (int)lround(w->sx + (w->x - w->sx) * k);
        y = (int)lround(w->sy + (w->y - w->sy) * k - 3 * sin(k * 3.14159265));
    }
    double left = cfg.word_life - age;
    attr_t base = COLOR_PAIR(C_WORD) | A_BOLD;
    if (left < cfg.word_life * 0.25) base = COLOR_PAIR(C_WORD) | A_DIM;
    if (left < 1.2 && fmod(left, 0.4) < 0.2) return;   // blinks out
    int len = (int)strlen(w->text);
    int mine = blen && !strncmp(w->text, buf, (size_t)blen) ? blen : 0;
    for (int i = 0; i < len; i++) {
        attr_t a = base;
        if (i < mine) a = COLOR_PAIR(C_TYPED) | A_BOLD | A_UNDERLINE;
        else if (i < w->golem) a = COLOR_PAIR(C_GOLEM) | A_BOLD;
        char c[2] = {w->text[i], 0};
        put(y, x + i, c, a);
    }
}

static void bubble(int y, int x, const char *text, int mine, attr_t a) {
    int len = (int)strlen(text);
    char line[64];
    memset(line, '_', (size_t)len + 2); line[len + 2] = '\0';
    put(y, x + 1, line, a);
    put(y + 1, x, "<", a);
    put(y + 1, x + len + 3, ">", a);
    for (int i = 0; i < len; i++) {
        char c[2] = {text[i], 0};
        put(y + 1, x + 2 + i, c, i < mine ? COLOR_PAIR(C_TYPED) | A_BOLD | A_UNDERLINE : a | A_BOLD);
    }
    memset(line, '-', (size_t)len + 2);
    put(y + 2, x + 1, line, a);
}

static void draw(double t) {
    erase();
    getmaxyx(stdscr, H, W);
    if (W < 60 || H < 20) {
        put(0, 0, "cloudfarm needs a terminal of at least 60x20", A_BOLD);
        refresh();
        return;
    }
    int g = ground(), cx = corn_x();

    // top line
    char s[160];
    putu(0, 1, CLOUD, COLOR_PAIR(C_CLOUD) | A_BOLD);
    snprintf(s, sizeof s, " %s", num(st.clouds));
    put(0, 2, s, COLOR_PAIR(C_CLOUD) | A_BOLD);
    double rate = passive_rate();
    if (rate > 0) {
        snprintf(s, sizeof s, "+%s/s", num(rate));
        put(0, 4 + (int)strlen(num(st.clouds)) + 2, s, DIM);
    }
    snprintf(s, sizeof s, "words %ld  shoos %ld  cow ate %ld  typos %ld", st.words, st.shoos, st.eaten, st.typos);
    put(0, W - (int)strlen(s) - 1, s, DIM);

    // ground
    for (int x = 0; x < W; x++) mvaddch(g, x, (x * 7 % 5) ? '_' : ',' );
    mvchgat(g, 0, W, 0, C_GROUND, NULL);

    // scarecrow
    if (items[SCARECROW].n > 0) {
        int sx = W / 3;
        sprite(g - 4, sx, " _o_", DIM | A_BOLD);
        sprite(g - 3, sx, "--|--", DIM | A_BOLD);
        sprite(g - 2, sx, "  |", DIM | A_BOLD);
        sprite(g - 1, sx, "  |", DIM | A_BOLD);
        if (items[SCARECROW].n > 1) { snprintf(s, sizeof s, "x%d", items[SCARECROW].n); put(g - 4, sx + 5, s, DIM); }
    }

    // corn
    int dead = t < wilt_until;
    for (int k = 0; k < nstalks_drawn(); k++)
        for (int r = 0; r < 4; r++)
            sprite(g - 4 + r, cx + 4 * k, dead ? (r < 2 ? "" : "  | ") : STALK_ART[r], COLOR_PAIR(C_CORN) | (dead ? A_DIM : A_BOLD));
    int mx = cx + 4 * nstalks_drawn();
    for (int r = 0; r < CORN_H; r++)
        sprite(g - CORN_H + r, mx, dead ? CORN_DEAD[r] : CORN[r], COLOR_PAIR(C_CORN) | (dead ? A_DIM : A_BOLD));
    if (dead) {
        snprintf(s, sizeof s, "regrows in %.0fs", ceil(wilt_until - t));
        put(g - CORN_H - 1, W - (int)strlen(s) - 1, s, DIM);
    }

    // the cow
    if (cow.on) {
        int x = (int)floor(cow.x), y = g - COW_H;
        double near = (cow.x + COW_W) / (double)cx;          // 0..1, 1 = at the corn
        attr_t a = COLOR_PAIR(near > 0.75 ? C_DANGER : C_COW) | A_BOLD;
        for (int r = 0; r < COW_H; r++) {
            const char *line = cow.eating ? COW_EAT[r] : COW[r];
            if (!cow.eating && r == COW_H - 1 && ((int)(cow.x * 2) & 1) && cow.back <= 0) line = COW_LEGS2;
            sprite(y + r, x, line, a);
        }
        const char *say_s = cow.eating ? "munch munch" : SHOOS[cow.shoo];
        int mine = (!cow.eating && blen && !strncmp(SHOOS[cow.shoo], buf, (size_t)blen)) ? blen : 0;
        int bx = x + COW_W - (int)strlen(say_s) - 2;
        if (bx < 0) bx = 0;
        bubble(y - 3, bx, say_s, mine, a);
    }

    // words, then the clouds they turned into
    for (int i = 0; i < nwords; i++) draw_word(&words[i], t);
    for (int p = 0; p < 16; p++)
        if (pops[p].born && t - pops[p].born < 0.9) {
            int y = pops[p].y - (int)((t - pops[p].born) * 3);
            if (y >= 1) putu(y, pops[p].x, pops[p].text, COLOR_PAIR(pops[p].golem ? C_GOLEM : C_CLOUD) | A_BOLD);
        }

    // golems
    int row = g + 1;
    if (items[GOLEM].n > 0) {
        snprintf(s, sizeof s, "[o_o] golem x%d", items[GOLEM].n);
        put(row, 1, s, COLOR_PAIR(C_GOLEM) | A_BOLD);
        int x = (int)strlen(s) + 3;
        if (golem_target >= 0) {
            const Word *w = &words[golem_target];
            put(row, x, "typing ", DIM);
            x += 7;
            for (int i = 0; w->text[i]; i++) {
                char c[2] = {w->text[i], 0};
                put(row, x + i, c, i < w->golem ? COLOR_PAIR(C_GOLEM) | A_BOLD : DIM);
            }
        } else put(row, x, "waiting for words", DIM);
    }

    // the shop: type a name to buy
    row = g + 2;
    int x = 1;
    for (int i = 0; i < NITEMS; i++) {
        if (!unlocked(i)) continue;
        snprintf(s, sizeof s, "%s %s", items[i].name, num(price(i)));
        int len = (int)strlen(s) + 1 + (items[i].n ? 4 + (items[i].n > 9) + (items[i].n > 99) : 0);
        if (x + len + 3 > W) { row++; x = 1; if (row > H - 2) break; }
        int afford = st.clouds >= price(i);
        attr_t a = afford ? A_BOLD : DIM;
        int mine = blen && !strncmp(items[i].name, buf, (size_t)blen) ? blen : 0;
        for (int k = 0; items[i].name[k]; k++) {
            char c[2] = {items[i].name[k], 0};
            put(row, x + k, c, k < mine ? COLOR_PAIR(C_TYPED) | A_BOLD | A_UNDERLINE : a);
        }
        int nx = x + (int)strlen(items[i].name) + 1;
        put(row, nx, num(price(i)), afford ? COLOR_PAIR(C_CLOUD) | A_BOLD : DIM);
        nx += (int)strlen(num(price(i)));
        putu(row, nx, CLOUD, afford ? COLOR_PAIR(C_CLOUD) : DIM);
        nx += 1;
        if (items[i].n) { snprintf(s, sizeof s, " (%d)", items[i].n); put(row, nx, s, DIM); nx += (int)strlen(s); }
        x = nx + 3;
    }

    // the input line
    int iy = H - 1;
    put(iy, 1, ">", A_BOLD);
    put(iy, 3, buf, t < typo_until ? COLOR_PAIR(C_TYPO) | A_BOLD | A_REVERSE : COLOR_PAIR(C_TYPED) | A_BOLD);
    // a hint on the right: what the item you are typing does, or the last message
    const char *hint = NULL;
    char hb[200];
    if (blen)
        for (int i = 0; i < NITEMS; i++)
            if (unlocked(i) && !strncmp(items[i].name, buf, (size_t)blen)) {
                char what[120];
                double g = strstr(items[i].what, "%%") ? items[i].gives * 100 : items[i].gives;
                snprintf(what, sizeof what, items[i].what, g);
                snprintf(hb, sizeof hb, "%s: %s", items[i].name, what);
                hint = hb;
                break;
            }
    if (!hint && t < msg_until) hint = msg;
    if (!hint) hint = st.words == 0 ? "type the words the corn pops out  ·  esc clears  ·  ctrl+c saves and quits"
                                    : "esc clears  ·  ctrl+c saves and quits";
    int hx = W - (int)strlen(hint) - 1;
    if (hx < 3 + blen + 3) hx = 3 + blen + 3;
    putu(iy, hx, hint, DIM);
    move(iy, 3 + blen);
    refresh();
}

// ---------------------------------------------------------------- main

static void on_signal(int sig) { (void)sig; quit = 1; }

int main(void) {
    setlocale(LC_ALL, "");
    cfg_load();
    for (int i = 0; i < NWORDS; i++) {
        for (int j = 0; j < NITEMS; j++)
            if (!strcmp(WORDS[i], items[j].name)) { fprintf(stderr, "word '%s' is also an item\n", WORDS[i]); return 1; }
        for (int j = 0; j < NSHOOS; j++)
            if (!strcmp(WORDS[i], SHOOS[j])) { fprintf(stderr, "word '%s' is also a shoo\n", WORDS[i]); return 1; }
    }
    const char *seed = getenv("CLOUDFARM_SEED");
    srand(seed ? (unsigned)atoi(seed) : (unsigned)time(NULL) ^ (unsigned)getpid());

    save_init();
    double away = load();
    double t = now();
    if (away > 0) {
        double secs = away < cfg.offline_cap_hours * 3600 ? away : cfg.offline_cap_hours * 3600;
        double got = passive_rate() * secs * cfg.offline_share;
        if (got >= 1) {
            st.clouds += got;
            st.total += got;
            say(t, "while you were away: +%s" CLOUD, num(got));
            msg_until = t + 8;
        }
    }

    struct sigaction sa = {0};
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);

    initscr();
    cbreak();
    noecho();
    keypad(stdscr, TRUE);
    set_escdelay(25);
    timeout(33);
    if (has_colors()) {
        start_color();
        use_default_colors();
        init_pair(C_CLOUD, COLOR_CYAN, -1);
        init_pair(C_CORN, COLOR_YELLOW, -1);
        init_pair(C_WORD, COLOR_WHITE, -1);
        init_pair(C_TYPED, COLOR_GREEN, -1);
        init_pair(C_GOLEM, COLOR_MAGENTA, -1);
        init_pair(C_COW, COLOR_WHITE, -1);
        init_pair(C_DANGER, COLOR_RED, -1);
        init_pair(C_DIM, COLOR_WHITE, -1);   // drawn with A_DIM where it matters
        init_pair(C_TYPO, COLOR_RED, -1);
        init_pair(C_GROUND, COLOR_GREEN, -1);
    }
    getmaxyx(stdscr, H, W);

    next_spawn = t + 1;
    cow.next_at = t + cfg.cow_first_delay;
    last_save = t;
    double prev = t;
    while (!quit) {
        int ch;
        t = now();
        while ((ch = getch()) != ERR) {
            if (ch == KEY_RESIZE) continue;
            key(ch, t);
        }
        t = now();
        double dt = t - prev;
        if (dt > 0.5) dt = 0.5;   // after a stall (suspended terminal) don't jump
        prev = t;
        tick(t, dt);
        if (blen && !any_prefix(buf)) clear_buf();   // what you were typing is gone
        draw(t);
        if (t - last_save > cfg.autosave_secs) { save(); last_save = t; }
    }
    endwin();
    save();
    printf("saved: %s " CLOUD ", %ld words typed\n", num(st.clouds), st.words);
    return 0;
}
