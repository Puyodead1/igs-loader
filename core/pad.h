/*
 * Controllers: wheels, pedals, gamepads and joysticks driving a game's
 * cabinet controls (wiki Controllers).
 *
 * A game's controls are its list entry's <info name="control"> lines
 * (romset sw_controls): name, kind, the key a button presses, default
 * bindings.  The loaders pass them in IGS_CONTROLS; igs-loader.ini binds
 * them per game (IGS_PAD_<name>).  pad.c turns device inputs into control
 * values: an axis or pedal value the game's plugin reads (igs_core.pad_*),
 * or a key press for a button control.
 *
 * Binding: alternatives separated by ';', each DEVICE/INPUT[:OPTION...]
 *   DEVICE  pad, wheel, pedals, stick (other joysticks) or dev (any), with
 *           a number for the n-th of them (pad2); or [name text] (the first
 *           device whose name contains it), with a number for the n-th
 *   INPUT   aN axis, aN+ / aN- its half, bN button, hNu/d/l/r hat;
 *           gamepads also lx ly rx ry (+/- halves), lt rt, a b x y back
 *           guide start ls rs lb rb up down left right
 *   OPTION  inv, dz=F (deadzone), lo=F hi=F (the raw values at the ends
 *           of travel), vel=F (aim: move at F ranges per second)
 * "none" leaves a control unbound.
 *
 * Shared by the Linux core, the Windows loader and the GUI.
 */
#ifndef IGS_PAD_H
#define IGS_PAD_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PAD_DEVS     16
#define PAD_AXES     16
#define PAD_BUTTONS  32
#define PAD_HATS     4
#define PAD_CONTROLS 96
#define PAD_ALTS     6

/* device classes (binding selectors pad, wheel, pedals, stick) */
enum { PAD_GAMEPAD, PAD_WHEEL, PAD_PEDALS, PAD_STICK, PAD_CLASSES };
/* force feedback a device has */
enum { PAD_FFB_NONE, PAD_FFB_RUMBLE, PAD_FFB_FORCE };

/* gamepads: the standard layout */
enum { PG_LX, PG_LY, PG_RX, PG_RY, PG_LT, PG_RT, PG_AXES };
enum { PG_A, PG_B, PG_X, PG_Y, PG_BACK, PG_GUIDE, PG_START, PG_LS, PG_RS, PG_LB, PG_RB,
       PG_UP, PG_DOWN, PG_LEFT, PG_RIGHT, PG_BUTTONS };

struct pad_dev {
    int present;
    unsigned serial;                /* new each time the slot is filled */
    int cls, ffb;
    char name[96];
    int naxes, nbuttons, nhats;
    float axis[PAD_AXES];           /* -1..1; y axes: down / pulled back = + */
    uint8_t button[PAD_BUTTONS];
    uint8_t hat[PAD_HATS];          /* 1 up, 2 right, 4 down, 8 left */
    float gaxis[PG_AXES];           /* gamepads: sticks -1..1 (down = +), triggers 0..1 */
    uint8_t gbutton[PG_BUTTONS];
};

/* ---- the backend: win/pad_win.c (XInput, DirectInput) or core/pad_sdl.c (SDL2) ---------- */

int pad_backend_init(void);                     /* 0: devices can be read */
void pad_backend_poll(struct pad_dev *dev, int n);  /* n slots, refreshed in place (hot-plug) */
/* force -1..1 (constant force, + = right), spring 0..1 (centring), rumble 0..1 */
void pad_backend_feedback(int slot, float force, float spring, float rumble);
void pad_backend_quit(void);
const char *pad_backend_name(void);

/* ---- bindings ------------------------------------------------------------------------- */

enum { PS_AXIS, PS_HALF, PS_BUTTON, PS_HAT, PS_GAXIS, PS_GHALF, PS_GBUTTON };

struct pad_src {
    int cls;                        /* PAD_*, -1 any device, -2 by name */
    int nth;                        /* 1.. */
    char dname[96];
    int type, index, dir;           /* PS_*; half: dir +1 / -1; hat: its bit */
    int inv;
    float dz, lo, hi, vel;          /* < -9: unset */
};

/* control kinds */
enum { PC_AXIS, PC_PEDAL, PC_AIM, PC_BUTTON };

int pad_parse(const char *binding, struct pad_src *src, int max);   /* alternatives parsed (0: none) */
void pad_format(const struct pad_src *s, char *buf, int n);         /* one alternative, as parsed */
int pad_kind(const char *name);                                      /* PC_*, or -1 */
int pad_key_sym(const char *name);                                   /* an SDL 1.2 key symbol, or -1 */
/* the device slot a source reads, or -1 (absent) */
int pad_resolve(const struct pad_src *s, const struct pad_dev *dev);
/* the source's raw input: full axes -1..1, the rest 0..1; full: set when it is a whole axis */
float pad_raw(const struct pad_src *s, const struct pad_dev *d, int *full);
/* the control value from one source: axis / aim -1..1, pedal / button 0..1 */
float pad_eval(const struct pad_src *s, const struct pad_dev *d, int kind);
const char *pad_class_name(int cls);

/*
 * Binding by moving an input: rest = the device's state before, now = after.
 * The input that moved furthest, as a binding for a control of this kind
 * (half axis or inverted as it moved), or 0 when nothing moved enough.
 */
int pad_detect(const struct pad_dev *rest, const struct pad_dev *now, int slot, int kind, char *buf, int n);

/* ---- the controls of the running game (the cores) ------------------------------------- */

struct igs_core;
/* IGS_CONTROLS / IGS_PAD_*: key presses for button controls go to key() */
void pad_core_init(const struct igs_core *core, void (*key)(int sym, int down));
void pad_core_frame(void);                      /* once a frame: poll, values, keys, feedback */
int pad_find(const char *name);
int pad_value(int ctl, float *v);
int pad_aim(int ctl, float *pos);
void pad_feedback(int ctl, float force, float spring, float rumble);
/* the overlay: a device connected or lost, for a few seconds */
void pad_draw(int width, int height);

#ifdef __cplusplus
}
#endif

#endif
