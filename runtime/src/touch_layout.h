// Drawn touch controls: the per-game button layout, fighting-game macros, slow-motion, frame stepping & live settings.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "platform.h"

namespace nx::plat {

// Labels drawn on the buttons: 5x7 glyphs in kOverlayFont (runtime/src/nvn/nvn_present.cpp).
enum Glyph : uint32_t {
    kGlyphNone = 0,
    kGlyphA, kGlyphB, kGlyphX, kGlyphY, kGlyphL, kGlyphR, kGlyphZ, kGlyphPlus, kGlyphMinus,
    kGlyphUp, kGlyphDown, kGlyphLeft, kGlyphRight, kGlyph3,
    kGlyphDigit0,  // 15..24: digits 0..9
    kGlyphC = 25, kGlyphD, kGlyphE, kGlyphF, kGlyphG, kGlyphH, kGlyphI, kGlyphJ, kGlyphK,
    kGlyphM, kGlyphN, kGlyphO, kGlyphP, kGlyphQ, kGlyphS, kGlyphT, kGlyphU, kGlyphV, kGlyphW,
    kGlyphCount
};
constexpr uint32_t kGlyphShift = 6;
constexpr uint32_t kGlyphMask = (1u << kGlyphShift) - 1u;
constexpr uint32_t touch_label(Glyph first, Glyph second = kGlyphNone) {
    return (uint32_t(first) & kGlyphMask) | ((uint32_t(second) & kGlyphMask) << kGlyphShift);
}
Glyph glyph_for_char(char ch);
uint32_t touch_label_str(const char* s);

enum class TouchKind : uint8_t {
    kButton = 0,       // standard button or multi-button combo macro
    kDpad = 1,         // D-pad directional button (part of unified 8-way sliding D-pad)
    kMotion = 2,       // frame-stepped fighting-game command input macro
    kSlowMo = 3,       // slow-motion toggle / hold / cycle button
    kFramePause = 4,     // pause / resume frame button
    kFrameStep = 5,      // frame-by-frame forward (+1) button
    kFrameRewind = 6,    // visual frame history rewind (-1) button
    kInstantReplay = 7,  // launch Instant Replay Studio button
};

struct TouchButton {
    float x, y, r;  // centre across the landscape screen (0..1), radius as a fraction of its height
    uint64_t button;
    uint32_t label = 0;  // touch_label()
    TouchKind kind = TouchKind::kButton;
    int8_t macro_index = -1;
};

// Frame-stepped fighting-game motion macro (e.g. 236+X+A, 214+Y, 623, 66).
struct MotionStep {
    uint64_t dpad = 0;     // kUp/kDown/kLeft/kRight combination (0 = neutral)
    uint64_t buttons = 0;  // action buttons pressed on this step
    uint8_t frames = 2;    // number of presented game frames (nx::g_frame) to hold
};

struct MotionMacro {
    std::vector<MotionStep> steps;
    uint64_t hold_after = 0;  // directional bits kept held while finger remains on button (e.g. kRight for 66 dash)
};

// Virtual extra bits for physical controller buttons (Guide/Mode, B13..B16) in gamepad hotkey bindings.
constexpr uint64_t kPadMode = 1ull << 32;
constexpr uint64_t kPadB13 = 1ull << 33;
constexpr uint64_t kPadB14 = 1ull << 34;
constexpr uint64_t kPadB15 = 1ull << 35;
constexpr uint64_t kPadB16 = 1ull << 36;
constexpr uint64_t kPadVirtualMask = kPadMode | kPadB13 | kPadB14 | kPadB15 | kPadB16;

enum class GamepadAction : uint8_t {
    kNone = 0,
    kMenu = 1,
    kSlowMo = 2,
    kFramePause = 3,
    kFrameStep = 4,
    kFrameRewind = 5,
    kMacro1 = 6,
    kMacro2 = 7,
    kMacro3 = 8,
    kMacro4 = 9,
    kMacro5 = 10,
    kMacro6 = 11,
    kInstantReplay = 12,
};

struct GamepadBind {
    uint64_t mask = 0;       // physical button(s) bitmask (Switch k* bits or kPadVirtualMask)
    int32_t extra_key = 0;   // optional raw Android keycode (KEY_<num>) for extra paddles/buttons
    GamepadAction action = GamepadAction::kNone;
};

struct MacroSlot {
    bool active = false;
    bool is_motion = false;
    uint64_t button_mask = 0;
    int8_t motion_index = -1;
};

// Immutable snapshot of touch/input configuration so live reloads during gameplay are completely thread-safe.
struct TouchSnapshot {
    bool enabled = true;
    bool hidden = false;
    bool mirrored = false;
    float opacity_scale = 1.0f;
    float stick_x = 0.15f, stick_y = 0.76f, stick_r = 0.12f;
    bool stick_visible = true;
    float rstick_x = 0.635f, rstick_y = 0.76f, rstick_r = 0.095f;
    bool rstick_visible = false;
    int stick_mode = 2;
    int rstick_mode = 1;  // 0 = Fixed, 1 = Floating (anti-drift), 2 = Classic floating analog
    bool stick_dpad = false;
    float diag_sin = 0.3827f;
    int slowmo_mode = 0;
    int slowmo_speed = 50;
    bool frame_ctrl = false;
    int frame_step = 1;
    int rewind_frames = 0;
    int rewind_quality = 1;  // 0 = 360p, 1 = 540p, 2 = 720p, 3 = Full HD (Option C Async RAM JPEG)
    int replay_rate_hz = 30;  // 30 = Smart 30fps (low CPU), 60 = Every frame
    bool replay_telemetry = true;
    bool replay_pause_prompt = true;  // show floating Instant Replay prompt when + (Start) is pressed
    std::vector<TouchButton> buttons;
    std::vector<MotionMacro> motions;
    MacroSlot macro_slots[6]{};
    std::vector<GamepadBind> gamepad_binds;
    bool pad_mode_bound = false;

    bool has_extra_key(int32_t kc) const {
        if (kc <= 0) return false;
        for (const auto& b : gamepad_binds) {
            if (b.extra_key == kc) return true;
        }
        return false;
    }
};

// Re-reads NX_TOUCH_*, NX_SLOWMO_*, NX_FRAME_CTRL, and live display/gamepad settings from environment.
void touch_reload(bool reset_speed = true);
std::shared_ptr<const TouchSnapshot> touch_snapshot();

// The game's layout (count 0: the game handles touch its own way).
const TouchButton* touch_buttons(size_t& count);
const MotionMacro* touch_motion_macro(int index);

// Launcher settings (config.txt NX_TOUCH_*): drawn and accepted at all, hidden, mirrored, brightness scale.
bool touch_enabled();
bool touch_hidden();
bool touch_mirrored();
float touch_opacity_scale();

// Fighting-game touch input settings.
bool touch_stick_visible();
// 0 = Fixed 8-way fighting gate, 1 = Floating 8-way with anti-drift clamping, 2 = Classic analog stick.
int touch_stick_mode();
bool touch_stick_outputs_dpad();
// Sine of half-cardinal angle for 8-way resolution: 0.309 (Easy Diagonals 54°), 0.383 (Balanced 45°), 0.454 (Strict 36°).
float touch_diag_sin();
// Unified D-pad bounding disc (cx, cy in 0..1 screen uv; outer_r as a fraction of screen height); false if no D-pad visible.
bool touch_dpad_bounds(float aspect, float& cx, float& cy, float& outer_r);
bool touch_dpad_bounds(const TouchSnapshot& s, float aspect, float& cx, float& cy, float& outer_r);

// The button under (x, y) (0..1 across the screen; aspect = width / height), or 0 / -1.
uint64_t touch_hit(float x, float y, float aspect);
int touch_hit_index(float x, float y, float aspect);
int touch_hit_index(const TouchSnapshot& s, float x, float y, float aspect);

// The other half of the screen (not the stick's), where no button is, drags the right stick (P5R: the camera).
bool touch_right_stick();
constexpr float kStickRing = 0.12f;  // the stick ring's radius at rest, a fraction of the screen height
// Where the stick's ring is drawn at rest (x, y across the screen, r a fraction of its height). The left stick takes
// the touches of that half of the screen that miss the buttons.
void touch_stick_rest(float& x, float& y, float& r);
bool touch_stick_side(float x);  // x (0..1 across the screen) is on the stick's half
bool touch_stick_side(const TouchSnapshot& s, float x);
// What the left stick pushed nearly all the way also holds (Wonder: Y, dash), or 0.
uint64_t touch_stick_full_button();

// Slow-motion controls: 0 = Off, 1 = Toggle, 2 = Hold, 3 = Cycle (100 -> 75 -> 50 -> 25 -> 10 -> 100).
int slowmo_mode();
int slowmo_target_speed();  // desired speed percent (5..100, default 50)
int game_speed_pct();       // active game speed percent (5..100, 100 = normal 60 fps)
void set_game_speed_pct(int pct);
uint64_t game_speed_gen();  // incremented on every speed change so sleeping pacers wake immediately

// Frame pause, frame-by-frame forward, and visual frame-history rewind controls.
bool frame_controls_enabled();
int frame_step_count();      // frames stepped per F+ / F- press (NX_FRAME_STEP, 1..120, default 1)
int rewind_buffer_frames();  // 0 = off, else ring capacity (e.g. 90, 180, 300, 600, 900, 1200)
int rewind_buffer_quality(); // 0 = 360p, 1 = 540p, 2 = 720p, 3 = Full HD
int replay_capture_rate();   // 30 = Smart 30fps, 60 = Every frame
bool replay_telemetry_enabled();
bool rewind_buffer_enabled();
bool replay_pause_prompt_enabled();
bool frame_paused();       // true while user-paused OR in-game menu/editor OR Instant Replay is open
bool user_frame_paused();
void set_user_frame_paused(bool paused);
bool menu_paused();
void set_menu_paused(bool paused);
void request_frame_step();
void request_frame_step_exact(int frames);
void request_frame_rewind();
void begin_frame_hold(uint64_t now_ns);
void end_frame_hold();
bool poll_frame_hold_resume(uint64_t now_ns);
int frame_rewind_offset();
int frame_history_count();
void set_frame_history_count(int n);
void set_frame_history_info(int count, uint64_t total_seq, uint32_t w, uint32_t h, bool yuv);
void reset_frame_rewind();

// ---- Instant Replay Studio (full-resolution YUV420 playback, slow-mo, rewind/forward, A-B loop, 2D camera zoom & pan) ----
struct InstantReplayStatus {
    bool active = false;
    bool playing = false;
    bool reverse = false;
    bool hud_hidden = false;
    bool exit_requested = false;
    int frame_index = 0;      // 0 (oldest) .. clip_count - 1 (newest)
    int clip_count = 0;       // total frames in current replay clip
    int loop_a = -1;          // -1 = unset
    int loop_b = -1;          // -1 = unset
    int speed_pct = 100;      // 10, 25, 50, 75, 100, 150, 200
    float zoom = 1.0f;        // 1.0 .. 5.0
    float cam_x = 0.5f;       // normalized [0..1] viewport center X
    float cam_y = 0.5f;       // normalized [0..1] viewport center Y
    int cam_rot = 0;          // 0=0°, 1=90° CW, 2=180°, 3=270° CW
    uint32_t width = 0;       // captured history width (e.g. 1920 or 1280)
    uint32_t height = 0;      // captured history height (e.g. 1080 or 720)
    bool yuv = false;
    bool trim_active = false; // true when post-pause frames were auto-trimmed
};

bool instant_replay_active();
bool enter_instant_replay(bool from_pause_prompt = false);
void exit_instant_replay();
bool tick_instant_replay(uint64_t now_ns);  // called from pause redraw loop; returns true if animating
int instant_replay_history_offset();        // >= 0 offset from newest captured frame
void instant_replay_camera(float& zoom, float& cam_x, float& cam_y, int* cam_rot_out = nullptr);
InstantReplayStatus instant_replay_status();
bool consume_instant_replay_exit_request();
void note_game_pause_button_pressed(uint64_t now_ns);
bool replay_pause_bookmark_recent(uint64_t now_ns);

// Direct Instant Replay controls (callable from UI buttons, touch gestures, and physical Switch controllers).
void replay_toggle_play();
void replay_set_playing(bool playing);
void replay_toggle_reverse();
void replay_step_frames(int delta);
void replay_scrub_to(int frame_index);
void replay_set_speed_pct(int pct);
void replay_cycle_speed(int dir);  // +1 faster, -1 slower
void replay_toggle_ab_loop();
void replay_clear_ab_loop();
void replay_jump_start();
void replay_toggle_trim();
void replay_set_camera(float zoom, float cam_x, float cam_y);
void replay_pan_by(float dx_norm, float dy_norm);
void replay_zoom_by(float factor, float focus_x = 0.5f, float focus_y = 0.5f);
void replay_reset_camera();
void replay_cycle_zoom_preset();
void replay_rotate_camera(int quarter_turns_cw);
void replay_set_camera_rot(int quarter_turns_cw);
void replay_toggle_hud();
void replay_set_hud_hidden(bool hidden);
void replay_set_hold_scrub(int dir);  // -1 hold rewind, +1 hold fast-forward, -2 hold -1f step, +2 hold +1f step, 0 release
// Feed full Nintendo Switch controller state while Instant Replay is active (physical pad or virtual).
// lx, ly, rx, ry in [-1..+1] (ly/ry positive = UP); lt, rt in [0..1].
void replay_update_pad(uint64_t buttons, float lx, float ly, float rx, float ry, float lt, float rt, uint64_t now_ns);
uint32_t consume_frame_step();
uint32_t consume_vsync_step();
uint32_t consume_audio_render_step();
uint32_t consume_audio_out_frames(uint32_t max_frames);
// Freeze Switch 19.2 MHz system ticks during frame pause (and nudge +16.67 ms per stepped frame) so videos & timers never skip.
uint64_t adjust_guest_ticks(uint64_t raw_ticks, int64_t* effective_pause_out = nullptr);
uint64_t frame_ctrl_gen();
void request_paused_redraw();
bool consume_paused_redraw();

// Hide Vulkan-drawn touch controls while the live Java ControlsEditor overlay is displayed on top of the game.
bool touch_overlay_suppressed();
void set_touch_overlay_suppressed(bool suppressed);

// Live-reloadable display / frameskip / gamepad settings (read by nvn_present, nvn_queue, platform_android_input).
int present_stretch_mode();   // NX_STRETCH (0/1/2)
bool show_fps_enabled();      // NX_SHOW_FPS (0/1)
int frameskip_live_mode();    // NX_FRAMESKIP (0/1/2)
bool gamepad_swap_live();     // NX_GAMEPAD_LAYOUT (0/1)
void refresh_live_settings();

}  // namespace nx::plat
