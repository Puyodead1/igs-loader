/*
 * The game page's Controllers section: the connected devices with their
 * inputs live, the game's controls (romset sw_controls) with their bindings
 * (IGS_PAD_<name> in the game's ini section), bind by moving an input,
 * per-binding inversion, deadzone, range (with calibration) and aim speed,
 * each control's value live, and a force feedback test.  core/pad.c does
 * the parsing and the values, as in the game.
 */
#include <algorithm>
#include <cmath>
#include <cstring>

#include "gui.h"
#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"
#include "pad.h"
#include "romset.h"

static struct pad_dev dev[PAD_DEVS], rest[PAD_DEVS];
static int backend = -1;                       /* -1 closed, 0 none, 1 open */
static std::string cap_ctl;                    /* binding by moving an input: the control */
static bool cap_add;
static double cap_until, nav_off_until;
static std::string cal_ctl;                    /* calibrating a range: the control, its alternative */
static int cal_alt;
static float cal_lo, cal_hi, cal_rest;
static int test_slot = -1;                     /* force feedback test */
static double test_t0;

static void devices(bool on)
{
    if (on && backend < 0) {
        backend = pad_backend_init() == 0;
        memset(dev, 0, sizeof(dev));
    } else if (!on && backend >= 0) {
        pad_backend_quit();
        backend = -1;
        memset(dev, 0, sizeof(dev));
        cap_ctl.clear();
        cal_ctl.clear();
        test_slot = -1;
    }
}

void pad_page_release()
{
    devices(false);
}

static std::string var(const sw_control &c)
{
    return std::string("IGS_PAD_") + c.name;
}

static std::string binding(const sw_info *sw, const sw_control &c, bool *custom)
{
    bool found;
    std::string v = app_ini_get(sw->name, var(c), &found);

    *custom = found && !v.empty();
    return *custom ? v : c.def;
}

static std::string join(const pad_src *s, int n)
{
    std::string out;
    char buf[192];

    for (int i = 0; i < n; i++) {
        pad_format(&s[i], buf, sizeof(buf));
        out += (i ? ";" : "") + std::string(buf);
    }
    return out.empty() ? "none" : out;
}

/* a bar: centred for -1..1, from the left for 0..1 */
static void bar(float v, bool centred, float w)
{
    ImVec2 p = ImGui::GetCursorScreenPos();
    float h = ImGui::GetTextLineHeight();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImU32 bg = ImGui::GetColorU32(ImGuiCol_FrameBg), fg = ImGui::GetColorU32(ImGuiCol_PlotHistogram);

    v = v < -1 ? -1 : v > 1 ? 1 : v;
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), bg);
    if (centred) {
        float c = p.x + w / 2, x = c + v * w / 2;
        dl->AddRectFilled(ImVec2(std::min(c, x), p.y), ImVec2(std::max(c, x), p.y + h), fg);
        dl->AddLine(ImVec2(c, p.y), ImVec2(c, p.y + h), ImGui::GetColorU32(ImGuiCol_Text));
    } else {
        dl->AddRectFilled(p, ImVec2(p.x + w * (v < 0 ? 0 : v), p.y + h), fg);
    }
    ImGui::Dummy(ImVec2(w, h));
}

static void lamp(bool on, const char *label)
{
    ImVec4 c = on ? ImVec4(.3f, 1, .3f, 1) : ImVec4(.45f, .45f, .45f, 1);

    ImGui::TextColored(c, "%s", label);
}

static void device_view(int slot)
{
    const pad_dev &d = dev[slot];
    float w = ImGui::GetFontSize() * 7;
    static const char *const gax[PG_AXES] = { "lx", "ly", "rx", "ry", "lt", "rt" };
    static const char *const gbt[PG_BUTTONS] = { "a", "b", "x", "y", "back", "guide", "start", "ls", "rs", "lb", "rb",
                                                 "up", "down", "left", "right" };
    char lb[16];

    if (d.cls == PAD_GAMEPAD) {
        for (int k = 0; k < PG_AXES; k++) {
            ImGui::Text("%-3s", gax[k]);
            ImGui::SameLine();
            bar(d.gaxis[k], k < PG_LT, w);
            if (k % 2 == 0)
                ImGui::SameLine(ImGui::GetFontSize() * 10);
        }
        for (int k = 0; k < PG_BUTTONS; k++) {
            if (k)
                ImGui::SameLine();
            lamp(d.gbutton[k], gbt[k]);
        }
        return;
    }
    for (int k = 0; k < d.naxes; k++) {
        snprintf(lb, sizeof(lb), "a%d", k);
        ImGui::Text("%-3s", lb);
        ImGui::SameLine();
        bar(d.axis[k], true, w);
        ImGui::SameLine();
        ImGui::Text("%+.2f", d.axis[k]);
        if (k % 2 == 0 && k + 1 < d.naxes)
            ImGui::SameLine(ImGui::GetFontSize() * 14);
    }
    for (int k = 0; k < d.nbuttons; k++) {
        if (k % 16)
            ImGui::SameLine();
        snprintf(lb, sizeof(lb), "b%d", k);
        lamp(d.button[k], lb);
    }
    for (int k = 0; k < d.nhats; k++) {
        snprintf(lb, sizeof(lb), "h%d", k);
        ImGui::Text("%s", lb);
        ImGui::SameLine();
        lamp(d.hat[k] & 1, "u");
        ImGui::SameLine();
        lamp(d.hat[k] & 4, "d");
        ImGui::SameLine();
        lamp(d.hat[k] & 8, "l");
        ImGui::SameLine();
        lamp(d.hat[k] & 2, "r");
    }
}

static void feedback_test(double now)
{
    double t = now - test_t0;

    if (test_slot < 0 || backend != 1)
        return;
    if (t < 0.5)
        pad_backend_feedback(test_slot, 0.5f, 0, 0.8f);
    else if (t < 1.0)
        pad_backend_feedback(test_slot, -0.5f, 0, 0.3f);
    else if (t < 2.0)
        pad_backend_feedback(test_slot, 0, 0.6f, 0);
    else {
        pad_backend_feedback(test_slot, 0, 0, 0);
        test_slot = -1;
    }
}

/* the control's value now, from the alternative that moves most */
static float value(const pad_src *s, int n, int kind, bool *active)
{
    float best = 0, most = -1;

    *active = false;
    for (int i = 0; i < n; i++) {
        int slot = pad_resolve(&s[i], dev);

        if (slot < 0)
            continue;
        *active = true;
        float v = pad_eval(&s[i], &dev[slot], kind);
        if (std::fabs(v) > most) {
            most = std::fabs(v);
            best = v;
        }
    }
    return best;
}

/* a slider / drag whose value is saved when let go */
static bool edit_float(const char *label, float *v, float lo, float hi, bool drag)
{
    static ImGuiID held_id;
    static float held;
    ImGuiID id = ImGui::GetID(label);
    float x = held_id == id ? held : *v;

    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6);
    if (drag)
        ImGui::DragFloat(label, &x, 0.01f, lo, hi, "%.2f");
    else
        ImGui::SliderFloat(label, &x, lo, hi, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemActive()) {
        held_id = id;
        held = x;
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        *v = x;
        held_id = 0;
        return true;
    }
    if (!ImGui::IsItemActive() && held_id == id)
        held_id = 0;
    return false;
}

static void options(const sw_info *sw, const sw_control &c, int kind, pad_src *s, int n)
{
    bool changed = false;

    for (int i = 0; i < n; i++) {
        char buf[192];
        int slot = pad_resolve(&s[i], dev), full = 0;
        float raw = slot >= 0 ? pad_raw(&s[i], &dev[slot], &full) : 0;
        bool inv = s[i].inv != 0, analog = s[i].type != PS_BUTTON && s[i].type != PS_HAT && s[i].type != PS_GBUTTON;

        ImGui::PushID(i);
        pad_format(&s[i], buf, sizeof(buf));
        ImGui::BulletText("%s", buf);
        ImGui::SameLine();
        ImGui::TextDisabled(slot < 0 ? "(not connected)" : "raw %+.2f", raw);
        if (ImGui::Checkbox("invert", &inv)) {
            s[i].inv = inv;
            changed = true;
        }
        if (analog) {
            float dz = s[i].dz > -9 ? s[i].dz : 0, lo = s[i].lo > -9 ? s[i].lo : full ? -1.f : 0.f,
                  hi = s[i].hi > -9 ? s[i].hi : 1.f;

            ImGui::SameLine();
            if (edit_float("deadzone", &dz, 0, 0.5f, false)) {
                s[i].dz = dz;
                changed = true;
            }
            if (edit_float("raw at rest", &lo, -1, 1, true)) {
                s[i].lo = lo;
                s[i].hi = hi;
                changed = true;
            }
            ImGui::SameLine();
            if (edit_float("raw at full", &hi, -1, 1, true)) {
                s[i].lo = lo;
                s[i].hi = hi;
                changed = true;
            }
            ImGui::SameLine();
            bool cal = cal_ctl == c.name && cal_alt == i;
            if (ImGui::Button(cal ? "Done" : "Calibrate")) {
                if (cal) {
                    /*
                     * A pedal: its travel starts at the end it rested at.  A
                     * centred axis keeps its direction.
                     */
                    if (cal_hi > cal_lo + 0.05f) {
                        float mid = (cal_lo + cal_hi) / 2, span = cal_hi - cal_lo;
                        bool top = std::fabs(cal_rest - mid) > span / 4 && cal_rest > mid;

                        if (std::fabs(cal_rest - mid) > span / 4)
                            s[i].inv = 0;
                        s[i].lo = top ? cal_hi : cal_lo;
                        s[i].hi = top ? cal_lo : cal_hi;
                        changed = true;
                    }
                    cal_ctl.clear();
                } else if (slot >= 0) {
                    cal_ctl = c.name;
                    cal_alt = i;
                    cal_lo = cal_hi = cal_rest = raw;
                }
            }
            if (cal) {
                cal_lo = std::min(cal_lo, raw);
                cal_hi = std::max(cal_hi, raw);
                ImGui::SameLine();
                ImGui::TextDisabled("move it end to end: %.2f .. %.2f", cal_lo, cal_hi);
            }
            if (kind == PC_AIM) {
                float vel = s[i].vel > -9 ? s[i].vel : 0;
                if (edit_float("aim speed (0 = absolute)", &vel, 0, 5, false)) {
                    s[i].vel = vel > 0 ? vel : -10.f;
                    changed = true;
                }
            }
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("remove")) {
            for (int k = i; k + 1 < n; k++)
                s[k] = s[k + 1];
            n--;
            changed = true;
            ImGui::PopID();
            break;
        }
        ImGui::PopID();
    }
    if (changed)
        app_ini_set(sw->name, var(c), join(s, n));
}

void pad_page(const sw_info *sw, bool game_running)
{
    int nc;
    const sw_control *ctl = sw_controls(sw, &nc);
    double now = ImGui::GetTime();
    ImGuiIO &io = ImGui::GetIO();

    if (!nc)
        return devices(false);
    if (!ImGui::CollapsingHeader("Controllers", ImGuiTreeNodeFlags_DefaultOpen))
        return devices(false);
    if (game_running) {
        /* the game opens them (force feedback needs a device to itself) */
        devices(false);
        ImGui::TextDisabled("The devices are the game's while it runs.");
    } else {
        devices(true);
        if (backend == 1)
            pad_backend_poll(dev, PAD_DEVS);
        feedback_test(now);
    }
    /* binding: gamepad buttons must not also press the UI's (nor while the UI is in the background) */
    if (!cap_ctl.empty() || now < nav_off_until || io.AppFocusLost || game_running)
        io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableGamepad;
    else
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;

    ImGui::SeparatorText("Devices");
    bool any = false;
    for (int i = 0; i < PAD_DEVS; i++) {
        const pad_dev &d = dev[i];

        if (!d.present)
            continue;
        any = true;
        ImGui::PushID(i);
        bool open = ImGui::TreeNode("dev", "%s  (%s%s)", d.name, pad_class_name(d.cls),
                                    d.ffb == PAD_FFB_FORCE ? ", force feedback" : d.ffb == PAD_FFB_RUMBLE ? ", rumble" : "");
        if (d.ffb) {
            ImGui::SameLine();
            ImGui::BeginDisabled(test_slot >= 0);
            if (ImGui::SmallButton("Test feedback")) {
                test_slot = i;
                test_t0 = now;
            }
            ImGui::EndDisabled();
        }
        if (open) {
            device_view(i);
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
    if (!any)
        ImGui::TextDisabled(game_running ? "" : backend == 1 ? "No controller connected." : "No controller support here.");

    /* the controls, by group */
    std::vector<std::string> groups;
    for (int i = 0; i < nc; i++)
        if (std::find(groups.begin(), groups.end(), ctl[i].group) == groups.end())
            groups.push_back(ctl[i].group);
    for (auto &g : groups) {
        ImGui::SeparatorText(g.empty() ? "Controls" : g.c_str());
        if (!ImGui::BeginTable(("pad" + g).c_str(), 4, ImGuiTableFlags_SizingFixedFit))
            continue;
        ImGui::TableSetupColumn("c", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 11);
        ImGui::TableSetupColumn("b", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("a");
        ImGui::TableSetupColumn("v", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 6);
        for (int i = 0; i < nc; i++) {
            const sw_control &c = ctl[i];
            int kind = pad_kind(c.kind);
            bool custom, active;
            std::string b = binding(sw, c, &custom);
            pad_src src[PAD_ALTS];
            int n = pad_parse(b.c_str(), src, PAD_ALTS);

            if (g != c.group)
                continue;
            ImGui::PushID(c.name);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            bool open = ImGui::TreeNodeEx("ctl", ImGuiTreeNodeFlags_SpanAvailWidth, "%s", c.text);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s: %s%s%s", c.name, c.kind, strcmp(c.key, "-") ? ", presses key " : "",
                                  strcmp(c.key, "-") ? c.key : "");
            ImGui::TableSetColumnIndex(1);
            ImGui::SetNextItemWidth(-1);
            std::string edit = b;
            if (!custom)
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            if (cap_ctl == c.name) {
                ImGui::TextColored(ImVec4(1, .8f, .3f, 1), "move an input on a device... (Esc cancels)");
            } else {
                ImGui::InputText("##b", &edit);
                if (ImGui::IsItemDeactivatedAfterEdit() && edit != b)
                    app_ini_set(sw->name, var(c), edit == c.def ? "" : edit.empty() ? "none" : edit);
            }
            if (!custom)
                ImGui::PopStyleColor();
            if (n == 0 && b != "none" && cap_ctl != c.name) {
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(1, .4f, .4f, 1), "?");
            }
            ImGui::TableSetColumnIndex(2);
            ImGui::BeginDisabled(backend != 1 || (!cap_ctl.empty() && cap_ctl != c.name));
            if (ImGui::SmallButton(cap_ctl == c.name ? "Cancel" : "Bind")) {
                if (cap_ctl == c.name) {
                    cap_ctl.clear();
                } else {
                    cap_ctl = c.name;
                    cap_add = false;
                    cap_until = now + 10;
                    memcpy(rest, dev, sizeof(rest));
                }
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Replace the binding: move the input (turn right, push, press)");
            ImGui::SameLine();
            if (ImGui::SmallButton("+") && cap_ctl.empty()) {
                cap_ctl = c.name;
                cap_add = true;
                cap_until = now + 10;
                memcpy(rest, dev, sizeof(rest));
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Add an input to the binding");
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(!custom);
            if (ImGui::SmallButton("Default"))
                app_ini_set(sw->name, var(c), "");
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::SmallButton("None"))
                app_ini_set(sw->name, var(c), "none");
            ImGui::TableSetColumnIndex(3);
            float v = value(src, n, kind, &active);
            if (!active)
                ImGui::TextDisabled("-");
            else if (kind == PC_BUTTON)
                lamp(v > 0.5f, v > 0.5f ? "pressed" : "up");
            else
                bar(v, kind == PC_AXIS || kind == PC_AIM, ImGui::GetFontSize() * 5.5f);

            /* binding by moving an input */
            if (cap_ctl == c.name) {
                char buf[192];

                for (int s = 0; s < PAD_DEVS; s++)
                    if (pad_detect(rest, dev, s, kind, buf, sizeof(buf))) {
                        std::string nb = cap_add && b != "none" ? b + ";" + buf : std::string(buf);
                        app_ini_set(sw->name, var(c), nb);
                        cap_ctl.clear();
                        nav_off_until = now + 0.6;
                        break;
                    }
                if (!cap_ctl.empty() && (now > cap_until || ImGui::IsKeyPressed(ImGuiKey_Escape))) {
                    cap_ctl.clear();
                    nav_off_until = now + 0.6;
                }
            }
            if (open) {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::TableSetColumnIndex(1);
                if (n)
                    options(sw, c, kind, src, n);
                else
                    ImGui::TextDisabled("unbound");
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::TextDisabled("Saved as IGS_PAD_<control> in the game's section; the keyboard keeps working.");
}

/* the controls and the devices, for test scripts (dump) */
void pad_page_dump(FILE *f, const sw_info *sw)
{
    int nc;
    const sw_control *ctl = sw_controls(sw, &nc);

    for (int i = 0; i < PAD_DEVS; i++)
        if (dev[i].present)
            fprintf(f, "  device %d %s (%s) axes %d buttons %d hats %d ffb %d\n", i, dev[i].name,
                    pad_class_name(dev[i].cls), dev[i].naxes, dev[i].nbuttons, dev[i].nhats, dev[i].ffb);
    for (int i = 0; i < nc; i++) {
        bool custom, active;
        std::string b = binding(sw, ctl[i], &custom);
        pad_src src[PAD_ALTS];
        int n = pad_parse(b.c_str(), src, PAD_ALTS);
        float v = value(src, n, pad_kind(ctl[i].kind), &active);

        fprintf(f, "  control %s %s key %s binding%s '%s' (%d parsed) value %s%.2f\n", ctl[i].name, ctl[i].kind,
                ctl[i].key, custom ? "" : " (default)", b.c_str(), n, active ? "" : "inactive ", v);
    }
}
