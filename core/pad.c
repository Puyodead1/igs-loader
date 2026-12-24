/*
 * Controllers: bindings and the running game's controls (pad.h).  Portable
 * C; the devices come from the backend (core/pad_sdl.c, win/pad_win.c).
 */
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "igs.h"
#include "pad.h"

#define UNSET     (-10.0f)
#define IS_SET(f) ((f) > -9.0f)

static const char *const cls_names[PAD_CLASSES] = { "pad", "wheel", "pedals", "stick" };
static const char *const g_axes[PG_AXES] = { "lx", "ly", "rx", "ry", "lt", "rt" };
static const char *const g_buttons[PG_BUTTONS] = {
    "a", "b", "x", "y", "back", "guide", "start", "ls", "rs", "lb", "rb", "up", "down", "left", "right",
};
static const char *const kinds[] = { "axis", "pedal", "aim", "button" };

/* default deadzone of gamepad sticks (IGS_PAD_DEADZONE); other inputs: none */
static float stick_dz = 0.15f;

const char *pad_class_name(int cls)
{
    return cls >= 0 && cls < PAD_CLASSES ? cls_names[cls] : "dev";
}

int pad_kind(const char *name)
{
    unsigned i;

    for (i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++)
        if (!strcmp(name, kinds[i]))
            return (int)i;
    return -1;
}

/* ---- key names (as IGS_SCRIPT's, plus the keypad and the editing keys) ------------------- */

int pad_key_sym(const char *s)
{
    static const struct { const char *name; int sym; } names[] = {
        { "up", 273 }, { "down", 274 }, { "right", 275 }, { "left", 276 }, { "space", 32 },
        { "enter", 13 }, { "ctrl", 306 }, { "rctrl", 305 }, { "alt", 308 }, { "ralt", 307 },
        { "shift", 304 }, { "rshift", 303 }, { "esc", 27 }, { "tab", 9 }, { "bksp", 8 },
        { "ins", 277 }, { "home", 278 }, { "end", 279 }, { "pgup", 280 }, { "pgdn", 281 },
        { "del", 127 }, { "kp.", 266 }, { "kp/", 267 }, { "kp*", 268 }, { "kp-", 269 },
        { "kp+", 270 }, { "kpenter", 271 },
    };
    unsigned i;

    if (!s || !*s || !strcmp(s, "-"))
        return -1;
    for (i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (!strcmp(s, names[i].name))
            return names[i].sym;
    if (s[0] == 'f' && isdigit((unsigned char)s[1]))
        return 281 + atoi(s + 1);                      /* F1 = 282 */
    if (!strncmp(s, "kp", 2) && isdigit((unsigned char)s[2]) && !s[3])
        return 256 + s[2] - '0';
    if (!s[1])
        return (unsigned char)s[0];
    if (isdigit((unsigned char)s[0]))
        return atoi(s);
    return -1;
}

/* ---- parsing ------------------------------------------------------------------------------- */

static int word_is(const char *p, size_t n, const char *w)
{
    return strlen(w) == n && !strncmp(p, w, n);
}

static int parse_input(const char *p, size_t n, struct pad_src *s)
{
    int i, dir = 0;

    if (n > 1 && (p[n - 1] == '+' || p[n - 1] == '-'))
        dir = p[n - 1] == '+' ? 1 : -1;
    for (i = 0; i < PG_AXES; i++)
        if (word_is(p, n - (dir != 0), g_axes[i])) {
            s->type = dir ? PS_GHALF : PS_GAXIS;
            s->index = i;
            s->dir = dir;
            return dir && i >= PG_LT ? -1 : 0;
        }
    for (i = 0; i < PG_BUTTONS; i++)
        if (word_is(p, n, g_buttons[i])) {
            s->type = PS_GBUTTON;
            s->index = i;
            return 0;
        }
    if (n < 2 || !isdigit((unsigned char)p[1]))
        return -1;
    s->index = atoi(p + 1);
    for (i = 1; i < (int)n && isdigit((unsigned char)p[i]); i++)
        ;
    switch (p[0]) {
    case 'a':
        s->type = dir ? PS_HALF : PS_AXIS;
        s->dir = dir;
        return i == (int)n - (dir != 0) && s->index < PAD_AXES ? 0 : -1;
    case 'b':
        s->type = PS_BUTTON;
        return i == (int)n && s->index < PAD_BUTTONS ? 0 : -1;
    case 'h':
        s->type = PS_HAT;
        if (i != (int)n - 1 || s->index >= PAD_HATS)
            return -1;
        s->dir = p[i] == 'u' ? 1 : p[i] == 'r' ? 2 : p[i] == 'd' ? 4 : p[i] == 'l' ? 8 : 0;
        return s->dir ? 0 : -1;
    }
    return -1;
}

static int parse_one(const char *t, struct pad_src *s)
{
    const char *p = t, *slash, *e;
    int i;

    memset(s, 0, sizeof(*s));
    s->cls = -1;
    s->nth = 1;
    s->dz = s->lo = s->hi = s->vel = UNSET;
    while (*p == ' ')
        p++;
    if (!*p || !strncmp(p, "none", 4))
        return -1;
    if (*p == '[') {
        if (!(e = strchr(p, ']')) || e - p - 1 >= (int)sizeof(s->dname))
            return -1;
        memcpy(s->dname, p + 1, e - p - 1);
        s->cls = -2;
        p = e + 1;
    } else {
        for (e = p; isalpha((unsigned char)*e); e++)
            ;
        s->cls = -3;
        for (i = 0; i < PAD_CLASSES; i++)
            if (word_is(p, e - p, cls_names[i]))
                s->cls = i;
        if (word_is(p, e - p, "dev"))
            s->cls = -1;
        if (s->cls == -3)
            return -1;
        p = e;
    }
    if (isdigit((unsigned char)*p))
        s->nth = (int)strtol(p, (char **)&p, 10);
    if (*p != '/' || s->nth < 1)
        return -1;
    slash = p + 1;
    for (e = slash; *e && *e != ':' && *e != ' '; e++)
        ;
    if (parse_input(slash, e - slash, s))
        return -1;
    while (*e == ':') {
        const char *o = e + 1;

        for (e = o; *e && *e != ':' && *e != ' '; e++)
            ;
        if (word_is(o, e - o, "inv"))
            s->inv = 1;
        else if (!strncmp(o, "dz=", 3))
            s->dz = strtof(o + 3, NULL);
        else if (!strncmp(o, "lo=", 3))
            s->lo = strtof(o + 3, NULL);
        else if (!strncmp(o, "hi=", 3))
            s->hi = strtof(o + 3, NULL);
        else if (!strncmp(o, "vel=", 4))
            s->vel = strtof(o + 4, NULL);
        else
            return -1;
    }
    return 0;
}

int pad_parse(const char *b, struct pad_src *src, int max)
{
    int n = 0;

    while (b && *b && n < max) {
        const char *end = strchr(b, ';');
        size_t len = end ? (size_t)(end - b) : strlen(b);
        char tok[160];

        if (len >= sizeof(tok))
            len = sizeof(tok) - 1;
        memcpy(tok, b, len);
        tok[len] = 0;
        if (!parse_one(tok, &src[n]))
            n++;
        b = end ? end + 1 : NULL;
    }
    return n;
}

static int put_float(char *buf, int n, const char *name, float f)
{
    char v[32];
    int i;

    snprintf(v, sizeof(v), "%.3f", f);
    for (i = (int)strlen(v) - 1; i > 0 && v[i] == '0'; i--)
        v[i] = 0;
    if (v[i] == '.')
        v[i] = 0;
    return snprintf(buf, n, ":%s=%s", name, v);
}

void pad_format(const struct pad_src *s, char *buf, int n)
{
    int o;

    if (s->cls == -2)
        o = snprintf(buf, n, "[%s]", s->dname);
    else
        o = snprintf(buf, n, "%s", pad_class_name(s->cls));
    if (s->nth > 1 && o < n)
        o += snprintf(buf + o, n - o, "%d", s->nth);
    if (o >= n)
        return;
    switch (s->type) {
    case PS_AXIS: o += snprintf(buf + o, n - o, "/a%d", s->index); break;
    case PS_HALF: o += snprintf(buf + o, n - o, "/a%d%c", s->index, s->dir > 0 ? '+' : '-'); break;
    case PS_BUTTON: o += snprintf(buf + o, n - o, "/b%d", s->index); break;
    case PS_HAT:
        o += snprintf(buf + o, n - o, "/h%d%c", s->index, s->dir == 1 ? 'u' : s->dir == 2 ? 'r' : s->dir == 4 ? 'd' : 'l');
        break;
    case PS_GAXIS: o += snprintf(buf + o, n - o, "/%s", g_axes[s->index]); break;
    case PS_GHALF: o += snprintf(buf + o, n - o, "/%s%c", g_axes[s->index], s->dir > 0 ? '+' : '-'); break;
    case PS_GBUTTON: o += snprintf(buf + o, n - o, "/%s", g_buttons[s->index]); break;
    }
    if (s->inv && o < n)
        o += snprintf(buf + o, n - o, ":inv");
    if (IS_SET(s->dz) && o < n)
        o += put_float(buf + o, n - o, "dz", s->dz);
    if (IS_SET(s->lo) && o < n)
        o += put_float(buf + o, n - o, "lo", s->lo);
    if (IS_SET(s->hi) && o < n)
        o += put_float(buf + o, n - o, "hi", s->hi);
    if (IS_SET(s->vel) && o < n)
        put_float(buf + o, n - o, "vel", s->vel);
}

/* ---- values -------------------------------------------------------------------------------- */

static int name_has(const char *name, const char *part)
{
    size_t n = strlen(part), i, j;

    for (i = 0; name[i]; i++) {
        for (j = 0; j < n && name[i + j] && tolower((unsigned char)name[i + j]) == tolower((unsigned char)part[j]); j++)
            ;
        if (j == n)
            return 1;
    }
    return !n;
}

static int has_input(const struct pad_src *s, const struct pad_dev *d)
{
    switch (s->type) {
    case PS_AXIS: case PS_HALF: return s->index < d->naxes;
    case PS_BUTTON: return s->index < d->nbuttons;
    case PS_HAT: return s->index < d->nhats;
    default: return d->cls == PAD_GAMEPAD;
    }
}

int pad_resolve(const struct pad_src *s, const struct pad_dev *dev)
{
    int i, k = 0;

    for (i = 0; i < PAD_DEVS; i++) {
        const struct pad_dev *d = &dev[i];

        if (!d->present)
            continue;
        if (s->cls == -2 ? !name_has(d->name, s->dname) : s->cls >= 0 && d->cls != s->cls)
            continue;
        if (++k == s->nth)
            return has_input(s, d) ? i : -1;
    }
    return -1;
}

float pad_raw(const struct pad_src *s, const struct pad_dev *d, int *full)
{
    float v;

    *full = 0;
    switch (s->type) {
    case PS_AXIS:
        *full = 1;
        return d->axis[s->index];
    case PS_HALF:
        v = d->axis[s->index] * s->dir;
        return v > 0 ? v : 0;
    case PS_BUTTON:
        return d->button[s->index] ? 1 : 0;
    case PS_HAT:
        return d->hat[s->index] & s->dir ? 1 : 0;
    case PS_GAXIS:
        *full = s->index < PG_LT;
        return d->gaxis[s->index];
    case PS_GHALF:
        v = d->gaxis[s->index] * s->dir;
        return v > 0 ? v : 0;
    case PS_GBUTTON:
        return d->gbutton[s->index] ? 1 : 0;
    }
    return 0;
}

static float clamp01(float v)
{
    return v < 0 ? 0 : v > 1 ? 1 : v;
}

float pad_eval(const struct pad_src *s, const struct pad_dev *d, int kind)
{
    int full;
    float r = pad_raw(s, d, &full), lo, hi, t, dz;
    int stick = d->cls == PAD_GAMEPAD && (s->type == PS_GAXIS || s->type == PS_GHALF) && s->index < PG_LT;

    lo = IS_SET(s->lo) ? s->lo : full ? -1 : 0;
    hi = IS_SET(s->hi) ? s->hi : 1;
    t = hi != lo ? clamp01((r - lo) / (hi - lo)) : 0;
    if (s->inv)
        t = 1 - t;
    dz = IS_SET(s->dz) ? s->dz : stick ? stick_dz : 0;
    if (dz < 0 || dz >= 0.95f)
        dz = 0;
    if ((kind == PC_AXIS || kind == PC_AIM) && full) {
        float c = 2 * t - 1, m = fabsf(c);

        if (m <= dz)
            return 0;
        return (c < 0 ? -1 : 1) * (m - dz) / (1 - dz);
    }
    return t <= dz ? 0 : (t - dz) / (1 - dz);
}

/* ---- binding by moving an input ---------------------------------------------------------- */

int pad_detect(const struct pad_dev *rest, const struct pad_dev *now, int slot, int kind, char *buf, int n)
{
    const struct pad_dev *r = &rest[slot], *d = &now[slot];
    struct pad_src s;
    int i, best = -1, gpad = d->cls == PAD_GAMEPAD, same = 0;
    float most = 0.5f, delta = 0;

    if (!d->present || !r->present || r->serial != d->serial)
        return 0;
    memset(&s, 0, sizeof(s));
    s.dz = s.lo = s.hi = s.vel = UNSET;
    /* the device by name, the n-th of that name; a nameless one by its class */
    for (i = 0; i <= slot; i++)
        if (now[i].present && (d->name[0] ? !strcmp(now[i].name, d->name) : now[i].cls == d->cls))
            same++;
    s.cls = d->name[0] ? -2 : d->cls;
    s.nth = same;
    snprintf(s.dname, sizeof(s.dname), "%s", d->name);
    /* a button pressed */
    for (i = 0; i < (gpad ? PG_BUTTONS : d->nbuttons); i++)
        if (gpad ? d->gbutton[i] && !r->gbutton[i] : d->button[i] && !r->button[i]) {
            s.type = gpad ? PS_GBUTTON : PS_BUTTON;
            s.index = i;
            pad_format(&s, buf, n);
            return 1;
        }
    for (i = 0; !gpad && i < d->nhats; i++)
        if (d->hat[i] & ~r->hat[i]) {
            int b = d->hat[i] & ~r->hat[i];

            s.type = PS_HAT;
            s.index = i;
            s.dir = b & 1 ? 1 : b & 2 ? 2 : b & 4 ? 4 : 8;
            pad_format(&s, buf, n);
            return 1;
        }
    /* the axis that moved furthest */
    for (i = 0; i < (gpad ? PG_AXES : d->naxes); i++) {
        float dv = gpad ? d->gaxis[i] - r->gaxis[i] : d->axis[i] - r->axis[i];

        if (fabsf(dv) > most) {
            most = fabsf(dv);
            best = i;
            delta = dv;
        }
    }
    if (best < 0)
        return 0;
    {
        float r0 = gpad ? r->gaxis[best] : r->axis[best];
        int trigger = gpad && best >= PG_LT;

        s.index = best;
        if (trigger) {
            s.type = PS_GAXIS;
        } else if (kind == PC_AXIS || kind == PC_AIM) {
            /* moved the way the control's + goes: right, down, pushed */
            s.type = gpad ? PS_GAXIS : PS_AXIS;
            s.inv = delta < 0;
            if (kind == PC_AIM)
                s.vel = 1.5f;
        } else if (fabsf(r0) < 0.5f) {
            /* from the centre: the half it moved into */
            s.type = gpad ? PS_GHALF : PS_HALF;
            s.dir = delta > 0 ? 1 : -1;
        } else {
            /* a pedal resting at one end */
            s.type = gpad ? PS_GAXIS : PS_AXIS;
            s.inv = r0 > 0;
        }
    }
    pad_format(&s, buf, n);
    return 1;
}

/* ---- the running game's controls ----------------------------------------------------------- */

#define VSLOT (PAD_DEVS - 1)              /* the virtual device (IGS_PAD_SCRIPT) */

struct ctl {
    char name[32];
    int kind, sym;
    struct pad_src src[PAD_ALTS];
    int nsrc;
    volatile int active;
    volatile float value;
    int down;
    /* aim: velocity moves accumulate, absolute positions when they change */
    volatile int lock;
    float acc, abs_pos;
    int abs_new, vel;
    /* feedback asked for, and last sent */
    volatile float ff[3];
    float ff_sent[3];
    int ff_slot, ff_used;
    double ff_at;
};

static struct {
    const struct igs_core *core;
    void (*key)(int, int);
    int on, backend, log;
    struct pad_dev dev[PAD_DEVS];
    struct pad_dev was[PAD_DEVS];
    struct ctl ctl[PAD_CONTROLS];
    int nctl;
    double t0, last, log_at;
    char note[128];
    double note_until;
    const char *script;
    int virt;
} P;

#define LOG(...) P.core->log("pad: " __VA_ARGS__)

static void lock(struct ctl *c)
{
    while (__sync_lock_test_and_set(&c->lock, 1))
        ;
}

static void unlock(struct ctl *c)
{
    __sync_lock_release(&c->lock);
}

static void note(const char *fmt, const char *a, const char *b)
{
    snprintf(P.note, sizeof(P.note), fmt, a, b);
    P.note_until = P.core->now() + 4;
    LOG("%s", P.note);
}

/*
 * IGS_CONTROLS: "name kind key binding|..." (the loaders, from the list
 * entry); IGS_PAD_<name> replaces a control's binding
 */
static void controls_load(void)
{
    const char *p = getenv("IGS_CONTROLS");

    while (p && *p && P.nctl < PAD_CONTROLS) {
        const char *end = strchr(p, '|');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        char line[512], name[32], kind[16], key[16], def[400] = "", var[48];
        struct ctl *c = &P.ctl[P.nctl];
        const char *bind;

        if (len >= sizeof(line))
            len = sizeof(line) - 1;
        memcpy(line, p, len);
        line[len] = 0;
        p = end ? end + 1 : NULL;
        if (sscanf(line, "%31s %15s %15s %399s", name, kind, key, def) < 3 || pad_kind(kind) < 0)
            continue;
        memset(c, 0, sizeof(*c));
        snprintf(c->name, sizeof(c->name), "%s", name);
        c->kind = pad_kind(kind);
        c->sym = pad_key_sym(key);
        c->ff_slot = -1;
        snprintf(var, sizeof(var), "IGS_PAD_%s", name);
        bind = getenv(var);
        if (!bind || !*bind)
            bind = def;
        c->nsrc = pad_parse(bind, c->src, PAD_ALTS);
        P.nctl++;
        if (P.core->verbose)
            P.core->log("pad: control %s (%s) = %s", name, kind, bind);
    }
}

void pad_core_init(const struct igs_core *core, void (*key)(int, int))
{
    const char *v;

    P.core = core;
    P.key = key;
    v = getenv("IGS_PAD");
    if (v && !strcmp(v, "0"))
        return;
    if ((v = getenv("IGS_PAD_DEADZONE")) && *v)
        stick_dz = strtof(v, NULL);
    controls_load();
    if (!P.nctl)
        return;
    P.on = 1;
    P.log = getenv("IGS_PAD_LOG") != NULL;
    P.script = getenv("IGS_PAD_SCRIPT");
}

/* at the first frame: not in every process the core is preloaded into */
static void start(void)
{
    P.backend = pad_backend_init() == 0;
    LOG("%d controls; devices through %s%s", P.nctl, P.backend ? pad_backend_name() : "nothing (no backend)",
        P.script && *P.script ? ", and a virtual device (IGS_PAD_SCRIPT)" : "");
    P.t0 = P.last = P.core->now();
}

/*
 * IGS_PAD_SCRIPT="sec:input=value,...": a virtual device (class
 * IGS_PAD_VIRTUAL, default pad) whose inputs are set on a timetable, for
 * testing; input as in a binding (a0, b3, h0u, lx, rt, a...)
 */
static void script_step(double t)
{
    struct pad_dev *d = &P.dev[VSLOT];

    if (!P.virt) {
        const char *c = getenv("IGS_PAD_VIRTUAL");
        int i;

        P.virt = 1;
        memset(d, 0, sizeof(*d));
        d->present = 1;
        d->serial = 0x7fffffff;
        d->cls = PAD_GAMEPAD;
        for (i = 0; c && i < PAD_CLASSES; i++)
            if (!strcmp(c, cls_names[i]))
                d->cls = i;
        snprintf(d->name, sizeof(d->name), "IGS virtual %s", pad_class_name(d->cls));
        d->naxes = 8;
        d->nbuttons = 16;
        d->nhats = 1;
        d->ffb = PAD_FFB_FORCE;
    }
    while (P.script && *P.script) {
        const char *colon = strchr(P.script, ':'), *eq, *end;
        char in[24], tok[40];
        struct pad_src s;
        float v;

        if (!colon || atof(P.script) > t)
            return;
        end = strchr(colon, ',');
        eq = strchr(colon, '=');
        if (!eq || (end && eq > end) || eq - colon - 1 >= (int)sizeof(in)) {
            P.script = end ? end + 1 : NULL;
            continue;
        }
        memcpy(in, colon + 1, eq - colon - 1);
        in[eq - colon - 1] = 0;
        v = strtof(eq + 1, NULL);
        snprintf(tok, sizeof(tok), "dev/%s", in);
        if (!parse_one(tok, &s)) {
            switch (s.type) {
            case PS_AXIS: d->axis[s.index] = v; break;
            case PS_BUTTON: d->button[s.index] = v != 0; break;
            case PS_HAT: d->hat[s.index] = v ? d->hat[s.index] | s.dir : d->hat[s.index] & ~s.dir; break;
            case PS_GAXIS: d->gaxis[s.index] = v; break;
            case PS_GBUTTON: d->gbutton[s.index] = v != 0; break;
            }
            if (P.log)
                LOG("script %.1f s %s = %g", t, in, v);
        }
        P.script = end ? end + 1 : NULL;
    }
}

static void hotplug_notes(void)
{
    int i;

    for (i = 0; i < PAD_DEVS; i++) {
        const struct pad_dev *d = &P.dev[i], *w = &P.was[i];

        if (d->present && (!w->present || w->serial != d->serial)) {
            char what[96];

            snprintf(what, sizeof(what), "%s, %d axes, %d buttons%s", pad_class_name(d->cls), d->naxes, d->nbuttons,
                     d->ffb == PAD_FFB_FORCE ? ", force feedback" : d->ffb == PAD_FFB_RUMBLE ? ", rumble" : "");
            note("%s connected (%s)", d->name, what);
        } else if (!d->present && w->present) {
            note("%s%s disconnected", w->name, "");
        }
    }
    memcpy(P.was, P.dev, sizeof(P.was));
}

static void update(struct ctl *c, double dt)
{
    float best = 0, most = -1;
    int i, active = 0, vel = 0, slot = -1;

    for (i = 0; i < c->nsrc; i++) {
        int s = pad_resolve(&c->src[i], P.dev);
        float v, m;

        if (s < 0)
            continue;
        if (!active)
            slot = s;
        active = 1;
        v = pad_eval(&c->src[i], &P.dev[s], c->kind);
        m = fabsf(v);
        if (m > most) {
            most = m;
            best = v;
            vel = IS_SET(c->src[i].vel) && c->src[i].vel > 0;
            if (vel)
                best *= c->src[i].vel;
        }
    }
    c->ff_slot = slot;
    if (c->kind == PC_AIM && active) {
        lock(c);
        if (vel) {
            c->acc += best * (float)dt;
        } else if (!c->vel && fabsf(best - c->abs_pos) > 0.002f) {
            c->abs_pos = best;
            c->abs_new = 1;
        } else if (c->vel) {
            c->abs_pos = best;               /* the mode changed: start from here */
        }
        c->vel = vel;
        unlock(c);
    }
    c->value = active ? best : 0;
    c->active = active;
    if (c->kind == PC_BUTTON && c->sym >= 0) {
        int on = c->down ? c->value > 0.35f : c->value > 0.5f;

        if (on != c->down) {
            c->down = on;
            if (P.key)
                P.key(c->sym, on);
        }
    }
}

static void feedback_out(struct ctl *c, double now)
{
    float f[3];
    int i, changed = 0;

    for (i = 0; i < 3; i++) {
        f[i] = c->ff[i];
        if (fabsf(f[i] - c->ff_sent[i]) > 0.01f)
            changed = 1;
    }
    if (!c->ff_used || c->ff_slot < 0 || (!changed && now - c->ff_at < 0.5))
        return;
    if (c->ff_slot == VSLOT) {
        if (changed && P.log)
            LOG("feedback %s: force %.2f spring %.2f rumble %.2f", c->name, f[0], f[1], f[2]);
    } else if (P.backend && P.dev[c->ff_slot].ffb) {
        pad_backend_feedback(c->ff_slot, f[0], f[1], f[2]);
    }
    memcpy(c->ff_sent, f, sizeof(f));
    c->ff_at = now;
}

void pad_core_frame(void)
{
    double now, dt;
    int i;

    if (!P.on)
        return;
    if (P.on == 1) {
        P.on = 2;
        start();
    }
    now = P.core->now();
    dt = now - P.last;
    if (dt < 0 || dt > 0.1)
        dt = 0.1;
    P.last = now;
    if (P.backend)
        pad_backend_poll(P.dev, P.script && *P.script ? VSLOT : PAD_DEVS);
    if (P.script)
        script_step(now - P.t0);
    hotplug_notes();
    for (i = 0; i < P.nctl; i++) {
        update(&P.ctl[i], dt);
        feedback_out(&P.ctl[i], now);
    }
    if (P.log && now >= P.log_at) {
        char buf[512];
        int o = 0;

        P.log_at = now + 1;
        for (i = 0; i < P.nctl && o < (int)sizeof(buf) - 40; i++)
            if (P.ctl[i].active)
                o += snprintf(buf + o, sizeof(buf) - o, " %s=%.2f", P.ctl[i].name, P.ctl[i].value);
        if (o)
            LOG("values:%s", buf);
    }
}

int pad_find(const char *name)
{
    int i;

    for (i = 0; i < P.nctl; i++)
        if (!strcmp(P.ctl[i].name, name))
            return i;
    return -1;
}

int pad_value(int ctl, float *v)
{
    if (ctl < 0 || ctl >= P.nctl || !P.ctl[ctl].active)
        return 0;
    *v = P.ctl[ctl].value;
    return 1;
}

int pad_aim(int ctl, float *pos)
{
    struct ctl *c;
    int moved = 0;

    if (ctl < 0 || ctl >= P.nctl || !P.ctl[ctl].active)
        return 0;
    c = &P.ctl[ctl];
    lock(c);
    if (c->vel && c->acc != 0) {
        *pos += c->acc;
        c->acc = 0;
        moved = 1;
    } else if (!c->vel && c->abs_new) {
        *pos = c->abs_pos;
        c->abs_new = 0;
        moved = 1;
    }
    unlock(c);
    if (*pos < -1)
        *pos = -1;
    if (*pos > 1)
        *pos = 1;
    return moved;
}

void pad_feedback(int ctl, float force, float spring, float rumble)
{
    struct ctl *c;

    if (ctl < 0 || ctl >= P.nctl)
        return;
    c = &P.ctl[ctl];
    c->ff_used = 1;
    c->ff[0] = force < -1 ? -1 : force > 1 ? 1 : force;
    c->ff[1] = clamp01(spring);
    c->ff[2] = clamp01(rumble);
}

void pad_draw(int width, int height)
{
    const struct igs_core *c = P.core;
    int w;

    if (!P.on || !c || !P.note[0] || c->now() > P.note_until)
        return;
    w = (int)strlen(P.note) * c->font_w + 12;
    c->fill(width - w - 4, height - c->font_h - 12, w, c->font_h + 8, 0, 0, 0, 0.6f);
    c->text(width - w + 2, height - c->font_h - 8, P.note, 0.6f, 1, 0.6f);
}
