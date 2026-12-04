#include <cstdlib>
// Android host (NativeActivity): memory (mmap at fixed addresses), pthreads, the app's window (ANativeWindow),
// game controllers + touch, AAudio, the Vulkan loader and android surface, a signal crash handler and
// android_main. Game data lives in the app's external files dir (see docs/ANDROID.md):
//   <files>/analysis/{main,sdk}.bin   module images (tools/nso2bin.py)
//   <files>/extract/romfs/...         the RomFS
//   <files>/user/...                  saves
//   <files>/config.txt                optional: resolution=WxH
#include <aaudio/AAudio.h>
#include <android/log.h>
#include <android/native_window.h>
#include <android/window.h>
#include <android_native_app_glue.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <jni.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

#define VK_NO_PROTOTYPES
#define VK_USE_PLATFORM_ANDROID_KHR
#include <vulkan/vulkan.h>

#include <nx/game.h>
#include <nx/runtime.h>

#include "kernel.h"
#include "platform.h"
#include "platform_android.h"
#include "touch_layout.h"

// Android input: game controllers and touch (split from platform_android.cpp).
namespace nx::plat {

// ---- input: game controllers + touch --------------------------------------------------------------------------
// Touch: left half = virtual stick (relative to where the finger went down); right half = four buttons in a
// diamond around the thumb (Y attack up-left, X special up-right, B dash down-left, A interact down-right), top
// corners L / R, top centre +. Games with a drawn layout (touch_layout.cpp) use its buttons instead, and may make the
// rest of the right half a second stick (P5R: the camera).

namespace {
std::mutex g_in;
PadState g_pads[2];        // physical controller slots (P1, P2) keyed by Android InputDevice id
PadState g_kbd_buttons;    // non-gamepad keyboard / system buttons (routed to P1)
int32_t g_pad_dev[2] = {-1, -1};
uint64_t g_pad_key_btns[2] = {0, 0};   // digital KeyEvent bits for P1/P2
uint64_t g_pad_axis_btns[2] = {0, 0};  // analog MotionEvent bits (hat + triggers) for P1/P2
uint64_t g_pad0_key_raw = 0;           // raw physical P1 digital bits including kPadVirtualMask
uint64_t g_pad0_raw = 0;               // raw physical P1 buttons (digital | analog) including kPadVirtualMask
int32_t g_pad_extra_keys[8] = {};      // currently held bound raw Android keycodes (KEY_<num>)
size_t g_pad_extra_count = 0;
uint32_t g_pad_bind_active = 0;        // bitmask of active TouchSnapshot::gamepad_binds entries
uint64_t g_pad_suppressed = 0;         // P1 bits consumed by active hotkey/macro bindings
uint64_t g_pad_macro_btns = 0;         // held BTN macro outputs triggered by physical gamepad bindings
// Dedicated isolated Switch controller state while Instant Replay Studio is active (never leaks to BBTAG).
uint64_t g_replay_pad_keys = 0;
uint64_t g_replay_pad_axes = 0;
float g_replay_lx = 0.0f, g_replay_ly = 0.0f, g_replay_rx = 0.0f, g_replay_ry = 0.0f;
float g_replay_lt = 0.0f, g_replay_rt = 0.0f;
JavaVM* g_vm = nullptr;
jclass g_input_dev_cls = nullptr;
jmethodID g_get_dev_mid = nullptr;

void init_jni(android_app* app) {
    if (g_get_dev_mid || !app || !app->activity || !app->activity->vm) return;
    g_vm = app->activity->vm;
    JNIEnv* env = nullptr;
    bool attached = false;
    jint st = g_vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
    if (st == JNI_EDETACHED) {
        if (g_vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) return;
        attached = true;
    } else if (st != JNI_OK || !env) {
        return;
    }
    jclass cls = env->FindClass("android/view/InputDevice");
    if (cls) {
        g_input_dev_cls = static_cast<jclass>(env->NewGlobalRef(cls));
        g_get_dev_mid = env->GetStaticMethodID(g_input_dev_cls, "getDevice", "(I)Landroid/view/InputDevice;");
        env->DeleteLocalRef(cls);
    }
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (attached) g_vm->DetachCurrentThread();
}

bool device_connected(int32_t dev_id) {
    if (dev_id < 0 || !g_vm || !g_input_dev_cls || !g_get_dev_mid) return dev_id >= 0;
    JNIEnv* env = nullptr;
    bool attached = false;
    jint st = g_vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
    if (st == JNI_EDETACHED) {
        if (g_vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) return true;
        attached = true;
    } else if (st != JNI_OK || !env) {
        return true;
    }
    jobject dev = env->CallStaticObjectMethod(g_input_dev_cls, g_get_dev_mid, static_cast<jint>(dev_id));
    bool ok = dev != nullptr;
    if (dev) env->DeleteLocalRef(dev);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        ok = true;
    }
    if (attached) g_vm->DetachCurrentThread();
    return ok;
}

int slot_for_device(int32_t dev, bool can_claim) {
    if (dev == g_pad_dev[0]) return 0;
    if (dev == g_pad_dev[1]) return 1;
    if (!can_claim || dev < 0) return -1;
    if (g_pad_dev[0] < 0 || !device_connected(g_pad_dev[0])) {
        g_pad_dev[0] = dev;
        g_pads[0] = PadState{};
        g_pad_key_btns[0] = 0;
        g_pad_axis_btns[0] = 0;
        g_pad0_key_raw = 0;
        g_pad0_raw = 0;
        log("hid: android pad 1 claimed device %d", dev);
        return 0;
    }
    if (g_pad_dev[1] < 0 || !device_connected(g_pad_dev[1])) {
        g_pad_dev[1] = dev;
        g_pads[1] = PadState{};
        g_pad_key_btns[1] = 0;
        g_pad_axis_btns[1] = 0;
        log("hid: android pad 2 claimed device %d (pad 1 is %d)", dev, g_pad_dev[0]);
        return 1;
    }
    return -1;
}
enum class TouchRole : uint8_t {
    kNone,
    kLeftStick,
    kRightStick,
    kDpad,
    kButton,
    kMotion,
    kSlowMo,
    kFramePause,
    kFrameStep,
    kFrameRewind,
    kInstantReplay
};
struct Touch {
    int32_t id;
    float x0, y0, x, y;
    TouchRole role;
    uint64_t button;
    int button_idx;
    uint64_t down_ns;
    uint64_t down_frame;
    bool edge_candidate = false;
    float edge_x0 = 0, edge_y0 = 0;
};
std::vector<Touch> g_touches;
// A quick tap still reaches the game: a button let go sooner than kMinHoldNs (or fewer than 2 presented frames in
// slow-motion) stays held until then, unless tapped again (so fast button mashing always registers distinct presses).
struct Latch {
    uint64_t button, until_ns, until_frame, max_ns;
};
std::vector<Latch> g_latched;
constexpr uint64_t kMinHoldNs = 25'000'000;
constexpr uint64_t kMaxSlowLatchNs = 400'000'000;

struct ActiveMotion {
    int macro_index = -1;
    size_t step = 0;
    uint64_t step_start_frame = 0;
    int32_t pointer_id = -1;
    bool finger_held = false;
};
ActiveMotion g_active_motion;

uint64_t dir8_from_vec(float dx, float dy, float deadzone, float diag_sin) {
    float dist = std::hypot(dx, dy);
    if (dist < deadzone) return 0;
    uint64_t dir = 0;
    if (dx > diag_sin * dist) dir |= kRight;
    else if (dx < -diag_sin * dist) dir |= kLeft;
    if (dy > diag_sin * dist) dir |= kDown;
    else if (dy < -diag_sin * dist) dir |= kUp;
    return dir;
}

int next_cycle_speed(int cur, int target) {
    std::vector<int> stops = {100, 75, 50, 25, 10};
    if (std::find(stops.begin(), stops.end(), target) == stops.end() && target >= 5 && target < 100) {
        stops.push_back(target);
        std::sort(stops.begin(), stops.end(), std::greater<int>());
    }
    for (size_t i = 0; i < stops.size(); i++) {
        if (stops[i] == cur) return stops[(i + 1) % stops.size()];
    }
    return stops.size() > 1 ? stops[1] : target;
}

void trigger_slowmo_down(const TouchSnapshot& snap) {
    int mode = snap.slowmo_mode;
    if (mode == 1) {
        set_game_speed_pct(game_speed_pct() < 100 ? 100 : snap.slowmo_speed);
    } else if (mode == 2) {
        set_game_speed_pct(snap.slowmo_speed);
    } else if (mode == 3) {
        set_game_speed_pct(next_cycle_speed(game_speed_pct(), snap.slowmo_speed));
    }
}

bool extra_key_held(int32_t kc) {
    for (size_t i = 0; i < g_pad_extra_count; i++) {
        if (g_pad_extra_keys[i] == kc) return true;
    }
    return false;
}

void set_extra_key(int32_t kc, bool down) {
    if (down) {
        if (!extra_key_held(kc) && g_pad_extra_count < std::size(g_pad_extra_keys)) {
            g_pad_extra_keys[g_pad_extra_count++] = kc;
        }
    } else {
        for (size_t i = 0; i < g_pad_extra_count; i++) {
            if (g_pad_extra_keys[i] == kc) {
                g_pad_extra_keys[i] = g_pad_extra_keys[--g_pad_extra_count];
                break;
            }
        }
    }
}

void update_gamepad_binds(const TouchSnapshot& snap, uint64_t cur_frame) {
    if (snap.gamepad_binds.empty()) {
        g_pad_bind_active = 0;
        g_pad_suppressed = 0;
        g_pad_macro_btns = 0;
        return;
    }
    uint32_t next_active = 0;
    uint64_t consumed = 0;
    int32_t consumed_extra[8] = {};
    size_t consumed_extra_n = 0;
    uint64_t macro_btns = 0;
    bool open_menu = false;
    bool open_replay = false;
    auto extra_is_consumed = [&](int32_t kc) {
        for (size_t k = 0; k < consumed_extra_n; k++) {
            if (consumed_extra[k] == kc) return true;
        }
        return false;
    };
    const size_t n = std::min<size_t>(snap.gamepad_binds.size(), 32);
    for (size_t i = 0; i < n; i++) {
        const GamepadBind& b = snap.gamepad_binds[i];
        const bool has_cond = b.mask != 0 || b.extra_key > 0;
        const bool mask_ok = (b.mask == 0) || ((g_pad0_raw & b.mask) == b.mask && (consumed & b.mask) == 0);
        const bool extra_ok = (b.extra_key <= 0) || (extra_key_held(b.extra_key) && !extra_is_consumed(b.extra_key));
        const bool now_on = has_cond && mask_ok && extra_ok;
        const bool was_on = (g_pad_bind_active & (1u << i)) != 0;
        if (now_on) {
            next_active |= (1u << i);
            consumed |= b.mask;
            if (b.extra_key > 0 && consumed_extra_n < std::size(consumed_extra)) {
                consumed_extra[consumed_extra_n++] = b.extra_key;
            }
        }
        if (now_on && !was_on) {
            switch (b.action) {
                case GamepadAction::kMenu:
                    open_menu = true;
                    break;
                case GamepadAction::kSlowMo:
                    if (snap.slowmo_mode == 0) {
                        set_game_speed_pct(game_speed_pct() < 100 ? 100 : snap.slowmo_speed);
                    } else {
                        trigger_slowmo_down(snap);
                    }
                    break;
                case GamepadAction::kFramePause:
                    set_user_frame_paused(!user_frame_paused());
                    break;
                case GamepadAction::kFrameStep:
                    request_frame_step();
                    begin_frame_hold(monotonic_ns());
                    break;
                case GamepadAction::kFrameRewind:
                    request_frame_rewind();
                    begin_frame_hold(monotonic_ns());
                    break;
                case GamepadAction::kInstantReplay:
                    open_replay = true;
                    break;
                case GamepadAction::kMacro1:
                case GamepadAction::kMacro2:
                case GamepadAction::kMacro3:
                case GamepadAction::kMacro4:
                case GamepadAction::kMacro5:
                case GamepadAction::kMacro6: {
                    int m = int(b.action) - int(GamepadAction::kMacro1);
                    const MacroSlot& ms = snap.macro_slots[m];
                    if (ms.active && ms.is_motion && ms.motion_index >= 0) {
                        g_active_motion = {ms.motion_index, 0, cur_frame, -100 - m, true};
                    }
                    break;
                }
                default:
                    break;
            }
        } else if (!now_on && was_on) {
            if (b.action == GamepadAction::kSlowMo && snap.slowmo_mode == 2) {
                set_game_speed_pct(100);
            } else if (b.action == GamepadAction::kFrameStep || b.action == GamepadAction::kFrameRewind) {
                end_frame_hold();
            } else if (b.action >= GamepadAction::kMacro1 && b.action <= GamepadAction::kMacro6) {
                int m = int(b.action) - int(GamepadAction::kMacro1);
                if (g_active_motion.pointer_id == -100 - m) g_active_motion.finger_held = false;
            }
        }
        if (now_on && b.action >= GamepadAction::kMacro1 && b.action <= GamepadAction::kMacro6) {
            int m = int(b.action) - int(GamepadAction::kMacro1);
            const MacroSlot& ms = snap.macro_slots[m];
            if (ms.active && !ms.is_motion) macro_btns |= ms.button_mask;
        }
    }
    g_pad_bind_active = next_active;
    g_pad_suppressed = consumed;
    g_pad_macro_btns = macro_btns;
    if (open_menu || open_replay) {
        g_pad_key_btns[0] = 0;
        g_pad_axis_btns[0] = 0;
        g_pads[0].buttons = 0;
        g_pad0_key_raw = 0;
        g_pad0_raw = 0;
        g_pad_extra_count = 0;
        g_pad_bind_active = 0;
        g_pad_suppressed = 0;
        g_pad_macro_btns = 0;
        if (open_replay) notify_open_replay();
        else notify_open_menu();
    }
}

void release_touch(const Touch& t, uint64_t now, uint64_t frame) {
    if (t.role == TouchRole::kMotion && g_active_motion.pointer_id == t.id) {
        g_active_motion.finger_held = false;
    }
    if (t.role == TouchRole::kButton && t.button) {
        uint64_t until_ns = t.down_ns + kMinHoldNs;
        uint64_t until_frame = t.down_frame + 2;
        if (now < until_ns || frame < until_frame) {
            g_latched.push_back({t.button, until_ns, until_frame, now + kMaxSlowLatchNs});
        }
    }
}
float g_w = 1, g_h = 1;
bool g_gamepad = false;  // the last input came from a controller: the drawn touch controls hide
uint64_t g_last_touch_ns = 0;  // the drawn controls dim after kTouchIdleNs without a touch
constexpr uint64_t kTouchIdleNs = 8'000'000'000;

bool gamepad_swap_abxy() { return gamepad_swap_live(); }

float stick_sens() {
    static const float s = [] {
        const char* e = std::getenv("NX_STICK_SENSITIVITY");
        int v = e ? std::atoi(e) : 100;
        if (v < 25) v = 25;
        if (v > 300) v = 300;
        return float(v) / 100.0f;
    }();
    return s;
}

float camera_sens() {
    static const float s = [] {
        const char* e = std::getenv("NX_CAMERA_SENSITIVITY");
        int v = e ? std::atoi(e) : 100;
        if (v < 25) v = 25;
        if (v > 300) v = 300;
        return float(v) / 100.0f;
    }();
    return s;
}

uint64_t key_to_button(int32_t k, bool pad_mode_bound) {
    if (gamepad_swap_abxy()) {
        switch (k) {
            case AKEYCODE_BUTTON_A:
            case AKEYCODE_BUTTON_3: return kA;  // bottom face button (Cross / A)
            case AKEYCODE_BUTTON_B:
            case AKEYCODE_BUTTON_2: return kB;  // right face button (Circle / B)
            case AKEYCODE_BUTTON_X:
            case AKEYCODE_BUTTON_4: return kX;  // left face button (Square / X)
            case AKEYCODE_BUTTON_Y:
            case AKEYCODE_BUTTON_1: return kY;  // top face button (Triangle / Y)
            default: break;
        }
    } else {
        switch (k) {
            case AKEYCODE_BUTTON_A:
            case AKEYCODE_BUTTON_3: return kB;  // bottom face button = Nintendo B
            case AKEYCODE_BUTTON_B:
            case AKEYCODE_BUTTON_2: return kA;  // right face button = Nintendo A
            case AKEYCODE_BUTTON_X:
            case AKEYCODE_BUTTON_4: return kY;  // left face button = Nintendo Y
            case AKEYCODE_BUTTON_Y:
            case AKEYCODE_BUTTON_1: return kX;  // top face button = Nintendo X
            default: break;
        }
    }
    switch (k) {
        case AKEYCODE_BUTTON_L1:
        case AKEYCODE_BUTTON_7: return kL;
        case AKEYCODE_BUTTON_R1:
        case AKEYCODE_BUTTON_8: return kR;
        case AKEYCODE_BUTTON_L2:
        case AKEYCODE_BUTTON_5:
        case AKEYCODE_BUTTON_C: return kZL;
        case AKEYCODE_BUTTON_R2:
        case AKEYCODE_BUTTON_6:
        case AKEYCODE_BUTTON_Z: return kZR;
        case AKEYCODE_BUTTON_START:
        case AKEYCODE_BUTTON_10: return kPlus;
        case AKEYCODE_BUTTON_MODE: return pad_mode_bound ? kPadMode : kPlus;
        case AKEYCODE_BUTTON_SELECT:
        case AKEYCODE_BUTTON_9: return kMinus;
        case AKEYCODE_BUTTON_THUMBL:
        case AKEYCODE_BUTTON_11: return kStickL;
        case AKEYCODE_BUTTON_THUMBR:
        case AKEYCODE_BUTTON_12: return kStickR;
        case AKEYCODE_BUTTON_13: return kPadB13;
        case AKEYCODE_BUTTON_14: return kPadB14;
        case AKEYCODE_BUTTON_15: return kPadB15;
        case AKEYCODE_BUTTON_16: return kPadB16;
        case AKEYCODE_DPAD_LEFT: return kLeft;
        case AKEYCODE_DPAD_UP: return kUp;
        case AKEYCODE_DPAD_RIGHT: return kRight;
        case AKEYCODE_DPAD_DOWN: return kDown;
        case AKEYCODE_BACK: return kMinus;
        // A keyboard: Enter / Space confirm (A), Escape goes back (B). (Some tablets keep BUTTON_B for their stylus.)
        case AKEYCODE_ENTER: case AKEYCODE_NUMPAD_ENTER: case AKEYCODE_SPACE: case AKEYCODE_DPAD_CENTER: return kA;
        case AKEYCODE_ESCAPE: return kB;
        default: return 0;
    }
}

uint64_t touch_button(float x, float y) {
    float nx_ = x / g_w, ny = y / g_h;
    if (ny < 0.2f) return nx_ < 0.6f ? (nx_ < 0.45f ? kL : kPlus) : (nx_ > 0.85f ? kR : kZR);
    bool up = ny < 0.6f, right = nx_ > 0.8f;
    if (up) return right ? kX : kY;
    return right ? kA : kB;
}

}  // namespace

int32_t on_input(android_app* app, AInputEvent* e) {
    std::lock_guard lk(g_in);
    init_jni(app);
    int32_t type = AInputEvent_getType(e);
    int32_t src = AInputEvent_getSource(e);
    int32_t dev = AInputEvent_getDeviceId(e);
    if (type == AINPUT_EVENT_TYPE_KEY) {
        auto snap = touch_snapshot();
        const int32_t kc = AKeyEvent_getKeyCode(e);
        const int32_t action = AKeyEvent_getAction(e);
        if (instant_replay_active()) {
            uint64_t rb = key_to_button(kc, false);
            if (!rb) return 0;
            if (action == AKEY_EVENT_ACTION_DOWN) g_replay_pad_keys |= (rb & ~kPadVirtualMask);
            else if (action == AKEY_EVENT_ACTION_UP) g_replay_pad_keys &= ~(rb & ~kPadVirtualMask);
            replay_update_pad(g_replay_pad_keys | g_replay_pad_axes, g_replay_lx, g_replay_ly, g_replay_rx, g_replay_ry,
                              g_replay_lt, g_replay_rt, monotonic_ns());
            return 1;
        }
        uint64_t b = key_to_button(kc, snap->pad_mode_bound);
        const bool is_extra = snap->has_extra_key(kc);
        if (!b && !is_extra) return 0;
        if (is_extra) {
            if (action == AKEY_EVENT_ACTION_DOWN) set_extra_key(kc, true);
            else if (action == AKEY_EVENT_ACTION_UP) set_extra_key(kc, false);
        }
        const bool is_pad_src =
            (src & (AINPUT_SOURCE_GAMEPAD | AINPUT_SOURCE_JOYSTICK | AINPUT_SOURCE_DPAD)) != 0;
        if (!b) {
            g_gamepad = true;
            update_gamepad_binds(*snap, nx::g_frame.load(std::memory_order_relaxed));
            return 1;
        }
        if (!is_pad_src) {
            if ((b & kPadVirtualMask) == 0) {
                if (action == AKEY_EVENT_ACTION_DOWN)
                    g_kbd_buttons.buttons |= b;
                else if (action == AKEY_EVENT_ACTION_UP)
                    g_kbd_buttons.buttons &= ~b;
            }
            if (is_extra) update_gamepad_binds(*snap, nx::g_frame.load(std::memory_order_relaxed));
            return 1;
        }
        int slot = slot_for_device(dev, action == AKEY_EVENT_ACTION_DOWN);
        if (slot < 0) {
            if (is_extra) {
                update_gamepad_binds(*snap, nx::g_frame.load(std::memory_order_relaxed));
                return 1;
            }
            return 0;
        }
        g_gamepad = true;
        const bool plus_rising = (slot == 0 && action == AKEY_EVENT_ACTION_DOWN && (b & kPlus) != 0 &&
                                  (g_pad0_key_raw & kPlus) == 0);
        if (action == AKEY_EVENT_ACTION_DOWN) {
            if ((b & kPadVirtualMask) == 0) g_pad_key_btns[slot] |= b;
            if (slot == 0) g_pad0_key_raw |= b;
        } else if (action == AKEY_EVENT_ACTION_UP) {
            if ((b & kPadVirtualMask) == 0) g_pad_key_btns[slot] &= ~b;
            if (slot == 0) g_pad0_key_raw &= ~b;
        }
        g_pads[slot].buttons = g_pad_key_btns[slot] | g_pad_axis_btns[slot];
        if (slot == 0) {
            g_pad0_raw = g_pad0_key_raw | g_pad_axis_btns[0];
            update_gamepad_binds(*snap, nx::g_frame.load(std::memory_order_relaxed));
            if (plus_rising && (g_pad_suppressed & kPlus) == 0 && snap->replay_pause_prompt &&
                frame_history_count() > 15 && !menu_paused() && !user_frame_paused()) {
                note_game_pause_button_pressed(monotonic_ns());
                notify_pause_prompt();
            }
        } else if (is_extra) {
            update_gamepad_binds(*snap, nx::g_frame.load(std::memory_order_relaxed));
        }
        return 1;
    }
    if (type != AINPUT_EVENT_TYPE_MOTION) return 0;
    if ((src & AINPUT_SOURCE_JOYSTICK) == AINPUT_SOURCE_JOYSTICK) {
        if (instant_replay_active()) {
            auto norm_stick = [&](int32_t ax, int32_t ay, float& ox, float& oy) {
                float x = AMotionEvent_getAxisValue(e, ax, 0);
                float y = -AMotionEvent_getAxisValue(e, ay, 0);
                float mag = std::hypot(x, y);
                if (mag <= 0.12f) { ox = 0.0f; oy = 0.0f; return; }
                float sc = std::min(1.0f, (mag - 0.12f) / 0.83f) / mag;
                ox = std::clamp(x * sc, -1.0f, 1.0f);
                oy = std::clamp(y * sc, -1.0f, 1.0f);
            };
            norm_stick(AMOTION_EVENT_AXIS_X, AMOTION_EVENT_AXIS_Y, g_replay_lx, g_replay_ly);
            norm_stick(AMOTION_EVENT_AXIS_Z, AMOTION_EVENT_AXIS_RZ, g_replay_rx, g_replay_ry);
            if (g_replay_rx == 0.0f && g_replay_ry == 0.0f) {
                norm_stick(AMOTION_EVENT_AXIS_RX, AMOTION_EVENT_AXIS_RY, g_replay_rx, g_replay_ry);
            }
            float hx = AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_HAT_X, 0);
            float hy = AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_HAT_Y, 0);
            float lt = std::max(AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_LTRIGGER, 0),
                                AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_BRAKE, 0));
            float rt = std::max(AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_RTRIGGER, 0),
                                AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_GAS, 0));
            g_replay_lt = std::clamp(lt, 0.0f, 1.0f);
            g_replay_rt = std::clamp(rt, 0.0f, 1.0f);
            uint64_t ab = 0;
            if (hx < -0.50f) ab |= kLeft;
            if (hx > 0.50f) ab |= kRight;
            if (hy < -0.50f) ab |= kUp;
            if (hy > 0.50f) ab |= kDown;
            if (g_replay_lt > 0.50f) ab |= kZL;
            if (g_replay_rt > 0.50f) ab |= kZR;
            g_replay_pad_axes = ab;
            replay_update_pad(g_replay_pad_keys | g_replay_pad_axes, g_replay_lx, g_replay_ly, g_replay_rx, g_replay_ry,
                              g_replay_lt, g_replay_rt, monotonic_ns());
            return 1;
        }
        // Radial 2D deadzone so circular physical sticks still reach 100% magnitude on diagonals.
        auto stick_axes = [&](int32_t ax, int32_t ay, int32_t& out_x, int32_t& out_y) {
            float x = AMotionEvent_getAxisValue(e, ax, 0);
            float y = -AMotionEvent_getAxisValue(e, ay, 0);
            constexpr float kDeadzone = 0.12f;
            constexpr float kOuter = 0.95f;
            float mag = std::hypot(x, y);
            if (mag <= kDeadzone) {
                out_x = 0;
                out_y = 0;
                return;
            }
            float scaled = std::min(1.0f, (mag - kDeadzone) / (kOuter - kDeadzone));
            float inv = scaled / mag;
            out_x = int32_t(std::clamp(x * inv, -1.f, 1.f) * kStickMax);
            out_y = int32_t(std::clamp(y * inv, -1.f, 1.f) * kStickMax);
        };
        int32_t lx = 0, ly = 0, rx = 0, ry = 0;
        stick_axes(AMOTION_EVENT_AXIS_X, AMOTION_EVENT_AXIS_Y, lx, ly);
        stick_axes(AMOTION_EVENT_AXIS_Z, AMOTION_EVENT_AXIS_RZ, rx, ry);
        if (!rx && !ry) stick_axes(AMOTION_EVENT_AXIS_RX, AMOTION_EVENT_AXIS_RY, rx, ry);
        const int existing_slot = (dev == g_pad_dev[0]) ? 0 : (dev == g_pad_dev[1]) ? 1 : -1;
        const uint64_t prev_axis = existing_slot >= 0 ? g_pad_axis_btns[existing_slot] : 0;
        auto hyst = [&](float val, uint64_t bit, float on_thr, float off_thr) {
            return (prev_axis & bit) ? (val > off_thr) : (val > on_thr);
        };
        float hx = AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_HAT_X, 0);
        float hy = AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_HAT_Y, 0);
        float lt = std::max(AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_LTRIGGER, 0),
                            AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_BRAKE, 0));
        float rt = std::max(AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_RTRIGGER, 0),
                            AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_GAS, 0));
        uint64_t motion_btns = 0;
        if (hyst(-hx, kLeft, 0.50f, 0.25f)) motion_btns |= kLeft;
        if (hyst(hx, kRight, 0.50f, 0.25f)) motion_btns |= kRight;
        if (hyst(-hy, kUp, 0.50f, 0.25f)) motion_btns |= kUp;
        if (hyst(hy, kDown, 0.50f, 0.25f)) motion_btns |= kDown;
        if (hyst(lt, kZL, 0.50f, 0.25f)) motion_btns |= kZL;
        if (hyst(rt, kZR, 0.50f, 0.25f)) motion_btns |= kZR;
        const bool active = (lx || ly || rx || ry || motion_btns != 0);
        int slot = slot_for_device(dev, active);
        if (slot < 0) return 0;
        g_gamepad = true;
        PadState& dst = g_pads[slot];
        dst.lx = lx;
        dst.ly = ly;
        dst.rx = rx;
        dst.ry = ry;
        g_pad_axis_btns[slot] = motion_btns;
        dst.buttons = g_pad_key_btns[slot] | g_pad_axis_btns[slot];
        if (slot == 0) {
            g_pad0_raw = g_pad0_key_raw | g_pad_axis_btns[0];
            auto snap = touch_snapshot();
            update_gamepad_binds(*snap, nx::g_frame.load(std::memory_order_relaxed));
        }
        return 1;
    }
    if ((src & AINPUT_SOURCE_TOUCHSCREEN) != AINPUT_SOURCE_TOUCHSCREEN) return 0;
    if (instant_replay_active()) return 1;
    auto snap = touch_snapshot();
    int32_t action = AMotionEvent_getAction(e);
    int32_t kind = action & AMOTION_EVENT_ACTION_MASK;
    size_t index = size_t((action & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK) >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT);
    const uint64_t now = monotonic_ns();
    const uint64_t cur_frame = nx::g_frame.load(std::memory_order_relaxed);
    g_last_touch_ns = now;
    if (ANativeWindow* w = android_window()) {
        g_w = float(ANativeWindow_getWidth(w));
        g_h = float(ANativeWindow_getHeight(w));
    }
    const float aspect = g_h > 0.0f ? (g_w / g_h) : 1.777f;
    const bool controls_on = snap->enabled;
    if (kind == AMOTION_EVENT_ACTION_DOWN || kind == AMOTION_EVENT_ACTION_POINTER_DOWN) {
        float x = AMotionEvent_getX(e, index), y = AMotionEvent_getY(e, index);
        int32_t pid = AMotionEvent_getPointerId(e, index);
        const bool from_left_edge = g_w > 0.0f && x < g_w * 0.020f;
        if (!controls_on) {
            if (from_left_edge) {
                g_touches.push_back({pid, x, y, x, y, TouchRole::kNone, 0, -1, now, cur_frame, true, x, y});
                return 1;
            }
            return 0;
        }
        g_gamepad = false;
        const size_t drawn = snap->buttons.size();
        const TouchButton* btns = drawn ? snap->buttons.data() : nullptr;
        if (drawn) {
            float nx_ = x / g_w, ny = y / g_h;
            int hit_idx = touch_hit_index(*snap, nx_, ny, aspect);
            float dcx = 0, dcy = 0, dpad_r = 0;
            const bool has_dpad = touch_dpad_bounds(*snap, aspect, dcx, dcy, dpad_r);
            if (hit_idx >= 0) {
                const TouchButton& tb = btns[hit_idx];
                if (tb.kind == TouchKind::kSlowMo) {
                    trigger_slowmo_down(*snap);
                    g_touches.push_back({pid, x, y, x, y, TouchRole::kSlowMo, 0, hit_idx, now, cur_frame, false, x, y});
                } else if (tb.kind == TouchKind::kFramePause) {
                    set_user_frame_paused(!user_frame_paused());
                    g_touches.push_back({pid, x, y, x, y, TouchRole::kFramePause, 0, hit_idx, now, cur_frame, false, x, y});
                } else if (tb.kind == TouchKind::kFrameStep) {
                    request_frame_step();
                    begin_frame_hold(now);
                    g_touches.push_back({pid, x, y, x, y, TouchRole::kFrameStep, 0, hit_idx, now, cur_frame, false, x, y});
                } else if (tb.kind == TouchKind::kFrameRewind) {
                    request_frame_rewind();
                    begin_frame_hold(now);
                    g_touches.push_back({pid, x, y, x, y, TouchRole::kFrameRewind, 0, hit_idx, now, cur_frame, false, x, y});
                } else if (tb.kind == TouchKind::kInstantReplay) {
                    // Open immediately on press so top-left corner gestures (ACTION_CANCEL) or finger drift never drop RP.
                    g_touches.clear();
                    g_latched.clear();
                    g_active_motion = {};
                    notify_open_replay();
                    return 1;
                } else if (tb.kind == TouchKind::kMotion) {
                    g_active_motion = {tb.macro_index, 0, cur_frame, pid, true};
                    g_touches.push_back({pid, x, y, x, y, TouchRole::kMotion, 0, hit_idx, now, cur_frame, false, x, y});
                } else if (tb.kind == TouchKind::kDpad) {
                    uint64_t dir = has_dpad ? dir8_from_vec((nx_ - dcx) * aspect, ny - dcy, dpad_r * 0.16f, snap->diag_sin) : 0;
                    if (!dir) dir = tb.button;
                    g_touches.push_back({pid, x, y, x, y, TouchRole::kDpad, dir, hit_idx, now, cur_frame, false, x, y});
                } else {
                    if (tb.button) {
                        g_latched.erase(std::remove_if(g_latched.begin(), g_latched.end(),
                                                       [&](const Latch& l) { return (l.button & tb.button) != 0; }),
                                        g_latched.end());
                        if ((tb.button & kPlus) != 0 && snap->replay_pause_prompt && frame_history_count() > 15 &&
                            !menu_paused() && !user_frame_paused()) {
                            note_game_pause_button_pressed(now);
                            notify_pause_prompt();
                        }
                    }
                    g_touches.push_back({pid, x, y, x, y, TouchRole::kButton, tb.button, hit_idx, now, cur_frame, false, x, y});
                }
            } else if (from_left_edge) {
                // Only touches starting strictly on the outer left bezel (< 2% width) can trigger the slide-out sidebar.
                g_touches.push_back({pid, x, y, x, y, TouchRole::kNone, 0, -1, now, cur_frame, true, x, y});
            } else if (has_dpad && std::hypot((nx_ - dcx) * aspect, ny - dcy) <= dpad_r * 1.25f) {
                // Touch landed inside the unified D-pad zone (e.g. center or diagonal gap between arrows).
                uint64_t dir = dir8_from_vec((nx_ - dcx) * aspect, ny - dcy, dpad_r * 0.16f, snap->diag_sin);
                g_touches.push_back({pid, x, y, x, y, TouchRole::kDpad, dir, -1, now, cur_frame, false, x, y});
            } else if (snap->rstick_visible &&
                       std::hypot((nx_ - snap->rstick_x) * aspect, ny - snap->rstick_y) <= snap->rstick_r * 1.45f) {
                // Dedicated customizable Right Stick zone: anchored at ring center when Fixed (0), else floating at thumb.
                const float rx0 = (snap->rstick_mode == 0) ? (snap->rstick_x * g_w) : x;
                const float ry0 = (snap->rstick_mode == 0) ? (snap->rstick_y * g_h) : y;
                g_touches.push_back({pid, rx0, ry0, x, y, TouchRole::kRightStick, 0, -1, now, cur_frame, false, x, y});
            } else {
                const bool on_stick_side = touch_stick_side(*snap, nx_);
                const bool on_rstick_side = snap->rstick_x < 0.5f ? (nx_ < 0.5f) : (nx_ >= 0.5f);
                if (on_stick_side && snap->stick_visible) {
                    float sx = snap->stick_x, sy = snap->stick_y, sr = snap->stick_r;
                    if (snap->stick_mode == 0) {
                        // Fixed 8-way fighting gate: anchored at the drawn stick ring center.
                        if (!has_dpad || std::hypot((nx_ - sx) * aspect, ny - sy) <= sr * 2.2f) {
                            g_touches.push_back(
                                {pid, sx * g_w, sy * g_h, x, y, TouchRole::kLeftStick, 0, -1, now, cur_frame, false, x, y});
                        }
                    } else {
                        g_touches.push_back({pid, x, y, x, y, TouchRole::kLeftStick, 0, -1, now, cur_frame, false, x, y});
                    }
                } else if (snap->rstick_visible && snap->rstick_mode != 0 && on_rstick_side) {
                    // Floating Right Stick: touching empty space on the right stick's half spawns the stick under the thumb.
                    g_touches.push_back({pid, x, y, x, y, TouchRole::kRightStick, 0, -1, now, cur_frame, false, x, y});
                } else if (!on_stick_side && touch_right_stick()) {
                    g_touches.push_back({pid, x, y, x, y, TouchRole::kRightStick, 0, -1, now, cur_frame, false, x, y});
                }
            }
        } else {
            bool left = x < g_w * 0.5f;
            uint64_t b = left ? 0 : touch_button(x, y);
            g_touches.push_back(
                {pid, x, y, x, y, from_left_edge ? TouchRole::kNone : (left ? TouchRole::kLeftStick : TouchRole::kButton),
                 from_left_edge ? 0 : b, -1, now, cur_frame, from_left_edge, x, y});
        }
    } else if (kind == AMOTION_EVENT_ACTION_UP || kind == AMOTION_EVENT_ACTION_POINTER_UP ||
               kind == AMOTION_EVENT_ACTION_CANCEL) {
        int32_t id = AMotionEvent_getPointerId(e, index);
        const bool all = kind == AMOTION_EVENT_ACTION_UP || kind == AMOTION_EVENT_ACTION_CANCEL;
        bool had_slowmo = false;
        bool had_frame_hold = false;
        bool open_replay = false;
        g_touches.erase(std::remove_if(g_touches.begin(), g_touches.end(),
                                       [&](const Touch& t) {
                                           if (!all && t.id != id) return false;
                                           if (t.role == TouchRole::kSlowMo) had_slowmo = true;
                                           if (t.role == TouchRole::kFrameStep || t.role == TouchRole::kFrameRewind)
                                               had_frame_hold = true;
                                           if (t.role == TouchRole::kInstantReplay && kind != AMOTION_EVENT_ACTION_CANCEL)
                                               open_replay = true;
                                           release_touch(t, now, cur_frame);
                                           return true;
                                       }),
                        g_touches.end());
        if (open_replay) {
            g_touches.clear();
            g_latched.clear();
            g_active_motion = {};
            notify_open_replay();
            return 1;
        }
        if (had_frame_hold) {
            bool still_held = false;
            for (const auto& t : g_touches)
                if (t.role == TouchRole::kFrameStep || t.role == TouchRole::kFrameRewind) still_held = true;
            if (!still_held) end_frame_hold();
        }
        if (had_slowmo && snap->slowmo_mode == 2) {
            bool still_held = false;
            for (const auto& t : g_touches)
                if (t.role == TouchRole::kSlowMo) still_held = true;
            if (!still_held) set_game_speed_pct(100);
        }
    } else if (kind == AMOTION_EVENT_ACTION_MOVE) {
        const size_t drawn = snap->buttons.size();
        const TouchButton* btns = drawn ? snap->buttons.data() : nullptr;
        float dcx = 0, dcy = 0, dpad_r = 0;
        const bool has_dpad = drawn && touch_dpad_bounds(*snap, aspect, dcx, dcy, dpad_r);
        const float stick_px = std::max(1.0f, g_h * snap->stick_r);
        const int smode = snap->stick_mode;
        bool opened_menu = false;
        for (size_t k = 0; k < AMotionEvent_getPointerCount(e); k++) {
            int32_t id = AMotionEvent_getPointerId(e, k);
            for (auto& t : g_touches) {
                if (t.id != id) continue;
                t.x = AMotionEvent_getX(e, k);
                t.y = AMotionEvent_getY(e, k);
                if (t.edge_candidate) {
                    float edx = t.x - t.edge_x0, edy = t.y - t.edge_y0;
                    if (now - t.down_ns < 550'000'000ull && edx > g_w * 0.095f &&
                        std::abs(edx) > std::abs(edy) * 2.1f) {
                        opened_menu = true;
                        break;
                    }
                    if (std::abs(edy) > g_h * 0.09f || edx < -g_w * 0.015f) t.edge_candidate = false;
                }
                if (!drawn || !controls_on) continue;
                if (t.role == TouchRole::kDpad && has_dpad) {
                    // Continuous 360 -> 8-way sliding around the D-pad center for effortless 236 / 214 / 623 motions.
                    t.button = dir8_from_vec((t.x / g_w - dcx) * aspect, t.y / g_h - dcy, dpad_r * 0.16f, snap->diag_sin);
                } else if (t.role == TouchRole::kLeftStick && smode == 1) {
                    // Floating 8-way anti-drift: pull stick origin behind the thumb so direction reversals are instant.
                    float dx = t.x - t.x0, dy = t.y - t.y0;
                    float dist = std::hypot(dx, dy);
                    float max_drag = stick_px * 1.35f;
                    if (dist > max_drag) {
                        float pull = (dist - max_drag) / dist;
                        t.x0 += dx * pull;
                        t.y0 += dy * pull;
                    }
                } else if (t.role == TouchRole::kRightStick && snap->rstick_visible && snap->rstick_mode == 1) {
                    // Floating Right Stick anti-drift: pull origin behind the thumb for responsive reversals.
                    float rstick_px = std::max(1.0f, g_h * snap->rstick_r);
                    float dx = t.x - t.x0, dy = t.y - t.y0;
                    float dist = std::hypot(dx, dy);
                    float max_drag = rstick_px * 1.35f;
                    if (dist > max_drag) {
                        float pull = (dist - max_drag) / dist;
                        t.x0 += dx * pull;
                        t.y0 += dy * pull;
                    }
                } else if (t.role == TouchRole::kButton) {
                    float nx_ = t.x / g_w, ny = t.y / g_h;
                    int hit_idx = touch_hit_index(*snap, nx_, ny, aspect);
                    if (hit_idx >= 0 && btns[hit_idx].kind == TouchKind::kButton) {
                        if (hit_idx != t.button_idx) {
                            t.button = btns[hit_idx].button;
                            t.button_idx = hit_idx;
                            t.down_ns = now;
                            t.down_frame = cur_frame;
                        }
                    } else if (t.button_idx >= 0 && size_t(t.button_idx) < drawn) {
                        const TouchButton& cur = btns[t.button_idx];
                        float dist = std::hypot((nx_ - cur.x) * aspect, ny - cur.y) / cur.r;
                        if (dist > 1.9f) {
                            t.button = 0;
                            t.button_idx = -1;
                        }
                    }
                }
            }
            if (opened_menu) break;
        }
        if (opened_menu) {
            g_touches.clear();
            g_latched.clear();
            g_active_motion = {};
            notify_open_menu();
            return 1;
        }
    }
    if (frame_paused()) request_paused_redraw();
    return 1;
}

void clear_touch_state() {
    std::lock_guard lk(g_in);
    g_touches.clear();
    g_latched.clear();
    g_active_motion = {};
    end_frame_hold();
    g_pad_key_btns[0] = 0;
    g_pad_key_btns[1] = 0;
    g_pad_axis_btns[0] = 0;
    g_pad_axis_btns[1] = 0;
    g_pads[0].buttons = 0;
    g_pad0_key_raw = 0;
    g_pad0_raw = 0;
    g_pad_extra_count = 0;
    g_pad_bind_active = 0;
    g_pad_suppressed = 0;
    g_pad_macro_btns = 0;
    g_replay_pad_keys = 0;
    g_replay_pad_axes = 0;
    g_replay_lx = g_replay_ly = g_replay_rx = g_replay_ry = 0.0f;
    g_replay_lt = g_replay_rt = 0.0f;
}

bool headless() {  // NX_HEADLESS (platform.h)
    static const bool on = std::getenv("NX_HEADLESS") != nullptr;
    return on;
}

void read_pad(PadState& p) {
    std::lock_guard lk(g_in);
    auto snap = touch_snapshot();
    p.buttons |= (g_pads[0].buttons & ~g_pad_suppressed) | g_pad_macro_btns | g_kbd_buttons.buttons;
    if (g_pads[0].lx || g_pads[0].ly) {
        p.lx = g_pads[0].lx;
        p.ly = g_pads[0].ly;
    }
    p.rx = g_pads[0].rx;
    p.ry = g_pads[0].ry;
    float radius = std::max(1.f, g_h * snap->stick_r);
    const size_t drawn = snap->buttons.size();
    const uint64_t now = monotonic_ns();
    const uint64_t cur_frame = nx::g_frame.load(std::memory_order_relaxed);
    g_latched.erase(std::remove_if(g_latched.begin(), g_latched.end(),
                                   [&](const Latch& l) {
                                       return now >= l.max_ns || (now >= l.until_ns && cur_frame >= l.until_frame);
                                   }),
                    g_latched.end());
    for (const auto& l : g_latched) p.buttons |= l.button;
    const int smode = snap->stick_mode;
    const bool stick_dpad = snap->stick_dpad;
    for (const auto& t : g_touches) {
        float dx = (t.x - t.x0) / radius, dy = (t.y - t.y0) / radius;
        if (t.role == TouchRole::kLeftStick) {
            if (drawn && (smode == 0 || smode == 1)) {
                // 8-way octagonal fighting gate: crisp full-throw cardinals and diagonals.
                uint64_t dir = dir8_from_vec(dx, dy, 0.18f, snap->diag_sin);
                if (dir) {
                    bool h = (dir & (kLeft | kRight)) != 0;
                    bool v = (dir & (kUp | kDown)) != 0;
                    int32_t mag = (h && v) ? int32_t(kStickMax * 0.85f) : kStickMax;
                    if (dir & kLeft) p.lx = -mag;
                    else if (dir & kRight) p.lx = mag;
                    if (dir & kUp) p.ly = mag;
                    else if (dir & kDown) p.ly = -mag;
                    if (stick_dpad) p.buttons |= dir;
                }
            } else {
                float sx = dx * stick_sens();
                float sy = -dy * stick_sens();
                p.lx = int32_t(std::clamp(sx, -1.f, 1.f) * kStickMax);
                p.ly = int32_t(std::clamp(sy, -1.f, 1.f) * kStickMax);
            }
            // A drawn layout's stick pushed nearly all the way may hold a button too (Wonder: Y, dash).
            if (drawn && std::abs(dx) > 0.85f) p.buttons |= touch_stick_full_button();
        } else if (t.role == TouchRole::kRightStick) {
            float r_px = std::max(1.f, g_h * (snap->rstick_visible ? snap->rstick_r : snap->stick_r));
            float sx = ((t.x - t.x0) / r_px) * camera_sens();
            float sy = (-(t.y - t.y0) / r_px) * camera_sens();
            p.rx = int32_t(std::clamp(sx, -1.f, 1.f) * kStickMax);
            p.ry = int32_t(std::clamp(sy, -1.f, 1.f) * kStickMax);
        } else if (t.role == TouchRole::kButton || t.role == TouchRole::kDpad) {
            p.buttons |= t.button;
        }
    }
    // Frame-stepped fighting-game motion macro execution (works reliably at any slow-motion speed).
    if (g_active_motion.macro_index >= 0) {
        const MotionMacro* m = size_t(g_active_motion.macro_index) < snap->motions.size()
                                   ? &snap->motions[size_t(g_active_motion.macro_index)]
                                   : nullptr;
        if (!m || m->steps.empty()) {
            g_active_motion = {};
        } else {
            while (g_active_motion.step < m->steps.size() &&
                   cur_frame >= g_active_motion.step_start_frame + m->steps[g_active_motion.step].frames) {
                g_active_motion.step_start_frame += m->steps[g_active_motion.step].frames;
                g_active_motion.step++;
            }
            constexpr uint64_t kDpadMask = kUp | kDown | kLeft | kRight;
            if (g_active_motion.step < m->steps.size()) {
                const MotionStep& st = m->steps[g_active_motion.step];
                p.buttons = (p.buttons & ~kDpadMask) | st.dpad | st.buttons;
                p.lx = (st.dpad & kLeft) ? -kStickMax : (st.dpad & kRight) ? kStickMax : 0;
                p.ly = (st.dpad & kUp) ? kStickMax : (st.dpad & kDown) ? -kStickMax : 0;
            } else if (g_active_motion.finger_held && m->hold_after) {
                p.buttons = (p.buttons & ~kDpadMask) | m->hold_after;
                p.lx = (m->hold_after & kLeft) ? -kStickMax : (m->hold_after & kRight) ? kStickMax : 0;
                p.ly = (m->hold_after & kUp) ? kStickMax : (m->hold_after & kDown) ? -kStickMax : 0;
            } else {
                g_active_motion = {};
            }
        }
    }
    input_script(p);  // NX_INPUT_SCRIPT (config.txt): scripted runs on the phone, as on the Mac
}

bool read_pad2(PadState& p) {
    static uint64_t next_check_ns = 0;
    std::lock_guard lk(g_in);
    if (g_pad_dev[1] < 0) return false;
    const uint64_t now = monotonic_ns();
    if (now >= next_check_ns) {
        next_check_ns = now + 2'000'000'000ull;
        if (!device_connected(g_pad_dev[1])) {
            log("hid: android pad 2 disconnected (device %d)", g_pad_dev[1]);
            g_pad_dev[1] = -1;
            g_pads[1] = PadState{};
            return false;
        }
    }
    p.buttons |= g_pads[1].buttons;
    if (g_pads[1].lx || g_pads[1].ly) {
        p.lx = g_pads[1].lx;
        p.ly = g_pads[1].ly;
    }
    p.rx = g_pads[1].rx;
    p.ry = g_pads[1].ry;
    input_script(p, 1);  // NX_INPUT_SCRIPT_P2
    return true;
}

// The drawn layout's buttons (brighter while pressed) and the stick under the thumb; nothing while a controller is
// in use or for games without a drawn layout.
size_t touch_overlay(OverlayShape* out, size_t max) {
    if (touch_overlay_suppressed()) return 0;
    auto snap = touch_snapshot();
    const size_t n = snap->buttons.size();
    if (!n) return 0;
    std::lock_guard lk(g_in);
    if (g_gamepad || !snap->enabled || snap->hidden) return 0;
    size_t k = 0;
    // Dimmed to a third while nobody touches the screen (cutscenes, videos), back at once on the next touch.
    const bool idle = !frame_paused() && g_touches.empty() && monotonic_ns() - g_last_touch_ns > kTouchIdleNs;
    const float shade = snap->opacity_scale * (idle ? 0.35f : 1.0f);
    const Touch* stick = nullptr;
    const Touch* camera = nullptr;
    uint64_t held = 0;
    for (const auto& t : g_touches) {
        if (t.role == TouchRole::kLeftStick) stick = &t;
        if (t.role == TouchRole::kRightStick) camera = &t;
        if (t.role == TouchRole::kButton || t.role == TouchRole::kDpad) held |= t.button;
    }
    for (const auto& l : g_latched) held |= l.button;
    if (g_active_motion.macro_index >= 0 && size_t(g_active_motion.macro_index) < snap->motions.size()) {
        const MotionMacro& m = snap->motions[size_t(g_active_motion.macro_index)];
        if (g_active_motion.step < m.steps.size()) {
            held |= m.steps[g_active_motion.step].dpad | m.steps[g_active_motion.step].buttons;
        } else if (g_active_motion.finger_held) {
            held |= m.hold_after;
        }
    }
    const int speed = game_speed_pct();
    const bool upaused = user_frame_paused();
    const int rew_off = frame_rewind_offset();
    const TouchButton* b = snap->buttons.data();
    for (size_t i = 0; i < n && k < max; i++) {
        bool active = false;
        uint32_t lbl = b[i].label;
        if (b[i].kind == TouchKind::kSlowMo) {
            active = speed < 100;
            for (const auto& t : g_touches)
                if (t.role == TouchRole::kSlowMo && t.button_idx == int(i)) active = true;
            if (speed < 100) {
                uint32_t v = uint32_t(std::clamp(speed, 5, 99));
                lbl = touch_label(Glyph(kGlyphDigit0 + v / 10), Glyph(kGlyphDigit0 + v % 10));
            }
        } else if (b[i].kind == TouchKind::kFramePause) {
            active = upaused;
            for (const auto& t : g_touches)
                if (t.role == TouchRole::kFramePause && t.button_idx == int(i)) active = true;
            lbl = upaused ? touch_label_str("GO") : touch_label_str("PA");
        } else if (b[i].kind == TouchKind::kFrameStep) {
            for (const auto& t : g_touches)
                if (t.role == TouchRole::kFrameStep && t.button_idx == int(i)) active = true;
        } else if (b[i].kind == TouchKind::kFrameRewind) {
            active = rew_off > 0;
            for (const auto& t : g_touches)
                if (t.role == TouchRole::kFrameRewind && t.button_idx == int(i)) active = true;
            if (rew_off > 0) {
                if (rew_off < 10) {
                    lbl = touch_label(kGlyphMinus, Glyph(kGlyphDigit0 + uint32_t(rew_off)));
                } else if (rew_off < 100) {
                    lbl = touch_label(Glyph(kGlyphDigit0 + uint32_t(rew_off) / 10),
                                      Glyph(kGlyphDigit0 + uint32_t(rew_off) % 10));
                } else {
                    uint32_t sec = std::clamp<uint32_t>(uint32_t((rew_off + 30) / 60), 1u, 9u);
                    lbl = touch_label(Glyph(kGlyphDigit0 + sec), kGlyphS);
                }
            }
        } else if (b[i].kind == TouchKind::kInstantReplay) {
            for (const auto& t : g_touches)
                if (t.role == TouchRole::kInstantReplay && t.button_idx == int(i)) active = true;
        } else if (b[i].kind == TouchKind::kMotion) {
            active = (g_active_motion.macro_index == b[i].macro_index);
            for (const auto& t : g_touches)
                if (t.role == TouchRole::kMotion && t.button_idx == int(i)) active = true;
        } else if (b[i].kind == TouchKind::kDpad) {
            active = (held & b[i].button) != 0;
        } else {
            active = b[i].button != 0 && (held & b[i].button) == b[i].button;
            for (const auto& t : g_touches)
                if (t.role == TouchRole::kButton && t.button_idx == int(i)) active = true;
        }
        out[k++] = {b[i].x, b[i].y, b[i].r, std::min(1.0f, (active ? 0.52f : 0.20f) * shade), lbl};
    }
    // A stick under the thumb: its ring where the anchor is and the knob where the thumb is now.
    float sx = snap->stick_x, sy = snap->stick_y, sr = snap->stick_r;
    auto draw_stick = [&](const Touch& t, float r) {
        if (k + 2 > max) return;
        float dx = (t.x - t.x0) / g_h, dy = (t.y - t.y0) / g_h;
        float len = std::hypot(dx, dy), s = len > r ? r / len : 1.f;
        out[k++] = {t.x0 / g_w, t.y0 / g_h, r, std::min(1.0f, 0.14f * shade)};
        out[k++] = {(t.x0 / g_h + dx * s) * g_h / g_w, t.y0 / g_h + dy * s, r * 0.45f, std::min(1.0f, 0.45f * shade)};
    };
    if (stick) {
        draw_stick(*stick, sr);
    } else if (snap->stick_visible && k < max) {  // where the stick goes
        out[k++] = {sx, sy, sr, std::min(1.0f, 0.08f * shade)};
    }
    if (camera) {
        draw_stick(*camera, snap->rstick_visible ? snap->rstick_r : kStickRing);
    } else if (snap->rstick_visible && k < max) {
        out[k++] = {snap->rstick_x, snap->rstick_y, snap->rstick_r, std::min(1.0f, 0.08f * shade),
                    touch_label(kGlyphR, kGlyphS)};
    }
    return k;
}

}  // namespace nx::plat
