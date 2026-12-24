/*
 * Controllers on Windows (core/pad.h's backend), for igs-loader.exe and the
 * GUI.  System DLLs only: XInput (loaded at run time: xinput1_4, else
 * xinput1_3 or xinput9_1_0) for Xbox-style pads, DirectInput 8 for wheels,
 * pedals and other joysticks (the XInput ones skipped there, as found by
 * their raw input device names).  Hot-plug: XInput slots are polled, the
 * DirectInput list is read again on WM_DEVICECHANGE (a hidden window of our
 * own, which DirectInput also needs).  Force feedback: DirectInput constant
 * force and spring effects (the device opened exclusively, in the
 * background), XInput rumble.
 */
#define DIRECTINPUT_VERSION 0x0800
#define CINTERFACE
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dbt.h>
#include <dinput.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../core/pad.h"

/* XInput, by hand: only the system DLL at run time */
typedef struct {
    WORD wButtons;
    BYTE bLeftTrigger, bRightTrigger;
    SHORT sThumbLX, sThumbLY, sThumbRX, sThumbRY;
} XGAMEPAD;
typedef struct { DWORD dwPacketNumber; XGAMEPAD Gamepad; } XSTATE;
typedef struct { WORD wLeftMotorSpeed, wRightMotorSpeed; } XVIBRATION;
typedef DWORD(WINAPI *xget_fn)(DWORD, XSTATE *);
typedef DWORD(WINAPI *xset_fn)(DWORD, XVIBRATION *);

enum { SRC_NONE, SRC_XINPUT, SRC_DINPUT };

static struct {
    int inited;
    HWND hwnd;
    xget_fn xget;
    xset_fn xset;
    IDirectInput8A *di;
    int rescan;
    DWORD xcheck[4];                     /* when to look at an empty XInput slot again */
    int xslot[4];                        /* the pad slot of XInput user i, or -1 */
    unsigned serial;
    struct wslot {
        int src, user;                   /* SRC_*; XInput user index */
        IDirectInputDevice8A *dev;
        GUID guid;
        int axis_map[8];                 /* DIJOYSTATE2 axis k -> a<n>, or -1 */
        int exclusive, autocenter_off;
        IDirectInputEffect *eff_const, *eff_spring;
    } s[PAD_DEVS];
} W;

const char *pad_backend_name(void)
{
    return W.di ? (W.xget ? "XInput and DirectInput" : "DirectInput") : "XInput";
}

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_DEVICECHANGE && (w == DBT_DEVNODES_CHANGED || w == DBT_DEVICEARRIVAL || w == DBT_DEVICEREMOVECOMPLETE))
        W.rescan = 1;
    return DefWindowProcA(h, m, w, l);
}

int pad_backend_init(void)
{
    static const char *const xdlls[] = { "xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll" };
    WNDCLASSA wc;
    unsigned i;

    if (W.inited)
        return W.xget || W.di ? 0 : -1;
    W.inited = 1;
    for (i = 0; i < 4; i++)
        W.xslot[i] = -1;
    for (i = 0; i < sizeof(xdlls) / sizeof(xdlls[0]) && !W.xget; i++) {
        HMODULE h = LoadLibraryA(xdlls[i]);

        if (!h)
            continue;
        /* ordinal 100, XInputGetStateEx: the guide button too */
        W.xget = (xget_fn)(void *)GetProcAddress(h, (LPCSTR)100);
        if (!W.xget)
            W.xget = (xget_fn)(void *)GetProcAddress(h, "XInputGetState");
        W.xset = (xset_fn)(void *)GetProcAddress(h, "XInputSetState");
    }
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "igs-pad";
    RegisterClassA(&wc);
    /* top-level (WM_DEVICECHANGE is broadcast to those), never shown */
    W.hwnd = CreateWindowExA(WS_EX_TOOLWINDOW, "igs-pad", "igs-pad", WS_POPUP, 0, 0, 1, 1, NULL, NULL,
                             wc.hInstance, NULL);
    if (W.hwnd && FAILED(DirectInput8Create(wc.hInstance, DIRECTINPUT_VERSION, &IID_IDirectInput8A, (void **)&W.di, NULL)))
        W.di = NULL;
    W.rescan = 1;
    return W.xget || W.di ? 0 : -1;
}

/* ---- DirectInput ------------------------------------------------------------------------- */

/* the XInput devices' VID/PID (raw input names with "IG_"), skipped in DirectInput */
static int is_xinput(const GUID *product)
{
    RAWINPUTDEVICELIST *list;
    UINT n = 0, i;
    int found = 0;

    if (GetRawInputDeviceList(NULL, &n, sizeof(*list)) != 0 || !n)
        return 0;
    list = malloc(n * sizeof(*list));
    if (!list)
        return 0;
    n = GetRawInputDeviceList(list, &n, sizeof(*list));
    for (i = 0; i < n && n != (UINT)-1 && !found; i++) {
        RID_DEVICE_INFO info;
        char name[256];
        UINT sz = sizeof(info), nsz = sizeof(name);

        info.cbSize = sizeof(info);
        if (list[i].dwType != RIM_TYPEHID ||
            GetRawInputDeviceInfoA(list[i].hDevice, RIDI_DEVICEINFO, &info, &sz) == (UINT)-1 ||
            GetRawInputDeviceInfoA(list[i].hDevice, RIDI_DEVICENAME, name, &nsz) == (UINT)-1)
            continue;
        if (MAKELONG(info.hid.dwVendorId, info.hid.dwProductId) == (LONG)product->Data1 && strstr(name, "IG_"))
            found = 1;
    }
    free(list);
    return found;
}

struct enum_ctx { DIDEVICEINSTANCEA inst[PAD_DEVS]; int n; };

static BOOL CALLBACK enum_dev(LPCDIDEVICEINSTANCEA d, LPVOID p)
{
    struct enum_ctx *e = p;

    if (e->n < PAD_DEVS && !is_xinput(&d->guidProduct))
        e->inst[e->n++] = *d;
    return DIENUM_CONTINUE;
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

static void release_slot(struct pad_dev *d, struct wslot *s)
{
    if (s->eff_const) {
        IDirectInputEffect_Stop(s->eff_const);
        IDirectInputEffect_Release(s->eff_const);
    }
    if (s->eff_spring) {
        IDirectInputEffect_Stop(s->eff_spring);
        IDirectInputEffect_Release(s->eff_spring);
    }
    if (s->dev) {
        IDirectInputDevice8_Unacquire(s->dev);
        IDirectInputDevice8_Release(s->dev);
    }
    memset(s, 0, sizeof(*s));
    d->present = 0;
}

static void open_dinput(struct pad_dev *d, struct wslot *s, const DIDEVICEINSTANCEA *inst)
{
    static const DWORD offs[8] = {
        DIJOFS_X, DIJOFS_Y, DIJOFS_Z, DIJOFS_RX, DIJOFS_RY, DIJOFS_RZ, DIJOFS_SLIDER(0), DIJOFS_SLIDER(1),
    };
    IDirectInputDevice8A *dev;
    DIDEVCAPS caps;
    DIPROPRANGE range;
    int k, type;

    if (FAILED(IDirectInput8_CreateDevice(W.di, &inst->guidInstance, &dev, NULL)))
        return;
    caps.dwSize = sizeof(caps);
    if (FAILED(IDirectInputDevice8_SetDataFormat(dev, &c_dfDIJoystick2)) ||
        FAILED(IDirectInputDevice8_GetCapabilities(dev, &caps))) {
        IDirectInputDevice8_Release(dev);
        return;
    }
    memset(s, 0, sizeof(*s));
    memset(d, 0, sizeof(*d));
    s->src = SRC_DINPUT;
    s->dev = dev;
    s->guid = inst->guidInstance;
    /* force feedback needs the device to ourselves (in the background: the game's window has the focus) */
    if ((caps.dwFlags & DIDC_FORCEFEEDBACK) &&
        SUCCEEDED(IDirectInputDevice8_SetCooperativeLevel(dev, W.hwnd, DISCL_EXCLUSIVE | DISCL_BACKGROUND)))
        s->exclusive = 1;
    else
        IDirectInputDevice8_SetCooperativeLevel(dev, W.hwnd, DISCL_NONEXCLUSIVE | DISCL_BACKGROUND);
    range.diph.dwSize = sizeof(range);
    range.diph.dwHeaderSize = sizeof(range.diph);
    range.diph.dwHow = DIPH_DEVICE;
    range.diph.dwObj = 0;
    range.lMin = -32768;
    range.lMax = 32767;
    IDirectInputDevice8_SetProperty(dev, DIPROP_RANGE, &range.diph);
    /* a<n>: the axes the device has, in DIJOYSTATE2 order (X Y Z Rx Ry Rz, the sliders) */
    for (k = 0; k < 8; k++) {
        DIDEVICEOBJECTINSTANCEA o;

        o.dwSize = sizeof(o);
        s->axis_map[k] = SUCCEEDED(IDirectInputDevice8_GetObjectInfo(dev, &o, offs[k], DIPH_BYOFFSET)) ? d->naxes++ : -1;
    }
    d->nbuttons = caps.dwButtons > PAD_BUTTONS ? PAD_BUTTONS : (int)caps.dwButtons;
    d->nhats = caps.dwPOVs > PAD_HATS ? PAD_HATS : (int)caps.dwPOVs;
    d->present = 1;
    d->serial = ++W.serial;
    snprintf(d->name, sizeof(d->name), "%s", inst->tszProductName);
    type = GET_DIDEVICE_TYPE(inst->dwDevType);
    if (type == DI8DEVTYPE_DRIVING || name_has(d->name, "wheel") || name_has(d->name, "racing"))
        d->cls = name_has(d->name, "pedal") && !name_has(d->name, "wheel") ? PAD_PEDALS : PAD_WHEEL;
    else if (name_has(d->name, "pedal"))
        d->cls = PAD_PEDALS;
    else
        d->cls = PAD_STICK;
    d->ffb = s->exclusive ? PAD_FFB_FORCE : PAD_FFB_NONE;
    IDirectInputDevice8_Acquire(dev);
}

static void scan_dinput(struct pad_dev *dev, int n)
{
    struct enum_ctx e;
    int i, k;

    e.n = 0;
    if (FAILED(IDirectInput8_EnumDevices(W.di, DI8DEVCLASS_GAMECTRL, enum_dev, &e, DIEDFL_ATTACHEDONLY)))
        return;
    /* gone */
    for (i = 0; i < n; i++) {
        if (W.s[i].src != SRC_DINPUT)
            continue;
        for (k = 0; k < e.n && !IsEqualGUID(&e.inst[k].guidInstance, &W.s[i].guid); k++)
            ;
        if (k == e.n)
            release_slot(&dev[i], &W.s[i]);
    }
    /* new */
    for (k = 0; k < e.n; k++) {
        for (i = 0; i < n && !(W.s[i].src == SRC_DINPUT && IsEqualGUID(&e.inst[k].guidInstance, &W.s[i].guid)); i++)
            ;
        if (i < n)
            continue;
        for (i = 0; i < n && (dev[i].present || W.s[i].src); i++)
            ;
        if (i < n)
            open_dinput(&dev[i], &W.s[i], &e.inst[k]);
    }
}

static float ax(LONG v)
{
    return v < 0 ? v / 32768.0f : v / 32767.0f;
}

static void read_dinput(struct pad_dev *d, struct wslot *s)
{
    DIJOYSTATE2 st;
    const LONG *axes[8];
    HRESULT r;
    int k;

    IDirectInputDevice8_Poll(s->dev);
    r = IDirectInputDevice8_GetDeviceState(s->dev, sizeof(st), &st);
    if (r == DIERR_INPUTLOST || r == DIERR_NOTACQUIRED) {
        IDirectInputDevice8_Acquire(s->dev);
        IDirectInputDevice8_Poll(s->dev);
        r = IDirectInputDevice8_GetDeviceState(s->dev, sizeof(st), &st);
    }
    if (FAILED(r))
        return;                                 /* unplugged: the next scan drops it */
    axes[0] = &st.lX; axes[1] = &st.lY; axes[2] = &st.lZ; axes[3] = &st.lRx;
    axes[4] = &st.lRy; axes[5] = &st.lRz; axes[6] = &st.rglSlider[0]; axes[7] = &st.rglSlider[1];
    for (k = 0; k < 8; k++)
        if (s->axis_map[k] >= 0)
            d->axis[s->axis_map[k]] = ax(*axes[k]);
    for (k = 0; k < d->nbuttons; k++)
        d->button[k] = (st.rgbButtons[k] & 0x80) != 0;
    for (k = 0; k < d->nhats; k++) {
        DWORD a = st.rgdwPOV[k];

        d->hat[k] = LOWORD(a) == 0xFFFF ? 0 :
                    (a > 27000 || a < 9000 ? 1 : 0) | (a > 0 && a < 18000 ? 2 : 0) |
                    (a > 9000 && a < 27000 ? 4 : 0) | (a > 18000 ? 8 : 0);
    }
}

/* ---- XInput -------------------------------------------------------------------------------- */

static float stick(SHORT v, int flip)
{
    float f = v < 0 ? v / 32768.0f : v / 32767.0f;

    return flip ? -f : f;
}

static void poll_xinput(struct pad_dev *dev, int n)
{
    /* XINPUT_GAMEPAD_* bits for pad.h's buttons */
    static const WORD bits[PG_BUTTONS] = {
        0x1000, 0x2000, 0x4000, 0x8000, 0x0020, 0x0400, 0x0010, 0x0040, 0x0080, 0x0100, 0x0200,
        0x0001, 0x0002, 0x0004, 0x0008,
    };
    DWORD now = GetTickCount();
    int u, i, k;

    for (u = 0; u < 4; u++) {
        XSTATE st;
        struct pad_dev *d;

        /* an empty slot is slow to query: once a second */
        if (W.xslot[u] < 0 && (int)(now - W.xcheck[u]) < 0)
            continue;
        if (W.xget(u, &st) != ERROR_SUCCESS) {
            if (W.xslot[u] >= 0) {
                i = W.xslot[u];
                memset(&W.s[i], 0, sizeof(W.s[i]));
                dev[i].present = 0;
                W.xslot[u] = -1;
            }
            W.xcheck[u] = now + 1000;
            continue;
        }
        if (W.xslot[u] < 0) {
            for (i = 0; i < n && (dev[i].present || W.s[i].src); i++)
                ;
            if (i == n)
                continue;
            memset(&dev[i], 0, sizeof(dev[i]));
            memset(&W.s[i], 0, sizeof(W.s[i]));
            W.s[i].src = SRC_XINPUT;
            W.s[i].user = u;
            W.xslot[u] = i;
            d = &dev[i];
            d->present = 1;
            d->serial = ++W.serial;
            d->cls = PAD_GAMEPAD;
            d->ffb = W.xset ? PAD_FFB_RUMBLE : PAD_FFB_NONE;
            snprintf(d->name, sizeof(d->name), "XInput pad %d", u + 1);
            d->naxes = PG_AXES;
            d->nbuttons = PG_BUTTONS;
        }
        d = &dev[W.xslot[u]];
        /* y: down = + (XInput's up is +) */
        d->gaxis[PG_LX] = stick(st.Gamepad.sThumbLX, 0);
        d->gaxis[PG_LY] = stick(st.Gamepad.sThumbLY, 1);
        d->gaxis[PG_RX] = stick(st.Gamepad.sThumbRX, 0);
        d->gaxis[PG_RY] = stick(st.Gamepad.sThumbRY, 1);
        d->gaxis[PG_LT] = st.Gamepad.bLeftTrigger / 255.0f;
        d->gaxis[PG_RT] = st.Gamepad.bRightTrigger / 255.0f;
        for (k = 0; k < PG_BUTTONS; k++)
            d->gbutton[k] = (st.Gamepad.wButtons & bits[k]) != 0;
        /* the same as generic inputs: a0.. in the gamepad order, b0.. */
        for (k = 0; k < PG_AXES; k++)
            d->axis[k] = d->gaxis[k];
        for (k = 0; k < PG_BUTTONS; k++)
            d->button[k] = d->gbutton[k];
    }
}

void pad_backend_poll(struct pad_dev *dev, int n)
{
    MSG m;
    int i;

    if (n > PAD_DEVS)
        n = PAD_DEVS;
    while (W.hwnd && PeekMessageA(&m, W.hwnd, 0, 0, PM_REMOVE))
        DispatchMessageA(&m);
    if (W.xget)
        poll_xinput(dev, n);
    if (!W.di)
        return;
    if (W.rescan) {
        W.rescan = 0;
        scan_dinput(dev, n);
    }
    for (i = 0; i < n; i++)
        if (W.s[i].src == SRC_DINPUT && dev[i].present)
            read_dinput(&dev[i], &W.s[i]);
}

/* ---- force feedback ------------------------------------------------------------------------- */

static IDirectInputEffect *make_effect(struct wslot *s, const GUID *type, DWORD size, void *params)
{
    DWORD axes[1] = { DIJOFS_X };
    LONG dir[1] = { 0 };
    DIEFFECT e;
    IDirectInputEffect *eff;

    memset(&e, 0, sizeof(e));
    e.dwSize = sizeof(e);
    e.dwFlags = DIEFF_CARTESIAN | DIEFF_OBJECTOFFSETS;
    e.dwDuration = INFINITE;
    e.dwGain = DI_FFNOMINALMAX;
    e.dwTriggerButton = DIEB_NOTRIGGER;
    e.cAxes = 1;
    e.rgdwAxes = axes;
    e.rglDirection = dir;
    e.cbTypeSpecificParams = size;
    e.lpvTypeSpecificParams = params;
    if (FAILED(IDirectInputDevice8_CreateEffect(s->dev, type, &e, &eff, NULL)))
        return NULL;
    IDirectInputEffect_Start(eff, 1, 0);
    return eff;
}

static void set_effect(IDirectInputEffect *eff, DWORD size, void *params)
{
    DIEFFECT e;

    memset(&e, 0, sizeof(e));
    e.dwSize = sizeof(e);
    e.dwFlags = DIEFF_CARTESIAN | DIEFF_OBJECTOFFSETS;
    e.cbTypeSpecificParams = size;
    e.lpvTypeSpecificParams = params;
    IDirectInputEffect_SetParameters(eff, &e, DIEP_TYPESPECIFICPARAMS | DIEP_START);
}

void pad_backend_feedback(int slot, float force, float spring, float rumble)
{
    struct wslot *s;

    if (slot < 0 || slot >= PAD_DEVS)
        return;
    s = &W.s[slot];
    if (s->src == SRC_XINPUT && W.xset) {
        XVIBRATION v;

        v.wLeftMotorSpeed = (WORD)(rumble * 65535);
        v.wRightMotorSpeed = (WORD)(rumble * 65535);
        W.xset(s->user, &v);
        return;
    }
    if (s->src != SRC_DINPUT || !s->exclusive)
        return;
    if (!s->autocenter_off) {
        DIPROPDWORD p;

        /* the game's spring replaces the wheel's own centring */
        p.diph.dwSize = sizeof(p);
        p.diph.dwHeaderSize = sizeof(p.diph);
        p.diph.dwObj = 0;
        p.diph.dwHow = DIPH_DEVICE;
        p.dwData = DIPROPAUTOCENTER_OFF;
        IDirectInputDevice8_Unacquire(s->dev);
        IDirectInputDevice8_SetProperty(s->dev, DIPROP_AUTOCENTER, &p.diph);
        IDirectInputDevice8_Acquire(s->dev);
        s->autocenter_off = 1;
    }
    {
        DICONSTANTFORCE cf;

        cf.lMagnitude = (LONG)(force * DI_FFNOMINALMAX);
        if (!s->eff_const)
            s->eff_const = make_effect(s, &GUID_ConstantForce, sizeof(cf), &cf);
        else
            set_effect(s->eff_const, sizeof(cf), &cf);
    }
    {
        DICONDITION c;

        memset(&c, 0, sizeof(c));
        c.lPositiveCoefficient = c.lNegativeCoefficient = (LONG)(spring * DI_FFNOMINALMAX);
        c.dwPositiveSaturation = c.dwNegativeSaturation = DI_FFNOMINALMAX;
        if (!s->eff_spring)
            s->eff_spring = make_effect(s, &GUID_Spring, sizeof(c), &c);
        else
            set_effect(s->eff_spring, sizeof(c), &c);
    }
}

void pad_backend_quit(void)
{
    static struct pad_dev none;
    int i;

    for (i = 0; i < PAD_DEVS; i++) {
        if (W.s[i].src == SRC_XINPUT && W.xset) {
            XVIBRATION v = { 0, 0 };

            W.xset(W.s[i].user, &v);
        } else if (W.s[i].src == SRC_DINPUT) {
            release_slot(&none, &W.s[i]);
        }
    }
    if (W.di)
        IDirectInput8_Release(W.di);
    W.di = NULL;
    if (W.hwnd)
        DestroyWindow(W.hwnd);
    W.hwnd = NULL;
    W.inited = 0;
}
