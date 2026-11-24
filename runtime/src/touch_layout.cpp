// Drawn touch controls (docs/nvn/ANDROID-PORT.md A4): per-game layouts of round buttons, fighting-game macros,
// customizable visibility/size/position (NX_TOUCH_LAYOUT, NX_TOUCH_MACROS), and slow-motion state (NX_SLOWMO_*).
// Hit-tested by platform_android_input.cpp and drawn by the NVN present pass (nvn_present.cpp).
#include "touch_layout.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <nx/game.h>

namespace nx::plat {

namespace {

struct Named {
    const char* name;  // for NX_TOUCH_LAYOUT
    TouchButton b;
    bool default_visible = true;
};

// x, y: 0..1 across the landscape screen; r: a fraction of the screen height.
const Named kWonder[] = {
    {"A", {0.905f, 0.74f, 0.105f, kA, touch_label(kGlyphA)}},
    {"B", {0.775f, 0.86f, 0.085f, kB, touch_label(kGlyphB)}},
    {"Y", {0.775f, 0.60f, 0.085f, kY, touch_label(kGlyphY)}},
    {"X", {0.905f, 0.47f, 0.075f, kX, touch_label(kGlyphX)}},
    {"ZR", {0.955f, 0.25f, 0.055f, kZR, touch_label(kGlyphZ, kGlyphR)}},
    {"R", {0.955f, 0.07f, 0.045f, kR, touch_label(kGlyphR)}},
    {"L", {0.045f, 0.07f, 0.045f, kL, touch_label(kGlyphL)}},
    {"PLUS", {0.545f, 0.07f, 0.040f, kPlus, touch_label(kGlyphPlus)}},
    {"MINUS", {0.455f, 0.07f, 0.040f, kMinus, touch_label(kGlyphMinus)}},
};

const Named kP5R[] = {
    {"A", {0.940f, 0.66f, 0.068f, kA, touch_label(kGlyphA)}},
    {"B", {0.875f, 0.80f, 0.068f, kB, touch_label(kGlyphB)}},
    {"X", {0.875f, 0.52f, 0.068f, kX, touch_label(kGlyphX)}},
    {"Y", {0.810f, 0.66f, 0.068f, kY, touch_label(kGlyphY)}},
    {"R", {0.945f, 0.08f, 0.052f, kR, touch_label(kGlyphR)}},
    {"ZR", {0.945f, 0.24f, 0.052f, kZR, touch_label(kGlyphZ, kGlyphR)}},
    {"L", {0.055f, 0.08f, 0.052f, kL, touch_label(kGlyphL)}},
    {"ZL", {0.055f, 0.24f, 0.052f, kZL, touch_label(kGlyphZ, kGlyphL)}},
    {"MINUS", {0.440f, 0.07f, 0.045f, kMinus, touch_label(kGlyphMinus)}},
    {"PLUS", {0.560f, 0.07f, 0.045f, kPlus, touch_label(kGlyphPlus)}},
    {"UP", {0.135f, 0.31f, 0.048f, kUp, touch_label(kGlyphUp), TouchKind::kDpad}},
    {"DOWN", {0.135f, 0.49f, 0.048f, kDown, touch_label(kGlyphDown), TouchKind::kDpad}},
    {"LEFT", {0.085f, 0.40f, 0.048f, kLeft, touch_label(kGlyphLeft), TouchKind::kDpad}},
    {"RIGHT", {0.185f, 0.40f, 0.048f, kRight, touch_label(kGlyphRight), TouchKind::kDpad}},
    {"L3", {0.055f, 0.58f, 0.046f, kStickL, touch_label(kGlyphL, kGlyph3)}},
    {"R3", {0.740f, 0.82f, 0.046f, kStickR, touch_label(kGlyphR, kGlyph3)}},
};

const Named kP4AU[] = {
    {"A", {0.950f, 0.80f, 0.070f, kA, touch_label(kGlyphA)}},
    {"B", {0.855f, 0.80f, 0.070f, kB, touch_label(kGlyphB)}},
    {"X", {0.925f, 0.58f, 0.070f, kX, touch_label(kGlyphX)}},
    {"Y", {0.830f, 0.58f, 0.070f, kY, touch_label(kGlyphY)}},
    {"R", {0.735f, 0.58f, 0.060f, kR, touch_label(kGlyphR)}},
    {"ZR", {0.760f, 0.80f, 0.060f, kZR, touch_label(kGlyphZ, kGlyphR)}},
    {"L", {0.055f, 0.08f, 0.052f, kL, touch_label(kGlyphL)}},
    {"ZL", {0.055f, 0.24f, 0.052f, kZL, touch_label(kGlyphZ, kGlyphL)}},
    {"MINUS", {0.440f, 0.07f, 0.045f, kMinus, touch_label(kGlyphMinus)}},
    {"PLUS", {0.560f, 0.07f, 0.045f, kPlus, touch_label(kGlyphPlus)}},
    {"UP", {0.135f, 0.31f, 0.048f, kUp, touch_label(kGlyphUp), TouchKind::kDpad}},
    {"DOWN", {0.135f, 0.49f, 0.048f, kDown, touch_label(kGlyphDown), TouchKind::kDpad}},
    {"LEFT", {0.085f, 0.40f, 0.048f, kLeft, touch_label(kGlyphLeft), TouchKind::kDpad}},
    {"RIGHT", {0.185f, 0.40f, 0.048f, kRight, touch_label(kGlyphRight), TouchKind::kDpad}},
};

const Named kBBTAG[] = {
    {"A", {0.950f, 0.80f, 0.070f, kA, touch_label(kGlyphA)}},
    {"B", {0.855f, 0.80f, 0.070f, kB, touch_label(kGlyphB)}},
    {"X", {0.925f, 0.58f, 0.070f, kX, touch_label(kGlyphX)}},
    {"Y", {0.830f, 0.58f, 0.070f, kY, touch_label(kGlyphY)}},
    {"R", {0.735f, 0.58f, 0.060f, kR, touch_label(kGlyphR)}},
    {"ZR", {0.760f, 0.80f, 0.060f, kZR, touch_label(kGlyphZ, kGlyphR)}},
    {"L", {0.055f, 0.08f, 0.052f, kL, touch_label(kGlyphL)}},
    {"ZL", {0.055f, 0.24f, 0.052f, kZL, touch_label(kGlyphZ, kGlyphL)}},
    {"MINUS", {0.440f, 0.07f, 0.045f, kMinus, touch_label(kGlyphMinus)}},
    {"PLUS", {0.560f, 0.07f, 0.045f, kPlus, touch_label(kGlyphPlus)}},
    {"UP", {0.135f, 0.31f, 0.048f, kUp, touch_label(kGlyphUp), TouchKind::kDpad}},
    {"DOWN", {0.135f, 0.49f, 0.048f, kDown, touch_label(kGlyphDown), TouchKind::kDpad}},
    {"LEFT", {0.085f, 0.40f, 0.048f, kLeft, touch_label(kGlyphLeft), TouchKind::kDpad}},
    {"RIGHT", {0.185f, 0.40f, 0.048f, kRight, touch_label(kGlyphRight), TouchKind::kDpad}},
    {"L3", {0.290f, 0.84f, 0.048f, kStickL, touch_label(kGlyphL, kGlyph3)}, false},
    {"R3", {0.630f, 0.84f, 0.048f, kStickR, touch_label(kGlyphR, kGlyph3)}, false},
};

struct Layout {
    const char* game;
    const Named* buttons;
    size_t count;
    bool right_stick;
    bool fighting;
    uint64_t stick_full;
    float stick_x, stick_y;  // where the stick's ring is drawn at rest (radius kStickRing)
};

const Layout kLayouts[] = {
    {"wonder", kWonder, std::size(kWonder), false, false, kY, 0.15f, 0.72f},
    {"p5r", kP5R, std::size(kP5R), true, false, 0, 0.15f, 0.76f},
    {"p4au", kP4AU, std::size(kP4AU), false, true, 0, 0.15f, 0.76f},
    {"bbcf", kP4AU, std::size(kP4AU), false, true, 0, 0.15f, 0.76f},
    {"bbtag", kBBTAG, std::size(kBBTAG), false, true, 0, 0.15f, 0.76f},
};

const Layout* layout() {
    static const Layout* l = []() -> const Layout* {
        for (const auto& k : kLayouts)
            if (std::strcmp(game::kInfo.id, k.game) == 0) return &k;
        return nullptr;
    }();
    return l;
}

int env_int(const char* name, int fallback) {
    const char* e = std::getenv(name);
    return e && *e ? std::atoi(e) : fallback;
}

// NX_TOUCH_LAYOUT=A:x,y,r[,v];B:...: the launcher's place for `name` (optional v: 1 visible, 0 hidden).
bool layout_entry(const char* name, float& x, float& y, float& r, bool& visible) {
    const char* e = std::getenv("NX_TOUCH_LAYOUT");
    if (!e) return false;
    const std::string all = e;
    const size_t len = std::strlen(name);
    size_t pos = 0;
    while (pos < all.size()) {
        size_t end = all.find(';', pos);
        if (end == std::string::npos) end = all.size();
        const std::string item = all.substr(pos, end - pos);
        pos = end + 1;
        if (item.size() <= len || item.compare(0, len, name) != 0 || item[len] != ':') continue;
        float ix = 0, iy = 0, ir = 0;
        int iv = 1;
        int got = std::sscanf(item.c_str() + len + 1, "%f,%f,%f,%d", &ix, &iy, &ir, &iv);
        if (got < 3) continue;
        if (ix < 0.0f || ix > 1.0f || iy < 0.0f || iy > 1.0f || ir <= 0.01f || ir >= 0.30f) return false;
        x = ix, y = iy, r = ir;
        visible = (got < 4) ? true : (iv != 0);
        return true;
    }
    return false;
}

std::string upper_trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) a++;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) b--;
    std::string out;
    out.reserve(b - a);
    for (size_t i = a; i < b; i++) out.push_back(char(std::toupper(static_cast<unsigned char>(s[i]))));
    return out;
}

uint64_t parse_button_token(const std::string& tok) {
    if (tok == "A") return kA;
    if (tok == "B") return kB;
    if (tok == "X") return kX;
    if (tok == "Y") return kY;
    if (tok == "L" || tok == "L1") return kL;
    if (tok == "R" || tok == "R1") return kR;
    if (tok == "ZL" || tok == "L2") return kZL;
    if (tok == "ZR" || tok == "R2") return kZR;
    if (tok == "PLUS" || tok == "+" || tok == "START") return kPlus;
    if (tok == "MINUS" || tok == "-" || tok == "SELECT") return kMinus;
    if (tok == "UP" || tok == "DPAD_UP") return kUp;
    if (tok == "DOWN" || tok == "DPAD_DOWN") return kDown;
    if (tok == "LEFT" || tok == "DPAD_LEFT") return kLeft;
    if (tok == "RIGHT" || tok == "DPAD_RIGHT") return kRight;
    if (tok == "L3" || tok == "STICKL" || tok == "THUMBL") return kStickL;
    if (tok == "R3" || tok == "STICKR" || tok == "THUMBR") return kStickR;
    if (tok == "MODE" || tok == "GUIDE" || tok == "HOME") return kPadMode;
    if (tok == "B13" || tok == "BUTTON_13") return kPadB13;
    if (tok == "B14" || tok == "BUTTON_14") return kPadB14;
    if (tok == "B15" || tok == "BUTTON_15") return kPadB15;
    if (tok == "B16" || tok == "BUTTON_16") return kPadB16;
    return 0;
}

GamepadAction parse_gamepad_action(const std::string& tok) {
    if (tok == "MENU") return GamepadAction::kMenu;
    if (tok == "SLOW" || tok == "SLOWMO") return GamepadAction::kSlowMo;
    if (tok == "PAUSE") return GamepadAction::kFramePause;
    if (tok == "FSTEP" || tok == "STEP") return GamepadAction::kFrameStep;
    if (tok == "FREW" || tok == "REWIND") return GamepadAction::kFrameRewind;
    if (tok == "M1") return GamepadAction::kMacro1;
    if (tok == "M2") return GamepadAction::kMacro2;
    if (tok == "M3") return GamepadAction::kMacro3;
    if (tok == "M4") return GamepadAction::kMacro4;
    if (tok == "M5") return GamepadAction::kMacro5;
    if (tok == "M6") return GamepadAction::kMacro6;
    return GamepadAction::kNone;
}

int popcount64(uint64_t x) {
    int n = 0;
    while (x) {
        x &= (x - 1);
        n++;
    }
    return n;
}

uint64_t parse_button_combo(const std::string& expr) {
    uint64_t mask = 0;
    size_t pos = 0;
    while (pos < expr.size()) {
        size_t plus = expr.find('+', pos);
        if (plus == std::string::npos) plus = expr.size();
        mask |= parse_button_token(upper_trim(expr.substr(pos, plus - pos)));
        pos = plus + 1;
    }
    return mask;
}

uint64_t numpad_dir(char digit) {
    switch (digit) {
        case '1': return kDown | kLeft;
        case '2': return kDown;
        case '3': return kDown | kRight;
        case '4': return kLeft;
        case '5': return 0;
        case '6': return kRight;
        case '7': return kUp | kLeft;
        case '8': return kUp;
        case '9': return kUp | kRight;
        default: return ~0ull;
    }
}

bool parse_motion_macro(const std::string& spec, MotionMacro& out) {
    out = {};
    size_t plus = spec.find('+');
    std::string dirs = upper_trim(plus == std::string::npos ? spec : spec.substr(0, plus));
    uint64_t follow_btns = plus == std::string::npos ? 0 : parse_button_combo(spec.substr(plus + 1));
    if (dirs.empty()) return false;
    uint64_t prev_dir = ~0ull;
    for (char ch : dirs) {
        uint64_t d = numpad_dir(ch);
        if (d == ~0ull) continue;
        // Double-tap motions (66, 44, 22, 222) require a clean neutral frame between identical directions.
        if (prev_dir != ~0ull && d == prev_dir && d != 0) out.steps.push_back({0, 0, 2});
        out.steps.push_back({d, 0, 2});
        prev_dir = d;
    }
    if (out.steps.empty()) return false;
    if (follow_btns) {
        // Hold the final direction together with the attack button(s) for 4 frames so specials/supers register reliably.
        out.steps.back().buttons = follow_btns;
        out.steps.back().frames = 4;
    } else if (dirs == "66") {
        // Keep running forward while the player holds the forward-dash macro button.
        out.hold_after = kRight;
    }
    return true;
}

std::mutex g_cfg_lock;
std::shared_ptr<const TouchSnapshot> g_cfg;

std::atomic<int> g_speed_pct{100};
std::atomic<uint64_t> g_speed_gen{1};

std::atomic<bool> g_user_paused{false};
std::atomic<bool> g_menu_paused{false};
std::atomic<uint32_t> g_step_frames{0};
std::atomic<uint32_t> g_step_vsyncs{0};
std::atomic<uint32_t> g_step_audio_renders{0};
std::atomic<uint32_t> g_step_audio_samples{0};
std::atomic<int> g_rewind_offset{0};
std::atomic<int> g_history_count{0};
std::atomic<uint64_t> g_frame_ctrl_gen{1};
std::atomic<uint64_t> g_frame_hold_since_ns{0};
std::atomic<bool> g_paused_redraw{false};
std::atomic<bool> g_overlay_suppressed{false};

std::mutex g_clock_lock;
bool g_clock_paused = false;
uint64_t g_clock_pause_start = 0;
uint64_t g_clock_pause_step_ticks = 0;
int64_t g_clock_paused_total = 0;

std::atomic<int> g_stretch_mode{0};
std::atomic<bool> g_show_fps{false};
std::atomic<int> g_frameskip_mode{0};
std::atomic<bool> g_gamepad_swap{false};

void refresh_live_settings_locked() {
    g_stretch_mode.store(std::clamp(env_int("NX_STRETCH", 0), 0, 2), std::memory_order_relaxed);
    const char* fps = std::getenv("NX_SHOW_FPS");
    g_show_fps.store(fps && fps[0] == '1', std::memory_order_relaxed);
    const char* fs = std::getenv("NX_FRAMESKIP");
    int fsm = 0;
    if (fs && fs[0] == '2') fsm = 2;
    else if (fs && fs[0] == '1') fsm = 1;
    g_frameskip_mode.store(fsm, std::memory_order_relaxed);
    const char* gp = std::getenv("NX_GAMEPAD_LAYOUT");
    g_gamepad_swap.store(gp && std::strcmp(gp, "1") == 0, std::memory_order_relaxed);
}

std::shared_ptr<const TouchSnapshot> build_snapshot() {
    auto sp = std::make_shared<TouchSnapshot>();
    TouchSnapshot& c = *sp;

    const char* e_show = std::getenv("NX_TOUCH_SHOW");
    c.enabled = !(e_show && e_show[0] == '0');

    const char* e_hide = std::getenv("NX_TOUCH_HIDE");
    const char* e_op = std::getenv("NX_TOUCH_OPACITY");
    c.hidden = (e_hide && e_hide[0] == '1') ||
               (e_show && (e_show[0] == '2' || std::strcmp(e_show, "hide") == 0 || std::strcmp(e_show, "hidden") == 0)) ||
               (e_op && std::strcmp(e_op, "0") == 0);

    const char* e_mir = std::getenv("NX_TOUCH_MIRROR");
    c.mirrored = e_mir && e_mir[0] == '1';

    c.opacity_scale = float(std::clamp(env_int("NX_TOUCH_OPACITY", 85), 10, 100)) / 85.0f;

    const Layout* l = layout();
    const bool fighting = l && l->fighting;
    const bool is_bbtag = std::strcmp(game::kInfo.id, "bbtag") == 0;
    const bool bbtag_labels = is_bbtag && env_int("NX_TOUCH_LABELS", 0) == 0;

    // Stick defaults and overrides.
    c.stick_x = l ? l->stick_x : 0.15f;
    c.stick_y = l ? l->stick_y : 0.72f;
    c.stick_r = kStickRing;
    if (c.mirrored) c.stick_x = 1.0f - c.stick_x;
    c.stick_visible = true;
    layout_entry("STICK", c.stick_x, c.stick_y, c.stick_r, c.stick_visible);

    c.rstick_x = 0.635f;
    c.rstick_y = 0.76f;
    c.rstick_r = 0.095f;
    if (c.mirrored) c.rstick_x = 1.0f - c.rstick_x;
    c.rstick_visible = false;
    layout_entry("RSTICK", c.rstick_x, c.rstick_y, c.rstick_r, c.rstick_visible);

    // Fighting games default to Floating 8-Way Anti-Drift (mode 1) + D-pad output; other games keep Classic Analog (2).
    c.stick_mode = std::clamp(env_int("NX_TOUCH_STICK_MODE", fighting ? 1 : 2), 0, 2);
    c.rstick_mode = std::clamp(env_int("NX_TOUCH_RSTICK_MODE", 1), 0, 2);
    c.stick_dpad = env_int("NX_TOUCH_STICK_DPAD", fighting ? 1 : 0) != 0;

    // Diagonal zone: 1 = Easy Diagonals (54°), 0 = Balanced (45°), 2 = Strict Cardinals (36°).
    int diag_mode = env_int("NX_TOUCH_DIAG", fighting ? 1 : 0);
    c.diag_sin = (diag_mode == 1) ? 0.3090f : (diag_mode == 2) ? 0.4540f : 0.3827f;

    c.slowmo_mode = std::clamp(env_int("NX_SLOWMO_MODE", 0), 0, 3);
    c.slowmo_speed = std::clamp(env_int("NX_SLOWMO_SPEED", 50), 5, 100);

    c.frame_ctrl = env_int("NX_FRAME_CTRL", 0) != 0;
    c.frame_step = std::clamp(env_int("NX_FRAME_STEP", 1), 1, 120);
    const char* e_rew = std::getenv("NX_REWIND_BUFFER");
    // Visual frame-history rewind buffer capacity: 0 = off, 1 = default (300f / 5s), or explicit count (e.g. 90/180/300/600).
    // Enabled by default on BBTAG (300 frames = 5s); other games default to off unless frame controls are enabled.
    if (e_rew && *e_rew) {
        int v = std::atoi(e_rew);
        c.rewind_frames = (v <= 0) ? 0 : (v == 1 ? 300 : std::clamp(v, 30, 600));
    } else {
        c.rewind_frames = (c.frame_ctrl || is_bbtag) ? 300 : 0;
    }
    c.rewind_quality = std::clamp(env_int("NX_REWIND_QUALITY", 2), 0, 2);

    const float scale = float(std::clamp(env_int("NX_TOUCH_SIZE", 100), 50, 160)) / 100.0f;
    if (l) {
        for (size_t k = 0; k < l->count; k++) {
            TouchButton b = l->buttons[k].b;
            bool vis = l->buttons[k].default_visible;
            layout_entry(l->buttons[k].name, b.x, b.y, b.r, vis);
            if (!vis) continue;
            if (bbtag_labels) {
                if (std::strcmp(l->buttons[k].name, "Y") == 0) b.label = touch_label(kGlyphA);
                else if (std::strcmp(l->buttons[k].name, "X") == 0) b.label = touch_label(kGlyphB);
                else if (std::strcmp(l->buttons[k].name, "A") == 0) b.label = touch_label(kGlyphC);
                else if (std::strcmp(l->buttons[k].name, "B") == 0) b.label = touch_label(kGlyphD);
                else if (std::strcmp(l->buttons[k].name, "R") == 0) b.label = touch_label(kGlyphP);
            }
            b.r *= scale;
            c.buttons.push_back(b);
        }

        // Custom fighting-game macro buttons: NX_TOUCH_MACROS=M1:AD:BTN:Y+B;M2:BC:BTN:X+A;M3:QA:SEQ:236+Y
        if (const char* em = std::getenv("NX_TOUCH_MACROS"); em && *em) {
            static const float kMacroDefaults[6][3] = {
                {0.735f, 0.37f, 0.056f}, {0.835f, 0.37f, 0.056f}, {0.930f, 0.37f, 0.056f},
                {0.640f, 0.58f, 0.056f}, {0.665f, 0.80f, 0.056f}, {0.640f, 0.37f, 0.056f},
            };
            const std::string all = em;
            size_t pos = 0;
            while (pos < all.size()) {
                size_t end = all.find(';', pos);
                if (end == std::string::npos) end = all.size();
                std::string item = all.substr(pos, end - pos);
                pos = end + 1;
                size_t c1 = item.find(':');
                size_t c2 = c1 == std::string::npos ? std::string::npos : item.find(':', c1 + 1);
                size_t c3 = c2 == std::string::npos ? std::string::npos : item.find(':', c2 + 1);
                if (c1 == std::string::npos || c2 == std::string::npos || c3 == std::string::npos) continue;
                std::string slot = upper_trim(item.substr(0, c1));
                std::string lbl = upper_trim(item.substr(c1 + 1, c2 - c1 - 1));
                std::string type = upper_trim(item.substr(c2 + 1, c3 - c2 - 1));
                std::string spec = item.substr(c3 + 1);
                if (slot.size() != 2 || slot[0] != 'M' || slot[1] < '1' || slot[1] > '6') continue;
                int slot_idx = slot[1] - '1';
                float mx = kMacroDefaults[slot_idx][0], my = kMacroDefaults[slot_idx][1], mr = kMacroDefaults[slot_idx][2];
                bool mvis = true;
                layout_entry(slot.c_str(), mx, my, mr, mvis);
                uint32_t label = lbl.empty() ? touch_label_str(slot.c_str()) : touch_label_str(lbl.c_str());
                if (type == "BTN") {
                    uint64_t mask = parse_button_combo(spec);
                    if (!mask) continue;
                    c.macro_slots[slot_idx] = {true, false, mask, -1};
                    if (mvis) c.buttons.push_back({mx, my, mr * scale, mask, label, TouchKind::kButton, -1});
                } else if (type == "SEQ") {
                    MotionMacro mm;
                    if (!parse_motion_macro(spec, mm)) continue;
                    int midx = int(c.motions.size());
                    c.motions.push_back(std::move(mm));
                    c.macro_slots[slot_idx] = {true, true, 0, int8_t(midx)};
                    if (mvis) c.buttons.push_back({mx, my, mr * scale, 0, label, TouchKind::kMotion, int8_t(midx)});
                }
            }
        }

        // Slow-motion button (SLOW): enabled whenever NX_SLOWMO_MODE > 0; NX_TOUCH_LAYOUT stores its position & size.
        if (c.slowmo_mode > 0) {
            float sx = 0.500f, sy = 0.175f, sr = 0.048f;
            bool ignored_vis = true;
            layout_entry("SLOW", sx, sy, sr, ignored_vis);
            c.buttons.push_back({sx, sy, sr * scale, 0, touch_label_str("SL"), TouchKind::kSlowMo, -1});
        }

        // On-screen Frame Controls (FREW F- and FSTEP F+): tap to pause & step back/forward; hold >= 1s to resume.
        if (c.frame_ctrl) {
            float rx = 0.355f, ry = 0.175f, rr = 0.044f;
            bool rvis = true;
            layout_entry("FREW", rx, ry, rr, rvis);
            if (rvis) c.buttons.push_back({rx, ry, rr * scale, 0, touch_label_str("F-"), TouchKind::kFrameRewind, -1});

            float fx = 0.645f, fy = 0.175f, fr = 0.044f;
            bool fvis = true;
            layout_entry("FSTEP", fx, fy, fr, fvis);
            if (fvis) c.buttons.push_back({fx, fy, fr * scale, 0, touch_label_str("F+"), TouchKind::kFrameStep, -1});
        }
    }

    // Physical gamepad hotkey & macro bindings: NX_GAMEPAD_BINDS=MENU:L3+R3;SLOW:L3;PAUSE:R3;FSTEP:R1;FREW:L1;M1:ZL
    if (const char* gb = std::getenv("NX_GAMEPAD_BINDS"); gb && *gb) {
        const std::string all = gb;
        size_t pos = 0;
        while (pos < all.size()) {
            size_t end = all.find(';', pos);
            if (end == std::string::npos) end = all.size();
            std::string item = all.substr(pos, end - pos);
            pos = end + 1;
            size_t colon = item.find(':');
            if (colon == std::string::npos) continue;
            GamepadAction act = parse_gamepad_action(upper_trim(item.substr(0, colon)));
            if (act == GamepadAction::kNone) continue;
            std::string expr = item.substr(colon + 1);
            uint64_t mask = 0;
            int32_t extra_key = 0;
            size_t p = 0;
            while (p < expr.size()) {
                size_t plus = expr.find('+', p);
                if (plus == std::string::npos) plus = expr.size();
                std::string tok = upper_trim(expr.substr(p, plus - p));
                p = plus + 1;
                if (tok.rfind("KEY_", 0) == 0 && tok.size() > 4) {
                    int kc = std::atoi(tok.c_str() + 4);
                    if (kc > 0) extra_key = kc;
                } else {
                    mask |= parse_button_token(tok);
                }
            }
            if (!mask && extra_key <= 0) continue;
            if (mask & kPadMode) c.pad_mode_bound = true;
            c.gamepad_binds.push_back({mask, extra_key, act});
        }
        // Multi-button combos (e.g. L3+R3) match before single-button binds (e.g. L3) so combos don't misfire singles.
        std::stable_sort(c.gamepad_binds.begin(), c.gamepad_binds.end(),
                         [](const GamepadBind& a, const GamepadBind& b) {
                             int ca = popcount64(a.mask) + (a.extra_key > 0 ? 1 : 0);
                             int cb = popcount64(b.mask) + (b.extra_key > 0 ? 1 : 0);
                             return ca > cb;
                         });
    }

    refresh_live_settings_locked();
    return sp;
}

std::shared_ptr<const TouchSnapshot> ensure_snapshot() {
    std::lock_guard lk(g_cfg_lock);
    if (!g_cfg) g_cfg = build_snapshot();
    return g_cfg;
}

}  // namespace

Glyph glyph_for_char(char ch) {
    unsigned char u = static_cast<unsigned char>(std::toupper(static_cast<unsigned char>(ch)));
    if (u >= '0' && u <= '9') return Glyph(kGlyphDigit0 + (u - '0'));
    switch (u) {
        case 'A': return kGlyphA;
        case 'B': return kGlyphB;
        case 'C': return kGlyphC;
        case 'D': return kGlyphD;
        case 'E': return kGlyphE;
        case 'F': return kGlyphF;
        case 'G': return kGlyphG;
        case 'H': return kGlyphH;
        case 'I': return kGlyphI;
        case 'J': return kGlyphJ;
        case 'K': return kGlyphK;
        case 'L': return kGlyphL;
        case 'M': return kGlyphM;
        case 'N': return kGlyphN;
        case 'O': return kGlyphO;
        case 'P': return kGlyphP;
        case 'Q': return kGlyphQ;
        case 'R': return kGlyphR;
        case 'S': return kGlyphS;
        case 'T': return kGlyphT;
        case 'U': return kGlyphU;
        case 'V': return kGlyphV;
        case 'W': return kGlyphW;
        case 'X': return kGlyphX;
        case 'Y': return kGlyphY;
        case 'Z': return kGlyphZ;
        case '+': return kGlyphPlus;
        case '-': return kGlyphMinus;
        case '^': return kGlyphUp;
        case '<': return kGlyphLeft;
        case '>': return kGlyphRight;
        default: return kGlyphNone;
    }
}

uint32_t touch_label_str(const char* s) {
    if (!s || !s[0]) return 0;
    Glyph g1 = glyph_for_char(s[0]);
    Glyph g2 = s[1] ? glyph_for_char(s[1]) : kGlyphNone;
    return touch_label(g1, g2);
}

void touch_reload(bool reset_speed) {
    auto next = build_snapshot();
    {
        std::lock_guard lk(g_cfg_lock);
        g_cfg = std::move(next);
    }
    if (reset_speed) {
        set_game_speed_pct(100);
        g_user_paused.store(false, std::memory_order_release);
        g_menu_paused.store(false, std::memory_order_release);
        g_step_frames.store(0, std::memory_order_release);
        g_step_vsyncs.store(0, std::memory_order_release);
        g_step_audio_renders.store(0, std::memory_order_release);
        g_step_audio_samples.store(0, std::memory_order_release);
        g_rewind_offset.store(0, std::memory_order_release);
        g_frame_hold_since_ns.store(0, std::memory_order_release);
        g_overlay_suppressed.store(false, std::memory_order_release);
    }
    request_paused_redraw();
}

std::shared_ptr<const TouchSnapshot> touch_snapshot() { return ensure_snapshot(); }

bool touch_enabled() { return ensure_snapshot()->enabled; }
bool touch_hidden() { return ensure_snapshot()->hidden; }
bool touch_mirrored() { return ensure_snapshot()->mirrored; }
float touch_opacity_scale() { return ensure_snapshot()->opacity_scale; }

bool touch_stick_visible() { return ensure_snapshot()->stick_visible; }
int touch_stick_mode() { return ensure_snapshot()->stick_mode; }
bool touch_stick_outputs_dpad() { return ensure_snapshot()->stick_dpad; }
float touch_diag_sin() { return ensure_snapshot()->diag_sin; }

int slowmo_mode() { return ensure_snapshot()->slowmo_mode; }
int slowmo_target_speed() { return ensure_snapshot()->slowmo_speed; }

int game_speed_pct() { return g_speed_pct.load(std::memory_order_relaxed); }

void set_game_speed_pct(int pct) {
    int clamped = std::clamp(pct, 5, 100);
    if (g_speed_pct.exchange(clamped, std::memory_order_relaxed) != clamped) {
        g_speed_gen.fetch_add(1, std::memory_order_release);
        request_paused_redraw();
    }
}

uint64_t game_speed_gen() { return g_speed_gen.load(std::memory_order_acquire); }

bool frame_controls_enabled() { return ensure_snapshot()->frame_ctrl; }
int frame_step_count() { return ensure_snapshot()->frame_step; }
int rewind_buffer_frames() { return ensure_snapshot()->rewind_frames; }
int rewind_buffer_quality() { return ensure_snapshot()->rewind_quality; }
bool rewind_buffer_enabled() { return ensure_snapshot()->rewind_frames > 0; }

bool frame_paused() {
    return g_user_paused.load(std::memory_order_acquire) || g_menu_paused.load(std::memory_order_acquire);
}

bool user_frame_paused() { return g_user_paused.load(std::memory_order_acquire); }

void set_user_frame_paused(bool paused) {
    bool prev = g_user_paused.exchange(paused, std::memory_order_acq_rel);
    if (!paused) {
        g_rewind_offset.store(0, std::memory_order_release);
        g_step_frames.store(0, std::memory_order_release);
        g_step_vsyncs.store(0, std::memory_order_release);
        g_step_audio_renders.store(0, std::memory_order_release);
        g_step_audio_samples.store(0, std::memory_order_release);
        g_frame_hold_since_ns.store(0, std::memory_order_release);
    }
    if (prev != paused) {
        g_paused_redraw.store(true, std::memory_order_release);
        g_frame_ctrl_gen.fetch_add(1, std::memory_order_release);
        g_speed_gen.fetch_add(1, std::memory_order_release);
    }
}

bool menu_paused() { return g_menu_paused.load(std::memory_order_acquire); }

void set_menu_paused(bool paused) {
    bool prev = g_menu_paused.exchange(paused, std::memory_order_acq_rel);
    if (!paused && !g_user_paused.load(std::memory_order_acquire)) {
        g_rewind_offset.store(0, std::memory_order_release);
        g_step_frames.store(0, std::memory_order_release);
        g_step_vsyncs.store(0, std::memory_order_release);
    }
    if (prev != paused) {
        g_paused_redraw.store(true, std::memory_order_release);
        g_frame_ctrl_gen.fetch_add(1, std::memory_order_release);
        g_speed_gen.fetch_add(1, std::memory_order_release);
    }
}

void request_frame_step() {
    const int step = frame_step_count();
    int off = g_rewind_offset.load(std::memory_order_acquire);
    int live_steps = step;
    if (off > 0) {
        if (off >= step) {
            g_rewind_offset.store(off - step, std::memory_order_release);
            g_paused_redraw.store(true, std::memory_order_release);
            g_frame_ctrl_gen.fetch_add(1, std::memory_order_release);
            return;
        }
        g_rewind_offset.store(0, std::memory_order_release);
        live_steps = step - off;
    }
    g_user_paused.store(true, std::memory_order_release);
    g_step_frames.fetch_add(uint32_t(live_steps), std::memory_order_acq_rel);
    g_step_vsyncs.fetch_add(uint32_t(live_steps), std::memory_order_acq_rel);
    // Advance audio by live_steps video frames (~16.67 ms = 3 x 5 ms render frames = 800 @ 48 kHz per frame).
    g_step_audio_renders.fetch_add(uint32_t(live_steps) * 3u, std::memory_order_acq_rel);
    g_step_audio_samples.fetch_add(uint32_t(live_steps) * 800u, std::memory_order_acq_rel);
    g_paused_redraw.store(true, std::memory_order_release);
    g_frame_ctrl_gen.fetch_add(1, std::memory_order_release);
    g_speed_gen.fetch_add(1, std::memory_order_release);
}

void request_frame_rewind() {
    g_user_paused.store(true, std::memory_order_release);
    const int step = frame_step_count();
    int max_off = std::max(0, g_history_count.load(std::memory_order_acquire) - 1);
    int cur = g_rewind_offset.load(std::memory_order_acquire);
    int next = std::min(max_off, cur + step);
    if (next != cur) {
        g_rewind_offset.store(next, std::memory_order_release);
    }
    g_paused_redraw.store(true, std::memory_order_release);
    g_frame_ctrl_gen.fetch_add(1, std::memory_order_release);
    g_speed_gen.fetch_add(1, std::memory_order_release);
}

void begin_frame_hold(uint64_t now_ns) {
    uint64_t expected = 0;
    g_frame_hold_since_ns.compare_exchange_strong(expected, now_ns ? now_ns : 1, std::memory_order_acq_rel);
}

void end_frame_hold() { g_frame_hold_since_ns.store(0, std::memory_order_release); }

bool poll_frame_hold_resume(uint64_t now_ns) {
    constexpr uint64_t kHoldResumeNs = 1'000'000'000ull;  // 1.0 s hold on F- or F+ resumes normal playback
    uint64_t since = g_frame_hold_since_ns.load(std::memory_order_acquire);
    if (!since || now_ns <= since || (now_ns - since) < kHoldResumeNs) return false;
    if (g_frame_hold_since_ns.compare_exchange_strong(since, 0, std::memory_order_acq_rel)) {
        if (g_user_paused.load(std::memory_order_acquire)) {
            set_user_frame_paused(false);
            return true;
        }
    }
    return false;
}

int frame_rewind_offset() { return g_rewind_offset.load(std::memory_order_acquire); }
int frame_history_count() { return g_history_count.load(std::memory_order_acquire); }

void set_frame_history_count(int n) {
    g_history_count.store(std::max(0, n), std::memory_order_release);
}

void reset_frame_rewind() {
    if (g_rewind_offset.exchange(0, std::memory_order_acq_rel) != 0) {
        g_paused_redraw.store(true, std::memory_order_release);
        g_frame_ctrl_gen.fetch_add(1, std::memory_order_release);
    }
}

uint32_t consume_frame_step() {
    uint32_t cur = g_step_frames.load(std::memory_order_acquire);
    while (cur > 0) {
        if (g_step_frames.compare_exchange_weak(cur, cur - 1, std::memory_order_acq_rel)) {
            std::lock_guard lk(g_clock_lock);
            if (g_clock_paused) g_clock_pause_step_ticks += 320'000ull;  // +16.67 ms (1 Switch frame)
            return 1;
        }
    }
    return 0;
}

uint32_t consume_vsync_step() {
    uint32_t cur = g_step_vsyncs.load(std::memory_order_acquire);
    while (cur > 0) {
        if (g_step_vsyncs.compare_exchange_weak(cur, cur - 1, std::memory_order_acq_rel)) return 1;
    }
    return 0;
}

uint32_t consume_audio_render_step() {
    uint32_t cur = g_step_audio_renders.load(std::memory_order_acquire);
    while (cur > 0) {
        if (g_step_audio_renders.compare_exchange_weak(cur, cur - 1, std::memory_order_acq_rel)) return 1;
    }
    return 0;
}

uint32_t consume_audio_out_frames(uint32_t max_frames) {
    if (!max_frames) return 0;
    uint32_t cur = g_step_audio_samples.load(std::memory_order_acquire);
    while (cur > 0) {
        uint32_t take = std::min(cur, max_frames);
        if (g_step_audio_samples.compare_exchange_weak(cur, cur - take, std::memory_order_acq_rel)) return take;
    }
    return 0;
}

uint64_t adjust_guest_ticks(uint64_t raw_ticks, int64_t* effective_pause_out) {
    const bool paused = frame_paused();
    std::lock_guard lk(g_clock_lock);
    if (paused) {
        if (!g_clock_paused) {
            g_clock_paused = true;
            g_clock_pause_start = raw_ticks;
            g_clock_pause_step_ticks = 0;
        }
        uint64_t stepped = g_clock_pause_start + g_clock_pause_step_ticks;
        int64_t eff_pause = g_clock_paused_total + int64_t(raw_ticks - stepped);
        if (effective_pause_out) *effective_pause_out = eff_pause;
        int64_t adj = int64_t(raw_ticks) - eff_pause;
        return adj > 0 ? uint64_t(adj) : 0;
    }
    if (g_clock_paused) {
        uint64_t stepped = g_clock_pause_start + g_clock_pause_step_ticks;
        g_clock_paused_total += int64_t(raw_ticks - stepped);
        g_clock_paused = false;
        g_clock_pause_step_ticks = 0;
    }
    if (effective_pause_out) *effective_pause_out = g_clock_paused_total;
    int64_t adj = int64_t(raw_ticks) - g_clock_paused_total;
    return adj > 0 ? uint64_t(adj) : 0;
}

uint64_t frame_ctrl_gen() { return g_frame_ctrl_gen.load(std::memory_order_acquire); }

void request_paused_redraw() {
    g_paused_redraw.store(true, std::memory_order_release);
    g_frame_ctrl_gen.fetch_add(1, std::memory_order_release);
}

bool consume_paused_redraw() { return g_paused_redraw.exchange(false, std::memory_order_acq_rel); }

bool touch_overlay_suppressed() { return g_overlay_suppressed.load(std::memory_order_acquire); }

void set_touch_overlay_suppressed(bool suppressed) {
    if (g_overlay_suppressed.exchange(suppressed, std::memory_order_acq_rel) != suppressed) {
        request_paused_redraw();
    }
}

int present_stretch_mode() {
    ensure_snapshot();
    return g_stretch_mode.load(std::memory_order_relaxed);
}

bool show_fps_enabled() {
    ensure_snapshot();
    return g_show_fps.load(std::memory_order_relaxed);
}

int frameskip_live_mode() {
    ensure_snapshot();
    return g_frameskip_mode.load(std::memory_order_relaxed);
}

bool gamepad_swap_live() {
    ensure_snapshot();
    return g_gamepad_swap.load(std::memory_order_relaxed);
}

void refresh_live_settings() {
    std::lock_guard lk(g_cfg_lock);
    refresh_live_settings_locked();
    request_paused_redraw();
}

const TouchButton* touch_buttons(size_t& count) {
    auto s = ensure_snapshot();
    count = s->buttons.size();
    return count ? s->buttons.data() : nullptr;
}

const MotionMacro* touch_motion_macro(int index) {
    auto s = ensure_snapshot();
    if (index < 0 || size_t(index) >= s->motions.size()) return nullptr;
    return &s->motions[size_t(index)];
}

bool touch_right_stick() { return layout() && layout()->right_stick; }

void touch_stick_rest(float& x, float& y, float& r) {
    auto s = ensure_snapshot();
    x = s->stick_x, y = s->stick_y, r = s->stick_r;
}

bool touch_stick_side(const TouchSnapshot& s, float x) {
    return s.stick_x < 0.5f ? x < 0.5f : x >= 0.5f;
}

bool touch_stick_side(float x) {
    auto s = ensure_snapshot();
    return touch_stick_side(*s, x);
}

uint64_t touch_stick_full_button() { return layout() ? layout()->stick_full : 0; }

bool touch_dpad_bounds(const TouchSnapshot& s, float aspect, float& cx, float& cy, float& outer_r) {
    const auto& v = s.buttons;
    float sx = 0, sy = 0;
    int n = 0;
    for (const auto& b : v) {
        if (b.kind == TouchKind::kDpad) sx += b.x, sy += b.y, n++;
    }
    if (n == 0) return false;
    cx = sx / float(n);
    cy = sy / float(n);
    outer_r = 0.0f;
    for (const auto& b : v) {
        if (b.kind == TouchKind::kDpad) {
            float d = std::hypot((b.x - cx) * aspect, b.y - cy) + b.r;
            if (d > outer_r) outer_r = d;
        }
    }
    return outer_r > 0.01f;
}

bool touch_dpad_bounds(float aspect, float& cx, float& cy, float& outer_r) {
    auto s = ensure_snapshot();
    return touch_dpad_bounds(*s, aspect, cx, cy, outer_r);
}

int touch_hit_index(const TouchSnapshot& s, float x, float y, float aspect) {
    const auto& b = s.buttons;
    int best = -1;
    float best_d = 1e9f;
    for (size_t k = 0; k < b.size(); k++) {
        float d = std::hypot((x - b[k].x) * aspect, y - b[k].y) / b[k].r;
        if (d < 1.35f && d < best_d) best = int(k), best_d = d;  // a little past the drawn edge still counts
    }
    return best;
}

int touch_hit_index(float x, float y, float aspect) {
    auto s = ensure_snapshot();
    return touch_hit_index(*s, x, y, aspect);
}

uint64_t touch_hit(float x, float y, float aspect) {
    auto s = ensure_snapshot();
    const auto& b = s->buttons;
    int idx = touch_hit_index(*s, x, y, aspect);
    if (idx < 0) return 0;
    uint64_t best = b[idx].button;
    constexpr uint64_t kDpadV = kUp | kDown, kDpadH = kLeft | kRight;
    if (b[idx].kind == TouchKind::kDpad && (best & (kDpadV | kDpadH))) {
        uint64_t ortho_mask = (best & kDpadV) ? kDpadH : kDpadV;
        uint64_t ortho = 0;
        float ortho_d = 1.55f;
        for (size_t k = 0; k < b.size(); k++) {
            if (b[k].kind != TouchKind::kDpad || !(b[k].button & ortho_mask)) continue;
            float d = std::hypot((x - b[k].x) * aspect, y - b[k].y) / b[k].r;
            if (d < ortho_d) ortho = b[k].button, ortho_d = d;
        }
        best |= ortho;
    }
    return best;
}

#if !defined(__ANDROID__)
size_t touch_overlay(OverlayShape* out, size_t max) {
    static const bool demo = std::getenv("NX_OVERLAY_DEMO") != nullptr;
    if (!demo) return 0;
    auto s = ensure_snapshot();
    size_t k = 0;
    for (; k < s->buttons.size() && k < max; k++) {
        const auto& b = s->buttons[k];
        out[k] = {b.x, b.y, b.r, 0.22f, b.label};
    }
    if (s->stick_visible && k < max) {
        out[k++] = {s->stick_x, s->stick_y, s->stick_r, 0.10f};
    }
    return k;
}
#endif

}  // namespace nx::plat
