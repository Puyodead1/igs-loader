/*
 * For game plugins: a controller-driven control (igs_core.pad_*, wiki
 * Controllers), its index looked up at first use.
 *
 *   static struct padctl steer = { "steer" };
 *   float v;
 *   if (padctl_value(core, &steer, &v)) ... v from the wheel ...
 */
#ifndef IGS_PADCTL_H
#define IGS_PADCTL_H

#include "igs.h"

struct padctl {
    const char *name;
    int idx;                        /* index + 1; 0 = not looked up yet */
};

static inline int padctl_index(const struct igs_core *c, struct padctl *p)
{
    if (!p->idx)
        p->idx = (c->pad_find ? c->pad_find(p->name) : -1) + 1;
    return p->idx - 1;
}

/* 1 when a connected device drives the control: *v as pad.h's kinds */
static inline int padctl_value(const struct igs_core *c, struct padctl *p, float *v)
{
    int i = padctl_index(c, p);

    return i >= 0 && c->pad_value(i, v);
}

/* an aim control: *pos (-1..1) moved or set by the device; 1 = moved */
static inline int padctl_aim(const struct igs_core *c, struct padctl *p, float *pos)
{
    int i = padctl_index(c, p);

    return i >= 0 && c->pad_aim(i, pos);
}

static inline void padctl_feedback(const struct igs_core *c, struct padctl *p, float force, float spring, float rumble)
{
    int i = padctl_index(c, p);

    if (i >= 0)
        c->pad_feedback(i, force, spring, rumble);
}

#endif
