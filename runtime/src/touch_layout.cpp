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
#include <nx/runtime.h>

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

const Named kGGST[] = {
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
    {"bbtag", kGGST, std::size(kGGST), false, true, 0, 0.15f, 0.76f},
    {"ggst", kGGST, std::size(kGGST), false, true, 0, 0.15f, 0.76f},
    {"dbfz", kGGST, std::size(kGGST), false, true, 0, 0.15f, 0.76f},
    {"absolum", kGGST, std::size(kGGST), false, false, 0, 0.15f, 0.76f},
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
    if (tok == "REPLAY" || tok == "INSTANT_REPLAY") return GamepadAction::kInstantReplay;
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
std::atomic<uint64_t> g_history_total_seq{0};
std::atomic<uint32_t> g_history_width{0};
std::atomic<uint32_t> g_history_height{0};
std::atomic<bool> g_history_yuv{false};
std::atomic<uint64_t> g_frame_ctrl_gen{1};
std::atomic<uint64_t> g_frame_hold_since_ns{0};
std::atomic<bool> g_paused_redraw{false};
std::atomic<bool> g_overlay_suppressed{false};

// Instant Replay Studio state (guarded by g_replay_lock; g_replay_active mirrored as atomic for lock-free fast paths).
std::atomic<bool> g_replay_active{false};
std::mutex g_replay_lock;
constexpr int kReplaySpeeds[] = {10, 25, 50, 75, 100, 150, 200};
constexpr float kReplayZoomPresets[] = {1.0f, 1.75f, 2.5f, 3.75f};

struct ReplayState {
    bool active = false;
    bool playing = false;
    bool reverse = false;
    bool hud_hidden = false;
    bool exit_requested = false;
    double playhead = 0.0;   // 0 (oldest) .. clip_count - 1 (newest)
    int clip_count = 0;
    int raw_count = 0;
    int tail_trim = 0;       // frames skipped at tail (post-pause menu frames)
    bool trim_active = false;
    int loop_a = -1;
    int loop_b = -1;
    int speed_idx = 4;       // 100%
    float zoom = 1.0f;
    float cam_x = 0.5f;
    float cam_y = 0.5f;
    float target_zoom = 1.0f;
    float target_cam_x = 0.5f;
    float target_cam_y = 0.5f;
    int cam_rot = 0;         // 0=0°, 1=90° CW, 2=180°, 3=270° CW
    uint64_t last_tick_ns = 0;
    int hold_scrub_dir = 0;  // UI hold button (-1 rew, +1 fwd, -2 step-back hold, +2 step-fwd hold)
    uint64_t ui_step_hold_start_ns = 0, ui_step_last_rep_ns = 0;
    // Switch controller live state inside Replay Studio
    uint64_t pad_buttons = 0;
    float pad_lx = 0.0f, pad_ly = 0.0f;
    float pad_rx = 0.0f, pad_ry = 0.0f;
    float pad_lt = 0.0f, pad_rt = 0.0f;
    uint64_t l_hold_start_ns = 0, l_last_rep_ns = 0;
    uint64_t r_hold_start_ns = 0, r_last_rep_ns = 0;
    // Pause bookmark recorded when + (Start) is pressed during battle
    uint64_t pause_mark_seq = 0;
    uint64_t pause_mark_ns = 0;
} g_replay;

void clamp_cam_values(float& z, float& cx, float& cy) {
    z = std::clamp(z, 1.0f, 5.0f);
    if (z <= 1.001f) {
        z = 1.0f;
        cx = 0.5f;
        cy = 0.5f;
        return;
    }
    const float half = 0.5f / z;
    cx = std::clamp(cx, half, 1.0f - half);
    cy = std::clamp(cy, half, 1.0f - half);
}

void clamp_replay_camera_locked() {
    clamp_cam_values(g_replay.zoom, g_replay.cam_x, g_replay.cam_y);
    clamp_cam_values(g_replay.target_zoom, g_replay.target_cam_x, g_replay.target_cam_y);
}

void snap_replay_camera_target_locked() {
    clamp_cam_values(g_replay.zoom, g_replay.cam_x, g_replay.cam_y);
    g_replay.target_zoom = g_replay.zoom;
    g_replay.target_cam_x = g_replay.cam_x;
    g_replay.target_cam_y = g_replay.cam_y;
}

void clamp_replay_playhead_locked(bool wrap) {
    if (g_replay.clip_count <= 1) {
        g_replay.playhead = 0.0;
        return;
    }
    const double lo = (g_replay.loop_a >= 0 && g_replay.loop_b > g_replay.loop_a) ? double(g_replay.loop_a) : 0.0;
    const double hi = (g_replay.loop_a >= 0 && g_replay.loop_b > g_replay.loop_a)
                          ? double(std::min(g_replay.loop_b, g_replay.clip_count - 1))
                          : double(g_replay.clip_count - 1);
    const double span = hi - lo;
    if (span <= 0.0) {
        g_replay.playhead = lo;
        return;
    }
    if (wrap) {
        if (g_replay.playhead > hi) g_replay.playhead = lo + std::fmod(g_replay.playhead - lo, span + 1.0);
        else if (g_replay.playhead < lo) g_replay.playhead = hi - std::fmod(lo - g_replay.playhead, span + 1.0);
    }
    g_replay.playhead = std::clamp(g_replay.playhead, lo, hi);
}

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
    const bool is_bbcf = std::strcmp(game::kInfo.id, "bbcf") == 0;
    const bool is_bbtag = std::strcmp(game::kInfo.id, "bbtag") == 0;
    const bool is_ggst = std::strcmp(game::kInfo.id, "ggst") == 0;
    const bool is_dbfz = std::strcmp(game::kInfo.id, "dbfz") == 0;
    const bool is_absolum = std::strcmp(game::kInfo.id, "absolum") == 0;
    const bool game_labels = (is_bbcf || is_bbtag || is_ggst || is_dbfz) && env_int("NX_TOUCH_LABELS", 0) == 0;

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
    // Visual frame-history rewind & Instant Replay buffer capacity: 0 = off, 1 = default (300f / 5s),
    // or explicit count (90 / 180 / 300 / 600 / 900 / 1200 frames, up to 20s with YUV420 compression).
    // Enabled by default on BBTAG / GGST (600 frames = 10s @ YUV420); other games default to off unless frame controls are enabled.
    if (e_rew && *e_rew) {
        int v = std::atoi(e_rew);
        c.rewind_frames = (v <= 0) ? 0 : (v == 1 ? 300 : std::clamp(v, 30, 1200));
    } else {
        c.rewind_frames = is_bbtag ? 600 : ((is_ggst || is_bbcf) ? 300 : (c.frame_ctrl ? 300 : 0));
    }
    c.rewind_quality = std::clamp(env_int("NX_REWIND_QUALITY", (is_ggst || is_bbcf) ? 1 : ((is_dbfz || is_absolum) ? 2 : 3)), 0, 3);
    c.replay_rate_hz = (env_int("NX_REPLAY_RATE", 30) >= 50) ? 60 : 30;
    c.replay_telemetry = env_int("NX_REPLAY_TELEMETRY", 1) != 0;
    c.replay_pause_prompt = env_int("NX_REPLAY_PAUSE_PROMPT", (is_bbtag || is_absolum) ? 1 : 0) != 0;

    const float scale = float(std::clamp(env_int("NX_TOUCH_SIZE", 100), 50, 160)) / 100.0f;
    if (l) {
        struct LabelOverride {
            const char* btn;
            Glyph glyph;
        };
        static constexpr LabelOverride kBbcfLabels[] = {
            {"Y", kGlyphA}, {"X", kGlyphB}, {"A", kGlyphC}, {"B", kGlyphD},
        };
        static constexpr LabelOverride kBbtagLabels[] = {
            {"Y", kGlyphA}, {"X", kGlyphB}, {"A", kGlyphC}, {"B", kGlyphD}, {"R", kGlyphP},
        };
        static constexpr LabelOverride kGgstLabels[] = {
            {"Y", kGlyphP}, {"B", kGlyphK}, {"X", kGlyphS}, {"A", kGlyphH}, {"R", kGlyphD},
        };
        static constexpr LabelOverride kDbfzLabels[] = {
            {"Y", kGlyphL}, {"X", kGlyphM}, {"A", kGlyphH}, {"B", kGlyphS},
        };
        const LabelOverride* ov = is_bbcf ? kBbcfLabels
                                          : (is_dbfz ? kDbfzLabels : (is_ggst ? kGgstLabels : kBbtagLabels));
        const size_t ov_n = is_bbcf ? std::size(kBbcfLabels)
                                    : (is_dbfz ? std::size(kDbfzLabels)
                                               : (is_ggst ? std::size(kGgstLabels) : std::size(kBbtagLabels)));
        for (size_t k = 0; k < l->count; k++) {
            TouchButton b = l->buttons[k].b;
            bool vis = l->buttons[k].default_visible;
            layout_entry(l->buttons[k].name, b.x, b.y, b.r, vis);
            if (!vis) continue;
            if (game_labels) {
                for (size_t i = 0; i < ov_n; i++) {
                    if (std::strcmp(l->buttons[k].name, ov[i].btn) == 0) {
                        b.label = touch_label(ov[i].glyph);
                        break;
                    }
                }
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

        // On-screen Instant Replay launch button (RP): visible by default when rewind buffer is enabled (can be hidden/moved in Controls Editor).
        if (c.rewind_frames > 0) {
            float rpx = 0.500f, rpy = 0.070f, rpr = 0.042f;
            bool rpvis = true;
            layout_entry("REPLAY", rpx, rpy, rpr, rpvis);
            if (rpvis) c.buttons.push_back({rpx, rpy, rpr * scale, 0, touch_label_str("RP"), TouchKind::kInstantReplay, -1});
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
int replay_capture_rate() { return ensure_snapshot()->replay_rate_hz; }
bool replay_telemetry_enabled() { return ensure_snapshot()->replay_telemetry; }
bool rewind_buffer_enabled() { return ensure_snapshot()->rewind_frames > 0; }
bool replay_pause_prompt_enabled() { return ensure_snapshot()->replay_pause_prompt; }

bool frame_paused() {
    return g_user_paused.load(std::memory_order_acquire) || g_menu_paused.load(std::memory_order_acquire) ||
           g_replay_active.load(std::memory_order_acquire);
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

void request_frame_step_exact(int frames) {
    if (frames <= 0) return;
    g_rewind_offset.store(0, std::memory_order_release);
    if (!g_replay_active.load(std::memory_order_acquire)) g_user_paused.store(true, std::memory_order_release);
    g_step_frames.fetch_add(uint32_t(frames), std::memory_order_acq_rel);
    g_step_vsyncs.fetch_add(uint32_t(frames), std::memory_order_acq_rel);
    g_step_audio_renders.fetch_add(uint32_t(frames) * 3u, std::memory_order_acq_rel);
    g_step_audio_samples.fetch_add(uint32_t(frames) * 800u, std::memory_order_acq_rel);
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

void set_frame_history_info(int count, uint64_t total_seq, uint32_t w, uint32_t h, bool yuv) {
    g_history_count.store(std::max(0, count), std::memory_order_release);
    g_history_total_seq.store(total_seq, std::memory_order_release);
    g_history_width.store(w, std::memory_order_release);
    g_history_height.store(h, std::memory_order_release);
    g_history_yuv.store(yuv, std::memory_order_release);
}

void reset_frame_rewind() {
    if (g_rewind_offset.exchange(0, std::memory_order_acq_rel) != 0) {
        g_paused_redraw.store(true, std::memory_order_release);
        g_frame_ctrl_gen.fetch_add(1, std::memory_order_release);
    }
}

// ---- Instant Replay Studio implementation ---------------------------------------------------------------------

bool instant_replay_active() { return g_replay_active.load(std::memory_order_acquire); }

void note_game_pause_button_pressed(uint64_t now_ns) {
    uint64_t seq = g_history_total_seq.load(std::memory_order_acquire);
    std::lock_guard lk(g_replay_lock);
    // Step 2 frames before the + press so the game's pause-menu dim/overlay is excluded from the action clip.
    g_replay.pause_mark_seq = seq > 2 ? (seq - 2) : seq;
    g_replay.pause_mark_ns = now_ns;
}

bool replay_pause_bookmark_recent(uint64_t now_ns) {
    std::lock_guard lk(g_replay_lock);
    return g_replay.pause_mark_ns > 0 && now_ns >= g_replay.pause_mark_ns &&
           (now_ns - g_replay.pause_mark_ns) <= 15'000'000'000ull;
}

bool enter_instant_replay(bool from_pause_prompt) {
    const int hist = g_history_count.load(std::memory_order_acquire);
    if (hist <= 0) {
        nx::log("studio: enter_instant_replay refused (hist=%d)", hist);
        return false;
    }
    const uint64_t seq = g_history_total_seq.load(std::memory_order_acquire);
    const uint64_t now = monotonic_ns();
    {
        std::lock_guard lk(g_replay_lock);
        g_replay.active = true;
        g_replay.playing = false;
        g_replay.reverse = false;
        g_replay.hud_hidden = false;
        g_replay.exit_requested = false;
        g_replay.raw_count = hist;
        g_replay.tail_trim = 0;
        g_replay.trim_active = false;
        // If launched after pausing the battle with +, auto-trim the pause-menu frames at the tail.
        const bool recent_pause =
            g_replay.pause_mark_ns > 0 && now >= g_replay.pause_mark_ns &&
            (now - g_replay.pause_mark_ns) <= 15'000'000'000ull && seq > g_replay.pause_mark_seq;
        if ((from_pause_prompt || recent_pause) && seq > g_replay.pause_mark_seq) {
            uint64_t diff = seq - g_replay.pause_mark_seq;
            if (diff > 0 && diff < uint64_t(hist - 15)) {
                g_replay.tail_trim = int(diff);
                g_replay.trim_active = true;
            }
        }
        g_replay.clip_count = std::max(1, hist - g_replay.tail_trim);
        // Start paused right at the end of the clip (the exact moment the scene ended when Instant Replay was tapped).
        g_replay.playhead = double(std::max(0, g_replay.clip_count - 1));
        g_replay.loop_a = -1;
        g_replay.loop_b = -1;
        g_replay.speed_idx = 1;  // 25% (0.25x slow-motion)
        g_replay.zoom = 1.0f;
        g_replay.cam_x = 0.5f;
        g_replay.cam_y = 0.5f;
        g_replay.target_zoom = 1.0f;
        g_replay.target_cam_x = 0.5f;
        g_replay.target_cam_y = 0.5f;
        g_replay.cam_rot = 0;
        g_replay.last_tick_ns = now;
        g_replay.hold_scrub_dir = 0;
        g_replay.ui_step_hold_start_ns = g_replay.ui_step_last_rep_ns = 0;
        g_replay.pad_buttons = 0;
        g_replay.pad_lx = g_replay.pad_ly = g_replay.pad_rx = g_replay.pad_ry = 0.0f;
        g_replay.pad_lt = g_replay.pad_rt = 0.0f;
        g_replay.l_hold_start_ns = g_replay.l_last_rep_ns = 0;
        g_replay.r_hold_start_ns = g_replay.r_last_rep_ns = 0;
    }
    g_replay_active.store(true, std::memory_order_release);
    g_overlay_suppressed.store(true, std::memory_order_release);
    g_paused_redraw.store(true, std::memory_order_release);
    g_frame_ctrl_gen.fetch_add(1, std::memory_order_release);
    g_speed_gen.fetch_add(1, std::memory_order_release);
    nx::log("studio: enter_instant_replay ok (hist=%d, clip=%d, trim=%d)", hist, g_replay.clip_count, g_replay.tail_trim);
    return true;
}

void exit_instant_replay() {
    {
        std::lock_guard lk(g_replay_lock);
        g_replay.active = false;
        g_replay.playing = false;
        g_replay.exit_requested = false;
        g_replay.zoom = 1.0f;
        g_replay.cam_x = 0.5f;
        g_replay.cam_y = 0.5f;
        g_replay.target_zoom = 1.0f;
        g_replay.target_cam_x = 0.5f;
        g_replay.target_cam_y = 0.5f;
        g_replay.cam_rot = 0;
        g_replay.hold_scrub_dir = 0;
        g_replay.ui_step_hold_start_ns = g_replay.ui_step_last_rep_ns = 0;
        g_replay.pad_buttons = 0;
        g_replay.pad_lx = g_replay.pad_ly = g_replay.pad_rx = g_replay.pad_ry = 0.0f;
        g_replay.pad_lt = g_replay.pad_rt = 0.0f;
    }
    // Always resume real-time gameplay cleanly when exiting Instant Replay Studio.
    g_user_paused.store(false, std::memory_order_release);
    g_menu_paused.store(false, std::memory_order_release);
    g_rewind_offset.store(0, std::memory_order_release);
    g_step_frames.store(0, std::memory_order_release);
    g_step_vsyncs.store(0, std::memory_order_release);
    g_step_audio_renders.store(0, std::memory_order_release);
    g_step_audio_samples.store(0, std::memory_order_release);
    g_frame_hold_since_ns.store(0, std::memory_order_release);
    g_replay_active.store(false, std::memory_order_release);
    g_overlay_suppressed.store(false, std::memory_order_release);
    g_paused_redraw.store(true, std::memory_order_release);
    g_frame_ctrl_gen.fetch_add(1, std::memory_order_release);
    g_speed_gen.fetch_add(1, std::memory_order_release);
}

int instant_replay_history_offset() {
    std::lock_guard lk(g_replay_lock);
    if (!g_replay.active || g_replay.clip_count <= 0) return 0;
    int idx = std::clamp(int(std::lround(g_replay.playhead)), 0, g_replay.clip_count - 1);
    return (g_replay.clip_count - 1 - idx) + g_replay.tail_trim;
}

void instant_replay_camera(float& zoom, float& cam_x, float& cam_y, int* cam_rot_out) {
    std::lock_guard lk(g_replay_lock);
    zoom = g_replay.zoom;
    cam_x = g_replay.cam_x;
    cam_y = g_replay.cam_y;
    if (cam_rot_out) *cam_rot_out = g_replay.cam_rot & 3;
}

InstantReplayStatus instant_replay_status() {
    InstantReplayStatus st{};
    {
        std::lock_guard lk(g_replay_lock);
        st.active = g_replay.active;
        st.playing = g_replay.playing;
        st.reverse = g_replay.reverse;
        st.hud_hidden = g_replay.hud_hidden;
        st.exit_requested = g_replay.exit_requested;
        st.clip_count = g_replay.clip_count;
        st.frame_index = g_replay.clip_count > 0
                             ? std::clamp(int(std::lround(g_replay.playhead)), 0, g_replay.clip_count - 1)
                             : 0;
        st.loop_a = g_replay.loop_a;
        st.loop_b = g_replay.loop_b;
        st.speed_pct = kReplaySpeeds[std::clamp(g_replay.speed_idx, 0, int(std::size(kReplaySpeeds)) - 1)];
        st.zoom = g_replay.zoom;
        st.cam_x = g_replay.cam_x;
        st.cam_y = g_replay.cam_y;
        st.cam_rot = g_replay.cam_rot & 3;
        st.trim_active = g_replay.trim_active;
    }
    st.width = g_history_width.load(std::memory_order_acquire);
    st.height = g_history_height.load(std::memory_order_acquire);
    st.yuv = g_history_yuv.load(std::memory_order_acquire);
    return st;
}

bool consume_instant_replay_exit_request() {
    std::lock_guard lk(g_replay_lock);
    if (!g_replay.exit_requested) return false;
    g_replay.exit_requested = false;
    return true;
}

bool tick_instant_replay(uint64_t now_ns) {
    if (!g_replay_active.load(std::memory_order_acquire)) return false;
    std::lock_guard lk(g_replay_lock);
    if (!g_replay.active) return false;
    double dt = 0.0;
    if (g_replay.last_tick_ns > 0 && now_ns > g_replay.last_tick_ns) {
        dt = std::min(0.05, double(now_ns - g_replay.last_tick_ns) * 1e-9);
    }
    g_replay.last_tick_ns = now_ns;
    if (dt <= 0.0) return false;

    bool animating = false;
    const double speed_mul = double(kReplaySpeeds[std::clamp(g_replay.speed_idx, 0, int(std::size(kReplaySpeeds)) - 1)]) / 100.0;

    // 1. Hold-to-repeat single-frame stepping on L / R shoulder buttons OR UI hold-step buttons.
    constexpr uint64_t kRepDelayNs = 260'000'000ull;
    constexpr uint64_t kRepRateNs = 50'000'000ull;
    if ((g_replay.pad_buttons & kL) && g_replay.l_hold_start_ns > 0 && now_ns >= g_replay.l_hold_start_ns + kRepDelayNs &&
        now_ns >= g_replay.l_last_rep_ns + kRepRateNs) {
        g_replay.playing = false;
        g_replay.playhead -= 1.0;
        clamp_replay_playhead_locked(false);
        g_replay.l_last_rep_ns = now_ns;
        animating = true;
    }
    if ((g_replay.pad_buttons & kR) && g_replay.r_hold_start_ns > 0 && now_ns >= g_replay.r_hold_start_ns + kRepDelayNs &&
        now_ns >= g_replay.r_last_rep_ns + kRepRateNs) {
        g_replay.playing = false;
        g_replay.playhead += 1.0;
        clamp_replay_playhead_locked(false);
        g_replay.r_last_rep_ns = now_ns;
        animating = true;
    }
    if ((g_replay.hold_scrub_dir == -2 || g_replay.hold_scrub_dir == 2) && g_replay.ui_step_hold_start_ns > 0 &&
        now_ns >= g_replay.ui_step_hold_start_ns + kRepDelayNs && now_ns >= g_replay.ui_step_last_rep_ns + kRepRateNs) {
        g_replay.playing = false;
        g_replay.playhead += (g_replay.hold_scrub_dir > 0 ? 1.0 : -1.0);
        clamp_replay_playhead_locked(false);
        g_replay.ui_step_last_rep_ns = now_ns;
        animating = true;
    }

    // 2. Smooth analog/digital Rewind (ZL / L2 / UI hold) & Fast-Forward (ZR / R2 / UI hold) & R-Stick X jog.
    float rew_amt = std::max(g_replay.pad_lt, (g_replay.pad_buttons & kZL) ? 1.0f : 0.0f);
    float fwd_amt = std::max(g_replay.pad_rt, (g_replay.pad_buttons & kZR) ? 1.0f : 0.0f);
    if (g_replay.hold_scrub_dir == -1) rew_amt = std::max(rew_amt, 1.0f);
    if (g_replay.hold_scrub_dir == 1) fwd_amt = std::max(fwd_amt, 1.0f);
    const float jog_x = std::abs(g_replay.pad_rx) > 0.14f ? g_replay.pad_rx : 0.0f;

    const double base_fps = (replay_capture_rate() <= 35) ? 30.0 : 60.0;
    if (rew_amt > 0.08f || fwd_amt > 0.08f) {
        const double net = double(fwd_amt) - double(rew_amt);
        const double scrub_fps = base_fps * (0.25 + 2.25 * std::abs(net)) * (net >= 0.0 ? 1.0 : -1.0);
        g_replay.playhead += scrub_fps * dt;
        clamp_replay_playhead_locked(false);
        animating = true;
    } else if (jog_x != 0.0f) {
        const double mag = double(std::abs(jog_x));
        const double jog_fps = base_fps * (0.12 + 1.88 * mag * mag) * (jog_x > 0.0f ? 1.0 : -1.0);
        g_replay.playhead += jog_fps * dt;
        clamp_replay_playhead_locked(false);
        animating = true;
    } else if (g_replay.playing && g_replay.clip_count > 1) {
        const double dir = g_replay.reverse ? -1.0 : 1.0;
        g_replay.playhead += dir * base_fps * speed_mul * dt;
        clamp_replay_playhead_locked(true);
        animating = true;
    }

    // 3. Right Stick Y: smooth exponential camera zoom (1.0x .. 5.0x).
    if (std::abs(g_replay.pad_ry) > 0.14f) {
        const float factor = std::exp(g_replay.pad_ry * 1.45f * float(dt));
        g_replay.zoom *= factor;
        snap_replay_camera_target_locked();
        animating = true;
    }

    // 4. Left Stick X/Y: smooth 2D camera panning (rotated to match current camera rotation!).
    if (std::abs(g_replay.pad_lx) > 0.12f || std::abs(g_replay.pad_ly) > 0.12f) {
        if (g_replay.zoom > 1.001f) {
            const float pan_speed = 0.85f / g_replay.zoom;
            const float sx = g_replay.pad_lx * pan_speed * float(dt);
            const float sy = -g_replay.pad_ly * pan_speed * float(dt);
            const int rot = g_replay.cam_rot & 3;
            const float dx = (rot == 0) ? sx : (rot == 1) ? sy : (rot == 2) ? -sx : -sy;
            const float dy = (rot == 0) ? sy : (rot == 1) ? -sx : (rot == 2) ? -sy : sx;
            g_replay.cam_x += dx;
            g_replay.cam_y += dy;
            snap_replay_camera_target_locked();
            animating = true;
        }
    }

    // 5. Smooth exponential glide toward target_zoom/target_cam (for double-tap, presets, zoom +/-, reset).
    const float dz = g_replay.target_zoom - g_replay.zoom;
    const float dx = g_replay.target_cam_x - g_replay.cam_x;
    const float dy = g_replay.target_cam_y - g_replay.cam_y;
    if (std::abs(dz) > 0.002f || std::abs(dx) > 0.0005f || std::abs(dy) > 0.0005f) {
        const float alpha = 1.0f - std::exp(-16.0f * float(dt));
        g_replay.zoom += dz * alpha;
        g_replay.cam_x += dx * alpha;
        g_replay.cam_y += dy * alpha;
        if (std::abs(g_replay.target_zoom - g_replay.zoom) <= 0.002f &&
            std::abs(g_replay.target_cam_x - g_replay.cam_x) <= 0.0005f &&
            std::abs(g_replay.target_cam_y - g_replay.cam_y) <= 0.0005f) {
            g_replay.zoom = g_replay.target_zoom;
            g_replay.cam_x = g_replay.target_cam_x;
            g_replay.cam_y = g_replay.target_cam_y;
        }
        clamp_replay_camera_locked();
        animating = true;
    }

    return animating;
}

void replay_toggle_play() {
    std::lock_guard lk(g_replay_lock);
    if (!g_replay.active) return;
    g_replay.playing = !g_replay.playing;
    g_paused_redraw.store(true, std::memory_order_release);
}

void replay_set_playing(bool playing) {
    std::lock_guard lk(g_replay_lock);
    if (!g_replay.active) return;
    g_replay.playing = playing;
    g_paused_redraw.store(true, std::memory_order_release);
}

void replay_toggle_reverse() {
    std::lock_guard lk(g_replay_lock);
    if (!g_replay.active) return;
    g_replay.reverse = !g_replay.reverse;
    g_replay.playing = true;
    g_paused_redraw.store(true, std::memory_order_release);
}

void replay_step_frames(int delta) {
    std::lock_guard lk(g_replay_lock);
    if (!g_replay.active || g_replay.clip_count <= 0) return;
    g_replay.playing = false;
    g_replay.playhead = std::floor(g_replay.playhead + 0.5) + double(delta);
    clamp_replay_playhead_locked(false);
    g_paused_redraw.store(true, std::memory_order_release);
}

void replay_scrub_to(int frame_index) {
    std::lock_guard lk(g_replay_lock);
    if (!g_replay.active || g_replay.clip_count <= 0) return;
    g_replay.playhead = double(std::clamp(frame_index, 0, g_replay.clip_count - 1));
    g_paused_redraw.store(true, std::memory_order_release);
}

void replay_set_speed_pct(int pct) {
    std::lock_guard lk(g_replay_lock);
    if (!g_replay.active) return;
    int best = 4;
    int best_d = 9999;
    for (int i = 0; i < int(std::size(kReplaySpeeds)); i++) {
        int d = std::abs(kReplaySpeeds[i] - pct);
        if (d < best_d) best_d = d, best = i;
    }
    g_replay.speed_idx = best;
    g_paused_redraw.store(true, std::memory_order_release);
}

void replay_cycle_speed(int dir) {
    std::lock_guard lk(g_replay_lock);
    if (!g_replay.active) return;
    const int n = int(std::size(kReplaySpeeds));
    g_replay.speed_idx = std::clamp(g_replay.speed_idx + (dir >= 0 ? 1 : -1), 0, n - 1);
    g_paused_redraw.store(true, std::memory_order_release);
}

void replay_toggle_ab_loop() {
    std::lock_guard lk(g_replay_lock);
    if (!g_replay.active || g_replay.clip_count <= 1) return;
    const int cur = std::clamp(int(std::lround(g_replay.playhead)), 0, g_replay.clip_count - 1);
    if (g_replay.loop_a < 0) {
        g_replay.loop_a = cur;
        g_replay.loop_b = -1;
    } else if (g_replay.loop_b < 0) {
        if (cur == g_replay.loop_a) {
            g_replay.loop_a = -1;
            g_replay.loop_b = -1;
        } else {
            int a = std::min(g_replay.loop_a, cur);
            int b = std::max(g_replay.loop_a, cur);
            g_replay.loop_a = a;
            g_replay.loop_b = b;
            g_replay.playhead = double(a);
            g_replay.playing = true;
        }
    } else {
        g_replay.loop_a = -1;
        g_replay.loop_b = -1;
    }
    g_paused_redraw.store(true, std::memory_order_release);
}

void replay_clear_ab_loop() {
    std::lock_guard lk(g_replay_lock);
    g_replay.loop_a = -1;
    g_replay.loop_b = -1;
    g_paused_redraw.store(true, std::memory_order_release);
}

void replay_jump_start() {
    std::lock_guard lk(g_replay_lock);
    if (!g_replay.active) return;
    g_replay.playhead = (g_replay.loop_a >= 0) ? double(g_replay.loop_a) : 0.0;
    g_paused_redraw.store(true, std::memory_order_release);
}

void replay_toggle_trim() {
    std::lock_guard lk(g_replay_lock);
    if (!g_replay.active || g_replay.raw_count <= 0) return;
    if (g_replay.trim_active) {
        g_replay.trim_active = false;
        g_replay.tail_trim = 0;
        g_replay.clip_count = g_replay.raw_count;
    } else {
        const uint64_t seq = g_history_total_seq.load(std::memory_order_acquire);
        if (seq > g_replay.pause_mark_seq) {
            uint64_t diff = seq - g_replay.pause_mark_seq;
            if (diff > 0 && diff < uint64_t(g_replay.raw_count - 15)) {
                g_replay.tail_trim = int(diff);
                g_replay.trim_active = true;
                g_replay.clip_count = std::max(1, g_replay.raw_count - g_replay.tail_trim);
                if (g_replay.loop_b >= g_replay.clip_count) g_replay.loop_b = -1;
                if (g_replay.loop_a >= g_replay.clip_count) g_replay.loop_a = -1;
            }
        }
    }
    clamp_replay_playhead_locked(false);
    g_paused_redraw.store(true, std::memory_order_release);
}

void replay_set_camera(float zoom, float cam_x, float cam_y) {
    std::lock_guard lk(g_replay_lock);
    if (!g_replay.active) return;
    g_replay.zoom = zoom;
    g_replay.cam_x = cam_x;
    g_replay.cam_y = cam_y;
    snap_replay_camera_target_locked();
    g_paused_redraw.store(true, std::memory_order_release);
}

void replay_pan_by(float dx_norm, float dy_norm) {
    std::lock_guard lk(g_replay_lock);
    if (!g_replay.active || g_replay.zoom <= 1.001f) return;
    const int rot = g_replay.cam_rot & 3;
    const float du = (rot == 0) ? dx_norm : (rot == 1) ? dy_norm : (rot == 2) ? -dx_norm : -dy_norm;
    const float dv = (rot == 0) ? dy_norm : (rot == 1) ? -dx_norm : (rot == 2) ? -dy_norm : dx_norm;
    g_replay.cam_x += du / g_replay.zoom;
    g_replay.cam_y += dv / g_replay.zoom;
    snap_replay_camera_target_locked();
    g_paused_redraw.store(true, std::memory_order_release);
}

void replay_zoom_by(float factor, float focus_x, float focus_y) {
    std::lock_guard lk(g_replay_lock);
    if (!g_replay.active || factor <= 0.0f) return;
    const float fx_in = std::clamp(focus_x, 0.0f, 1.0f);
    const float fy_in = std::clamp(focus_y, 0.0f, 1.0f);
    const int rot = g_replay.cam_rot & 3;
    const float fx = (rot == 0) ? fx_in : (rot == 1) ? fy_in : (rot == 2) ? (1.0f - fx_in) : (1.0f - fy_in);
    const float fy = (rot == 0) ? fy_in : (rot == 1) ? (1.0f - fx_in) : (rot == 2) ? (1.0f - fy_in) : fx_in;
    const bool smooth_jump = (factor > 1.18f || factor < 0.85f);
    if (smooth_jump) {
        // Button tap or double-tap zoom: glide smoothly toward the new zoom & focal center!
        const float old_z = g_replay.target_zoom;
        const float new_z = std::clamp(old_z * factor, 1.0f, 5.0f);
        if (std::abs(new_z - old_z) < 0.0005f) return;
        const float world_x = g_replay.target_cam_x + (fx - 0.5f) / old_z;
        const float world_y = g_replay.target_cam_y + (fy - 0.5f) / old_z;
        g_replay.target_zoom = new_z;
        g_replay.target_cam_x = world_x - (fx - 0.5f) / new_z;
        g_replay.target_cam_y = world_y - (fy - 0.5f) / new_z;
        clamp_replay_camera_locked();
    } else {
        // Live 2-finger pinch: immediate 1:1 tracking with zero latency!
        const float old_z = g_replay.zoom;
        const float new_z = std::clamp(old_z * factor, 1.0f, 5.0f);
        if (std::abs(new_z - old_z) < 0.0005f) return;
        const float world_x = g_replay.cam_x + (fx - 0.5f) / old_z;
        const float world_y = g_replay.cam_y + (fy - 0.5f) / old_z;
        g_replay.zoom = new_z;
        g_replay.cam_x = world_x - (fx - 0.5f) / new_z;
        g_replay.cam_y = world_y - (fy - 0.5f) / new_z;
        snap_replay_camera_target_locked();
    }
    g_paused_redraw.store(true, std::memory_order_release);
}

void replay_reset_camera() {
    std::lock_guard lk(g_replay_lock);
    if (!g_replay.active) return;
    g_replay.target_zoom = 1.0f;
    g_replay.target_cam_x = 0.5f;
    g_replay.target_cam_y = 0.5f;
    g_replay.cam_rot = 0;
    g_paused_redraw.store(true, std::memory_order_release);
}

void replay_rotate_camera(int quarter_turns_cw) {
    std::lock_guard lk(g_replay_lock);
    if (!g_replay.active) return;
    g_replay.cam_rot = (g_replay.cam_rot + quarter_turns_cw) & 3;
    g_paused_redraw.store(true, std::memory_order_release);
}

void replay_set_camera_rot(int quarter_turns_cw) {
    std::lock_guard lk(g_replay_lock);
    if (!g_replay.active) return;
    g_replay.cam_rot = quarter_turns_cw & 3;
    g_paused_redraw.store(true, std::memory_order_release);
}

void replay_cycle_zoom_preset() {
    std::lock_guard lk(g_replay_lock);
    if (!g_replay.active) return;
    float next = kReplayZoomPresets[0];
    for (float preset : kReplayZoomPresets) {
        if (preset > g_replay.target_zoom + 0.15f) {
            next = preset;
            break;
        }
    }
    g_replay.target_zoom = next;
    clamp_replay_camera_locked();
    g_paused_redraw.store(true, std::memory_order_release);
}

void replay_toggle_hud() {
    std::lock_guard lk(g_replay_lock);
    if (!g_replay.active) return;
    g_replay.hud_hidden = !g_replay.hud_hidden;
    g_paused_redraw.store(true, std::memory_order_release);
}

void replay_set_hud_hidden(bool hidden) {
    std::lock_guard lk(g_replay_lock);
    if (!g_replay.active) return;
    g_replay.hud_hidden = hidden;
    g_paused_redraw.store(true, std::memory_order_release);
}

void replay_set_hold_scrub(int dir) {
    std::lock_guard lk(g_replay_lock);
    g_replay.hold_scrub_dir = dir;
    if (dir == -2 || dir == 2) {
        const uint64_t now = monotonic_ns();
        g_replay.playing = false;
        g_replay.playhead = std::floor(g_replay.playhead + 0.5) + (dir > 0 ? 1.0 : -1.0);
        clamp_replay_playhead_locked(false);
        g_replay.ui_step_hold_start_ns = now;
        g_replay.ui_step_last_rep_ns = now;
        g_paused_redraw.store(true, std::memory_order_release);
    } else {
        g_replay.ui_step_hold_start_ns = 0;
        g_replay.ui_step_last_rep_ns = 0;
        if (dir != 0) g_paused_redraw.store(true, std::memory_order_release);
    }
}

void replay_update_pad(uint64_t buttons, float lx, float ly, float rx, float ry, float lt, float rt, uint64_t now_ns) {
    std::lock_guard lk(g_replay_lock);
    if (!g_replay.active) return;
    const uint64_t prev = g_replay.pad_buttons;
    const uint64_t rising = buttons & ~prev;
    g_replay.pad_buttons = buttons;
    g_replay.pad_lx = std::clamp(lx, -1.0f, 1.0f);
    g_replay.pad_ly = std::clamp(ly, -1.0f, 1.0f);
    g_replay.pad_rx = std::clamp(rx, -1.0f, 1.0f);
    g_replay.pad_ry = std::clamp(ry, -1.0f, 1.0f);
    g_replay.pad_lt = std::clamp(lt, 0.0f, 1.0f);
    g_replay.pad_rt = std::clamp(rt, 0.0f, 1.0f);

    bool changed = false;
    if (rising & kA) {
        g_replay.playing = !g_replay.playing;
        changed = true;
    }
    if (rising & kB) {
        g_replay.exit_requested = true;
        changed = true;
    }
    if (rising & kY) {
        g_replay.reverse = !g_replay.reverse;
        g_replay.playing = true;
        changed = true;
    }
    if (rising & kX) {
        if (g_replay.clip_count > 1) {
            const int cur = std::clamp(int(std::lround(g_replay.playhead)), 0, g_replay.clip_count - 1);
            if (g_replay.loop_a < 0) {
                g_replay.loop_a = cur;
                g_replay.loop_b = -1;
            } else if (g_replay.loop_b < 0) {
                if (cur == g_replay.loop_a) {
                    g_replay.loop_a = g_replay.loop_b = -1;
                } else {
                    g_replay.loop_b = std::max(g_replay.loop_a, cur);
                    g_replay.loop_a = std::min(g_replay.loop_a, cur);
                    g_replay.playhead = double(g_replay.loop_a);
                    g_replay.playing = true;
                }
            } else {
                g_replay.loop_a = g_replay.loop_b = -1;
            }
            changed = true;
        }
    }
    if (rising & kL) {
        g_replay.playing = false;
        g_replay.playhead = std::floor(g_replay.playhead + 0.5) - 1.0;
        clamp_replay_playhead_locked(false);
        g_replay.l_hold_start_ns = now_ns;
        g_replay.l_last_rep_ns = now_ns;
        changed = true;
    } else if (!(buttons & kL)) {
        g_replay.l_hold_start_ns = 0;
    }
    if (rising & kR) {
        g_replay.playing = false;
        g_replay.playhead = std::floor(g_replay.playhead + 0.5) + 1.0;
        clamp_replay_playhead_locked(false);
        g_replay.r_hold_start_ns = now_ns;
        g_replay.r_last_rep_ns = now_ns;
        changed = true;
    } else if (!(buttons & kR)) {
        g_replay.r_hold_start_ns = 0;
    }
    if (rising & kUp) {
        g_replay.speed_idx = std::min(int(std::size(kReplaySpeeds)) - 1, g_replay.speed_idx + 1);
        changed = true;
    }
    if (rising & kDown) {
        g_replay.speed_idx = std::max(0, g_replay.speed_idx - 1);
        changed = true;
    }
    if (rising & kLeft) {
        g_replay.playhead -= 30.0;
        clamp_replay_playhead_locked(false);
        changed = true;
    }
    if (rising & kRight) {
        g_replay.playhead += 30.0;
        clamp_replay_playhead_locked(false);
        changed = true;
    }
    if (rising & kStickL) {
        g_replay.target_zoom = 1.0f;
        g_replay.target_cam_x = 0.5f;
        g_replay.target_cam_y = 0.5f;
        g_replay.cam_rot = 0;
        changed = true;
    }
    if (rising & kStickR) {
        float next = kReplayZoomPresets[0];
        for (float preset : kReplayZoomPresets) {
            if (preset > g_replay.target_zoom + 0.15f) {
                next = preset;
                break;
            }
        }
        g_replay.target_zoom = next;
        clamp_replay_camera_locked();
        changed = true;
    }
    if (rising & kMinus) {
        g_replay.hud_hidden = !g_replay.hud_hidden;
        changed = true;
    }
    if (rising & kPlus) {
        g_replay.playhead = (g_replay.loop_a >= 0) ? double(g_replay.loop_a) : 0.0;
        changed = true;
    }
    if (changed) g_paused_redraw.store(true, std::memory_order_release);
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
