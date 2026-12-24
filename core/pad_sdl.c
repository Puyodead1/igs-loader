/*
 * Controllers on SDL2 (pad.h's backend): the Linux core, loaded at run time
 * into the game's process (dlopen, so games without SDL2 need nothing at
 * build or load time), and the Linux GUI.  Joysticks and game controllers
 * with hot-plug, SDL haptic for force feedback (constant force and spring),
 * rumble on game controllers.
 */
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "pad.h"

#define SDL_INIT_JOYSTICK       0x00000200u
#define SDL_INIT_HAPTIC         0x00001000u
#define SDL_INIT_GAMECONTROLLER 0x00002000u
#define SDL_IGNORE              0
#define SDL_HAPTIC_CONSTANT     (1u << 0)
#define SDL_HAPTIC_SPRING       (1u << 7)
#define SDL_HAPTIC_GAIN         (1u << 12)
#define SDL_HAPTIC_AUTOCENTER   (1u << 13)
#define SDL_HAPTIC_CARTESIAN    1
#define SDL_HAPTIC_INFINITY     4294967295u
#define SDL_JOYSTICK_TYPE_WHEEL 2

typedef struct SDL_Joystick SDL_Joystick;
typedef struct SDL_GameController SDL_GameController;
typedef struct SDL_Haptic SDL_Haptic;

/* SDL_haptic.h's effects (the two used); the union padded past SDL's own size */
typedef struct { uint8_t type; int32_t dir[3]; } HapticDirection;
typedef struct {
    uint16_t type;
    HapticDirection direction;
    uint32_t length;
    uint16_t delay, button, interval;
    int16_t level;
    uint16_t attack_length, attack_level, fade_length, fade_level;
} HapticConstant;
typedef struct {
    uint16_t type;
    HapticDirection direction;
    uint32_t length;
    uint16_t delay, button, interval;
    uint16_t right_sat[3], left_sat[3];
    int16_t right_coeff[3], left_coeff[3];
    uint16_t deadband[3];
    int16_t center[3];
} HapticCondition;
typedef union {
    uint16_t type;
    HapticConstant constant;
    HapticCondition condition;
    uint8_t pad[256];
} HapticEffect;

static struct {
    void *h;
    int (*InitSubSystem)(uint32_t);
    uint32_t (*WasInit)(uint32_t);
    void (*QuitSubSystem)(uint32_t);
    int (*SetHint)(const char *, const char *);
    uint8_t (*EventState)(uint32_t, int);
    int (*NumJoysticks)(void);
    int32_t (*JoystickGetDeviceInstanceID)(int);
    SDL_Joystick *(*JoystickOpen)(int);
    void (*JoystickClose)(SDL_Joystick *);
    int (*JoystickGetAttached)(SDL_Joystick *);
    const char *(*JoystickName)(SDL_Joystick *);
    int (*JoystickNumAxes)(SDL_Joystick *), (*JoystickNumButtons)(SDL_Joystick *), (*JoystickNumHats)(SDL_Joystick *);
    int16_t (*JoystickGetAxis)(SDL_Joystick *, int);
    uint8_t (*JoystickGetButton)(SDL_Joystick *, int);
    uint8_t (*JoystickGetHat)(SDL_Joystick *, int);
    int (*JoystickGetType)(SDL_Joystick *);
    void (*JoystickUpdate)(void);
    int (*JoystickRumble)(SDL_Joystick *, uint16_t, uint16_t, uint32_t);
    int (*IsGameController)(int);
    SDL_GameController *(*GameControllerOpen)(int);
    void (*GameControllerClose)(SDL_GameController *);
    SDL_Joystick *(*GameControllerGetJoystick)(SDL_GameController *);
    int16_t (*GameControllerGetAxis)(SDL_GameController *, int);
    uint8_t (*GameControllerGetButton)(SDL_GameController *, int);
    SDL_Haptic *(*HapticOpenFromJoystick)(SDL_Joystick *);
    void (*HapticClose)(SDL_Haptic *);
    unsigned (*HapticQuery)(SDL_Haptic *);
    int (*HapticNewEffect)(SDL_Haptic *, HapticEffect *);
    int (*HapticUpdateEffect)(SDL_Haptic *, int, HapticEffect *);
    int (*HapticRunEffect)(SDL_Haptic *, int, uint32_t);
    int (*HapticStopEffect)(SDL_Haptic *, int);
    int (*HapticSetAutocenter)(SDL_Haptic *, int);
    int (*HapticSetGain)(SDL_Haptic *, int);
    uint32_t subsystems;
    struct slot {
        SDL_Joystick *js;
        SDL_GameController *gc;
        SDL_Haptic *hap;
        int32_t id;
        unsigned caps;
        int eff_const, eff_spring;   /* effect ids, -1 none */
        int run_const, run_spring;
    } s[PAD_DEVS];
    unsigned serial;
} S;

const char *pad_backend_name(void)
{
    return "SDL2";
}

#define SYM(name, req) \
    do { \
        *(void **)&S.name = dlsym(S.h, "SDL_" #name); \
        if (!S.name && (req)) \
            return -1; \
    } while (0)

static int load(void)
{
    if (!(S.h = dlopen("libSDL2-2.0.so.0", RTLD_NOW | RTLD_LOCAL)) &&
        !(S.h = dlopen("libSDL2.so", RTLD_NOW | RTLD_LOCAL)))
        return -1;
    SYM(InitSubSystem, 1); SYM(WasInit, 1); SYM(QuitSubSystem, 1); SYM(SetHint, 1); SYM(EventState, 1);
    SYM(NumJoysticks, 1); SYM(JoystickGetDeviceInstanceID, 1); SYM(JoystickOpen, 1); SYM(JoystickClose, 1);
    SYM(JoystickGetAttached, 1); SYM(JoystickName, 1); SYM(JoystickNumAxes, 1); SYM(JoystickNumButtons, 1);
    SYM(JoystickNumHats, 1); SYM(JoystickGetAxis, 1); SYM(JoystickGetButton, 1); SYM(JoystickGetHat, 1);
    SYM(JoystickGetType, 0); SYM(JoystickUpdate, 1); SYM(JoystickRumble, 0);
    SYM(IsGameController, 1); SYM(GameControllerOpen, 1); SYM(GameControllerClose, 1);
    SYM(GameControllerGetJoystick, 1); SYM(GameControllerGetAxis, 1); SYM(GameControllerGetButton, 1);
    SYM(HapticOpenFromJoystick, 0); SYM(HapticClose, 0); SYM(HapticQuery, 0); SYM(HapticNewEffect, 0);
    SYM(HapticUpdateEffect, 0); SYM(HapticRunEffect, 0); SYM(HapticStopEffect, 0);
    SYM(HapticSetAutocenter, 0); SYM(HapticSetGain, 0);
    return 0;
}

int pad_backend_init(void)
{
    uint32_t t, video;

    if (S.h)
        return S.subsystems ? 0 : -1;
    if (load())
        return -1;
    video = S.WasInit(0x20);              /* SDL_INIT_VIDEO: someone's event loop (the GUI's, sdl12-compat's) */
    /* the game's window may not have the focus (or there is no SDL window at all) */
    S.SetHint("SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS", "1");
    S.subsystems = SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER | SDL_INIT_HAPTIC;
    if (S.InitSubSystem(S.subsystems) < 0) {
        S.subsystems = SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER;
        if (S.InitSubSystem(S.subsystems) < 0) {
            S.subsystems = 0;
            return -1;
        }
    }
    /*
     * Read by polling.  Without an SDL event loop in the process (a game on
     * X11) no joystick events are queued that nobody would take.
     */
    for (t = 0x600; !video && t < 0x610; t++)
        S.EventState(t, SDL_IGNORE);
    for (t = 0x650; !video && t < 0x660; t++)
        S.EventState(t, SDL_IGNORE);
    return 0;
}

static void close_slot(struct pad_dev *d, struct slot *s)
{
    if (s->hap) {
        S.HapticClose(s->hap);
        s->hap = NULL;
    }
    if (s->gc)
        S.GameControllerClose(s->gc);
    else if (s->js)
        S.JoystickClose(s->js);
    memset(s, 0, sizeof(*s));
    d->present = 0;
}

static int name_has(const char *name, const char *part)
{
    size_t n = strlen(part), i, j;

    for (i = 0; name[i]; i++) {
        for (j = 0; j < n && name[i + j] && (name[i + j] | 32) == (part[j] | 32); j++)
            ;
        if (j == n)
            return 1;
    }
    return 0;
}

static void open_slot(struct pad_dev *d, struct slot *s, int index)
{
    const char *name;

    memset(s, 0, sizeof(*s));
    s->eff_const = s->eff_spring = -1;
    if (S.IsGameController(index) && (s->gc = S.GameControllerOpen(index)))
        s->js = S.GameControllerGetJoystick(s->gc);
    else
        s->js = S.JoystickOpen(index);
    if (!s->js) {
        s->gc = NULL;
        return;
    }
    s->id = S.JoystickGetDeviceInstanceID(index);
    memset(d, 0, sizeof(*d));
    d->present = 1;
    d->serial = ++S.serial;
    name = S.JoystickName(s->js);
    snprintf(d->name, sizeof(d->name), "%s", name ? name : "joystick");
    d->naxes = S.JoystickNumAxes(s->js);
    d->nbuttons = S.JoystickNumButtons(s->js);
    d->nhats = S.JoystickNumHats(s->js);
    d->naxes = d->naxes < 0 ? 0 : d->naxes > PAD_AXES ? PAD_AXES : d->naxes;
    d->nbuttons = d->nbuttons < 0 ? 0 : d->nbuttons > PAD_BUTTONS ? PAD_BUTTONS : d->nbuttons;
    d->nhats = d->nhats < 0 ? 0 : d->nhats > PAD_HATS ? PAD_HATS : d->nhats;
    if (s->gc)
        d->cls = PAD_GAMEPAD;
    else if ((S.JoystickGetType && S.JoystickGetType(s->js) == SDL_JOYSTICK_TYPE_WHEEL) ||
             name_has(d->name, "wheel") || name_has(d->name, "racing") || name_has(d->name, "driving"))
        d->cls = PAD_WHEEL;
    else if (name_has(d->name, "pedal"))
        d->cls = PAD_PEDALS;
    else
        d->cls = PAD_STICK;
    if ((S.subsystems & SDL_INIT_HAPTIC) && S.HapticOpenFromJoystick && (s->hap = S.HapticOpenFromJoystick(s->js))) {
        s->caps = S.HapticQuery(s->hap);
        if (s->caps & (SDL_HAPTIC_CONSTANT | SDL_HAPTIC_SPRING)) {
            d->ffb = PAD_FFB_FORCE;
            if (s->caps & SDL_HAPTIC_GAIN)
                S.HapticSetGain(s->hap, 100);
        } else {
            S.HapticClose(s->hap);
            s->hap = NULL;
        }
    }
    if (!d->ffb && S.JoystickRumble && s->gc)
        d->ffb = PAD_FFB_RUMBLE;
}

static float ax(int16_t v)
{
    return v < 0 ? v / 32768.0f : v / 32767.0f;
}

void pad_backend_poll(struct pad_dev *dev, int n)
{
    int i, k, count;

    if (!S.subsystems)
        return;
    if (n > PAD_DEVS)
        n = PAD_DEVS;
    S.JoystickUpdate();                   /* also finds devices plugged in or removed */
    for (i = 0; i < n; i++)
        if (dev[i].present && S.s[i].js && !S.JoystickGetAttached(S.s[i].js))
            close_slot(&dev[i], &S.s[i]);
    count = S.NumJoysticks();
    for (k = 0; k < count; k++) {
        int32_t id = S.JoystickGetDeviceInstanceID(k);
        int free = -1;

        for (i = 0; i < n; i++) {
            if (dev[i].present && S.s[i].js && S.s[i].id == id)
                break;
            if (free < 0 && !dev[i].present)
                free = i;
        }
        if (i == n && free >= 0)
            open_slot(&dev[free], &S.s[free], k);
    }
    for (i = 0; i < n; i++) {
        struct pad_dev *d = &dev[i];
        struct slot *s = &S.s[i];

        if (!d->present || !s->js)
            continue;
        for (k = 0; k < d->naxes; k++)
            d->axis[k] = ax(S.JoystickGetAxis(s->js, k));
        for (k = 0; k < d->nbuttons; k++)
            d->button[k] = S.JoystickGetButton(s->js, k);
        for (k = 0; k < d->nhats; k++)
            d->hat[k] = S.JoystickGetHat(s->js, k);     /* SDL_HAT_*: the same bits */
        if (s->gc) {
            for (k = 0; k < PG_AXES; k++) {
                float v = ax(S.GameControllerGetAxis(s->gc, k));

                d->gaxis[k] = k >= PG_LT ? (v < 0 ? 0 : v) : v;
            }
            for (k = 0; k < PG_BUTTONS; k++)              /* SDL_CONTROLLER_BUTTON_*: pad.h's order */
                d->gbutton[k] = S.GameControllerGetButton(s->gc, k);
        }
    }
}

static int effect(struct slot *s, int *id, HapticEffect *e)
{
    if (*id < 0)
        *id = S.HapticNewEffect(s->hap, e);
    else if (S.HapticUpdateEffect(s->hap, *id, e) < 0)
        return -1;
    return *id;
}

void pad_backend_feedback(int slot, float force, float spring, float rumble)
{
    struct slot *s;

    if (slot < 0 || slot >= PAD_DEVS || !S.s[slot].js)
        return;
    s = &S.s[slot];
    if (!s->hap) {
        if (S.JoystickRumble && s->gc) {
            uint16_t r = (uint16_t)(rumble * 65535);

            S.JoystickRumble(s->js, r, r, rumble > 0 ? 1000 : 0);
        }
        return;
    }
    if (s->caps & SDL_HAPTIC_AUTOCENTER)
        S.HapticSetAutocenter(s->hap, 0);         /* the game's spring replaces the wheel's own */
    if (s->caps & SDL_HAPTIC_CONSTANT) {
        HapticEffect e;

        memset(&e, 0, sizeof(e));
        e.constant.type = SDL_HAPTIC_CONSTANT;
        /* the direction a force comes from: positive levels come from the left, pushing right */
        e.constant.direction.type = SDL_HAPTIC_CARTESIAN;
        e.constant.direction.dir[0] = -1;
        e.constant.length = SDL_HAPTIC_INFINITY;
        e.constant.level = (int16_t)(force * 32767);
        if (effect(s, &s->eff_const, &e) >= 0 && (force != 0) != s->run_const) {
            s->run_const = force != 0;
            if (s->run_const)
                S.HapticRunEffect(s->hap, s->eff_const, 1);
            else
                S.HapticStopEffect(s->hap, s->eff_const);
        }
    }
    if (s->caps & SDL_HAPTIC_SPRING) {
        HapticEffect e;
        uint16_t sat = 0xFFFF;
        int16_t k = (int16_t)(spring * 32767);

        memset(&e, 0, sizeof(e));
        e.condition.type = SDL_HAPTIC_SPRING;
        e.condition.direction.type = SDL_HAPTIC_CARTESIAN;
        e.condition.direction.dir[0] = 1;
        e.condition.length = SDL_HAPTIC_INFINITY;
        e.condition.right_sat[0] = e.condition.left_sat[0] = sat;
        e.condition.right_coeff[0] = e.condition.left_coeff[0] = k;
        if (effect(s, &s->eff_spring, &e) >= 0 && (spring != 0) != s->run_spring) {
            s->run_spring = spring != 0;
            if (s->run_spring)
                S.HapticRunEffect(s->hap, s->eff_spring, 1);
            else
                S.HapticStopEffect(s->hap, s->eff_spring);
        }
    }
}

void pad_backend_quit(void)
{
    static struct pad_dev none;
    int i;

    for (i = 0; i < PAD_DEVS; i++)
        if (S.s[i].js)
            close_slot(&none, &S.s[i]);
    if (S.subsystems)
        S.QuitSubSystem(S.subsystems);
    S.subsystems = 0;
}
