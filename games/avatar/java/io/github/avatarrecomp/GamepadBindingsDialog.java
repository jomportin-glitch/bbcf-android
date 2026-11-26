package io.github.avatarrecomp;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.DialogInterface;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.InputEvent;
import android.view.KeyCharacterMap;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.util.LinkedHashMap;
import java.util.LinkedHashSet;
import java.util.Locale;
import java.util.Map;
import java.util.Set;

/**
 * Interactive physical gamepad/controller mapper for in-game hotkeys (F+, F-, Pause Frame,
 * Slow-Motion, Sidebar Menu) and custom fighting macros (M1..M6).
 *
 * Uses a custom AlertDialog subclass overriding dispatchKeyEvent and dispatchGenericMotionEvent
 * at the dialog window level so tapping ANY button on a physical controller (digital buttons,
 * analog L2/R2 triggers, D-pad keys or HAT axes, L3/R3, Select/Back, Mode/Guide, B13..B16,
 * back paddles / custom keys, or 2-button combos) is detected immediately and mapped on release,
 * persisting NX_GAMEPAD_BINDS to config.txt.
 */
public final class GamepadBindingsDialog {
    private static final String[] ACTIONS = {
            "REPLAY", "FSTEP", "FREW", "PAUSE", "SLOW", "MENU",
            "M1", "M2", "M3", "M4", "M5", "M6"
    };

    private static final String[] QUICK_BINDS = {
            "L1", "R1", "L2", "R2",
            "L3", "R3", "L3+R3", "MODE",
            "SELECT", "SELECT+L1", "SELECT+R1", "SELECT+L2",
            "SELECT+R2", "SELECT+START", "B13", "B14"
    };

    private GamepadBindingsDialog() {}

    /**
     * Custom AlertDialog that intercepts hardware key and joystick/trigger/hat motion events
     * at the Window level BEFORE any child button, ScrollView, or touch-mode focus logic.
     */
    private static final class CaptureDialog extends AlertDialog {
        interface InputInterceptor {
            boolean onKey(KeyEvent event);
            boolean onGenericMotion(MotionEvent event);
        }

        private final InputInterceptor interceptor;

        CaptureDialog(Activity host, InputInterceptor interceptor) {
            super(host);
            this.interceptor = interceptor;
        }

        @Override
        public boolean dispatchKeyEvent(KeyEvent event) {
            if (interceptor != null && interceptor.onKey(event)) return true;
            return super.dispatchKeyEvent(event);
        }

        @Override
        public boolean dispatchGenericMotionEvent(MotionEvent ev) {
            if (interceptor != null && interceptor.onGenericMotion(ev)) return true;
            return super.dispatchGenericMotionEvent(ev);
        }
    }

    public static void show(final Activity host, final Runnable onChanged) {
        final boolean es = Locale.getDefault().getLanguage().equals("es");
        final File cfgFile = new File(Launcher.dataDir(), "config.txt");
        final Map<String, String> config = Launcher.readConfig(cfgFile);
        final Map<String, String> binds = parseBinds(config.get("NX_GAMEPAD_BINDS"));
        final Map<String, String> macroInfo = parseMacroSummaries(config.get("NX_TOUCH_MACROS"));
        final boolean swapAbxy = "1".equals(config.get("NX_GAMEPAD_LAYOUT"));
        final int frameStep = FrameStepDialog.readStep(config);

        String[] items = new String[ACTIONS.length];
        for (int i = 0; i < ACTIONS.length; i++) {
            String act = ACTIONS[i];
            String cur = binds.get(act);
            String curLabel = (cur == null || cur.isEmpty())
                    ? (es ? "(sin asignar)" : "(unbound)")
                    : ("[" + formatBindForDisplay(cur) + "]");
            items[i] = actionTitle(act, macroInfo.get(act), frameStep, es) + "  —  " + curLabel;
        }

        String padName = connectedGamepadName();
        String title = es ? "Mando físico: tocar botón para mapear" : "Physical Gamepad: Tap Action to Map";
        if (padName != null) {
            title = (es ? "Mando: " : "Gamepad: ") + padName;
        }

        new AlertDialog.Builder(host)
                .setTitle(title)
                .setItems(items, new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface d, int which) {
                        showBindCaptureDialog(host, ACTIONS[which], macroInfo.get(ACTIONS[which]),
                                frameStep, binds, swapAbxy, es, new Runnable() {
                                    @Override
                                    public void run() {
                                        saveBinds(cfgFile, binds);
                                        if (onChanged != null) onChanged.run();
                                        show(host, onChanged);
                                    }
                                });
                    }
                })
                .setNeutralButton(es ? "Limpiar todo" : "Clear all", new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface d, int w) {
                        binds.clear();
                        saveBinds(cfgFile, binds);
                        if (onChanged != null) onChanged.run();
                        Toast.makeText(host, es ? "Atajos de mando borrados" : "Gamepad bindings cleared",
                                Toast.LENGTH_SHORT).show();
                    }
                })
                .setPositiveButton(es ? "Listo" : "Done", null)
                .show();
    }

    private static void showBindCaptureDialog(final Activity host, final String action, final String macroSummary,
                                              final int frameStep, final Map<String, String> binds,
                                              final boolean swapAbxy, final boolean es, final Runnable onSaved) {
        final float d = host.getResources().getDisplayMetrics().density;
        final int pad = Math.round(16 * d);

        LinearLayout root = new LinearLayout(host);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(pad, Math.round(12 * d), pad, Math.round(8 * d));

        // Connected controller badge
        String padName = connectedGamepadName();
        final TextView padBadge = new TextView(host);
        padBadge.setText(padName != null
                ? ("🎮 " + padName)
                : (es ? "🎮 Conecta tu mando físico y pulsa un botón…" : "🎮 Waiting for physical gamepad input…"));
        padBadge.setTextColor(padName != null ? Color.rgb(72, 214, 148) : Color.rgb(255, 198, 92));
        padBadge.setTextSize(12);
        padBadge.setTypeface(Typeface.DEFAULT_BOLD);
        padBadge.setPadding(0, 0, 0, Math.round(10 * d));
        root.addView(padBadge);

        // Live capture highlight box
        final LinearLayout captureBox = new LinearLayout(host);
        captureBox.setOrientation(LinearLayout.VERTICAL);
        captureBox.setGravity(Gravity.CENTER_HORIZONTAL);
        captureBox.setPadding(Math.round(14 * d), Math.round(18 * d), Math.round(14 * d), Math.round(18 * d));
        captureBox.setBackground(boxBg(Color.argb(26, 56, 182, 255), Color.argb(170, 56, 182, 255), Math.round(2 * d), Math.round(12 * d)));

        final TextView mainPrompt = new TextView(host);
        mainPrompt.setGravity(Gravity.CENTER);
        mainPrompt.setText(es ? "Pulsa ahora el botón en tu mando físico" : "Press the button on your physical gamepad now");
        mainPrompt.setTextColor(Color.rgb(56, 182, 255));
        mainPrompt.setTextSize(18);
        mainPrompt.setTypeface(Typeface.DEFAULT_BOLD);
        captureBox.addView(mainPrompt);

        final TextView subPrompt = new TextView(host);
        subPrompt.setGravity(Gravity.CENTER);
        subPrompt.setPadding(0, Math.round(6 * d), 0, 0);
        subPrompt.setTextSize(12);
        subPrompt.setTextColor(Color.rgb(168, 190, 214));
        subPrompt.setText(es
                ? "Suelta para guardar al instante · Mantén 2 botones juntos para combo"
                : "Release to map immediately · Hold 2 buttons together for a combo");
        captureBox.addView(subPrompt);

        root.addView(captureBox, new LinearLayout.LayoutParams(-1, -2));

        String existing = binds.get(action);
        TextView curInfo = new TextView(host);
        curInfo.setPadding(0, Math.round(10 * d), 0, Math.round(2 * d));
        curInfo.setTextSize(12);
        curInfo.setTextColor(Color.rgb(156, 174, 196));
        curInfo.setText(existing == null || existing.isEmpty()
                ? (es ? "Actual: (sin asignar)" : "Current: (unbound)")
                : ((es ? "Actual: [" : "Current: [") + formatBindForDisplay(existing) + "]"));
        root.addView(curInfo);

        final Set<String> heldKeys = new LinkedHashSet<>();
        final Set<String> heldAxes = new LinkedHashSet<>();
        final Set<String> captured = new LinkedHashSet<>();
        final String[] chosen = {""};
        final boolean[] committed = {false};
        final CaptureDialog[] dlgRef = {null};

        final Runnable updateLiveUi = new Runnable() {
            @Override
            public void run() {
                if (chosen[0].isEmpty()) return;
                String nice = formatBindForDisplay(chosen[0]);
                captureBox.setBackground(boxBg(Color.argb(46, 42, 214, 138), Color.rgb(42, 214, 138),
                        Math.round(2 * d), Math.round(12 * d)));
                mainPrompt.setTextColor(Color.rgb(66, 232, 156));
                mainPrompt.setText("[ " + nice + " ]");
                subPrompt.setText(captured.size() >= 2
                        ? (es ? "¡Combo detectado! Suelta para asignar" : "Combo detected! Release to map")
                        : (es ? "¡Detectado! Suelta para asignar (o pulsa 2.º botón)" : "Detected! Release to map (or press 2nd button)"));
                if (dlgRef[0] != null) {
                    Button pos = dlgRef[0].getButton(DialogInterface.BUTTON_POSITIVE);
                    if (pos != null) pos.setText((es ? "Guardar " : "Save ") + nice);
                }
            }
        };

        final Runnable commitCapture = new Runnable() {
            @Override
            public void run() {
                if (committed[0] || chosen[0].isEmpty()) return;
                committed[0] = true;
                String newBind = chosen[0];
                String movedFrom = assignBindDedup(binds, action, newBind);
                if (dlgRef[0] != null) dlgRef[0].dismiss();
                String niceBind = formatBindForDisplay(newBind);
                String actShort = shortActionName(action, es);
                String msg;
                if (movedFrom != null) {
                    msg = es
                            ? (actShort + " → [" + niceBind + "] (quitado de " + shortActionName(movedFrom, true) + ")")
                            : (actShort + " → [" + niceBind + "] (moved from " + shortActionName(movedFrom, false) + ")");
                } else {
                    msg = actShort + " → [" + niceBind + "]";
                }
                Toast.makeText(host, msg, Toast.LENGTH_SHORT).show();
                onSaved.run();
            }
        };

        CaptureDialog.InputInterceptor interceptor = new CaptureDialog.InputInterceptor() {
            private void onTokenDown(String tok, boolean fromAxis, InputEvent ev) {
                if (committed[0] || tok == null || tok.isEmpty()) return;
                if (ev != null && ev.getDevice() != null && !ev.getDevice().isVirtual()) {
                    String devName = ev.getDevice().getName();
                    if (devName != null && !devName.trim().isEmpty()) {
                        padBadge.setText("🎮 " + devName.trim());
                        padBadge.setTextColor(Color.rgb(72, 214, 148));
                    }
                }
                boolean wasEmpty = heldKeys.isEmpty() && heldAxes.isEmpty();
                if (wasEmpty) captured.clear();
                if (fromAxis) heldAxes.add(tok);
                else heldKeys.add(tok);
                if (captured.size() < 2) {
                    captured.add(tok);
                    chosen[0] = joinTokens(captured);
                }
                updateLiveUi.run();
            }

            private void onTokenUp(String tok, boolean fromAxis) {
                if (committed[0] || tok == null || tok.isEmpty()) return;
                boolean removed = fromAxis ? heldAxes.remove(tok) : heldKeys.remove(tok);
                if (!removed) return;
                if (heldKeys.isEmpty() && heldAxes.isEmpty() && !captured.isEmpty()) {
                    commitCapture.run();
                }
            }

            private void updateAxisState(boolean on, boolean off, String tok, MotionEvent ev) {
                boolean wasHeld = heldAxes.contains(tok);
                if (!wasHeld && on) {
                    onTokenDown(tok, true, ev);
                } else if (wasHeld && off) {
                    onTokenUp(tok, true);
                }
            }

            @Override
            public boolean onKey(KeyEvent event) {
                int keyCode = event.getKeyCode();
                if (isSystemIgnoredKey(keyCode)) return false;

                boolean fromPad = isFromPhysicalGamepad(event);
                boolean fromHw = fromPad || (event.getDeviceId() > 0 && event.getDeviceId() != KeyCharacterMap.VIRTUAL_KEYBOARD);
                // Let phone Back button / swipe-back gesture close the dialog normally,
                // while physical gamepad Back/View button maps to SELECT!
                if (keyCode == KeyEvent.KEYCODE_BACK && !fromPad) return false;

                String tok = keyCodeToToken(keyCode, swapAbxy, fromPad, fromHw);
                if (tok == null) return false;

                int act = event.getAction();
                if (act == KeyEvent.ACTION_DOWN) {
                    if (event.getRepeatCount() == 0) {
                        onTokenDown(tok, false, event);
                    }
                    return true;
                } else if (act == KeyEvent.ACTION_UP) {
                    onTokenUp(tok, false);
                    return true;
                }
                return true;
            }

            @Override
            public boolean onGenericMotion(MotionEvent e) {
                int src = e.getSource();
                if ((src & InputDevice.SOURCE_CLASS_JOYSTICK) == 0
                        && (src & InputDevice.SOURCE_JOYSTICK) == 0
                        && (src & InputDevice.SOURCE_GAMEPAD) == 0) {
                    return false;
                }
                float lt = Math.max(e.getAxisValue(MotionEvent.AXIS_LTRIGGER), e.getAxisValue(MotionEvent.AXIS_BRAKE));
                float rt = Math.max(e.getAxisValue(MotionEvent.AXIS_RTRIGGER), e.getAxisValue(MotionEvent.AXIS_GAS));
                float hx = e.getAxisValue(MotionEvent.AXIS_HAT_X);
                float hy = e.getAxisValue(MotionEvent.AXIS_HAT_Y);

                // Crisp hysteresis so noisy analog triggers never double-fire or get stuck.
                updateAxisState(lt > 0.55f, lt < 0.25f, "L2", e);
                updateAxisState(rt > 0.55f, rt < 0.25f, "R2", e);
                updateAxisState(hx < -0.60f, hx > -0.25f, "LEFT", e);
                updateAxisState(hx > 0.60f, hx < 0.25f, "RIGHT", e);
                updateAxisState(hy < -0.60f, hy > -0.25f, "UP", e);
                updateAxisState(hy > 0.60f, hy < 0.25f, "DOWN", e);
                return true;
            }
        };

        final CaptureDialog dlg = new CaptureDialog(host, interceptor);
        dlgRef[0] = dlg;
        dlg.setTitle(actionTitle(action, macroSummary, frameStep, es));
        dlg.setView(root);
        dlg.setButton(DialogInterface.BUTTON_POSITIVE, es ? "Elegir manual…" : "Presets…",
                new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface dialog, int which) {
                        if (!chosen[0].isEmpty()) {
                            commitCapture.run();
                        } else {
                            showManualPresetsDialog(host, action, macroSummary, frameStep, binds, es, onSaved);
                        }
                    }
                });
        if (existing != null && !existing.isEmpty()) {
            dlg.setButton(DialogInterface.BUTTON_NEUTRAL, es ? "Quitar" : "Unbind",
                    new DialogInterface.OnClickListener() {
                        @Override
                        public void onClick(DialogInterface dialog, int which) {
                            binds.remove(action);
                            onSaved.run();
                        }
                    });
        }
        dlg.setButton(DialogInterface.BUTTON_NEGATIVE, es ? "Cancelar" : "Cancel",
                (DialogInterface.OnClickListener) null);

        dlg.show();
        Window w = dlg.getWindow();
        if (w != null) {
            w.clearFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE
                    | WindowManager.LayoutParams.FLAG_ALT_FOCUSABLE_IM);
        }
    }

    private static void showManualPresetsDialog(final Activity host, final String action, String macroSummary,
                                                int frameStep, final Map<String, String> binds,
                                                final boolean es, final Runnable onSaved) {
        final float d = host.getResources().getDisplayMetrics().density;
        final int pad = Math.round(14 * d);

        ScrollView scroll = new ScrollView(host);
        LinearLayout grid = new LinearLayout(host);
        grid.setOrientation(LinearLayout.VERTICAL);
        grid.setPadding(pad, Math.round(10 * d), pad, Math.round(10 * d));

        final AlertDialog[] dlgRef = {null};
        for (int rowStart = 0; rowStart < QUICK_BINDS.length; rowStart += 4) {
            LinearLayout row = new LinearLayout(host);
            row.setOrientation(LinearLayout.HORIZONTAL);
            for (int k = rowStart; k < Math.min(rowStart + 4, QUICK_BINDS.length); k++) {
                final String preset = QUICK_BINDS[k];
                Button b = new Button(host);
                b.setText(preset);
                b.setAllCaps(false);
                b.setTextSize(11);
                b.setPadding(Math.round(4 * d), 0, Math.round(4 * d), 0);
                b.setMinWidth(0);
                b.setMinimumWidth(0);
                b.setOnClickListener(new View.OnClickListener() {
                    @Override
                    public void onClick(View v) {
                        assignBindDedup(binds, action, preset);
                        if (dlgRef[0] != null) dlgRef[0].dismiss();
                        Toast.makeText(host, shortActionName(action, es) + " → [" + preset + "]",
                                Toast.LENGTH_SHORT).show();
                        onSaved.run();
                    }
                });
                LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, Math.round(38 * d), 1);
                lp.rightMargin = Math.round(3 * d);
                lp.bottomMargin = Math.round(4 * d);
                row.addView(b, lp);
            }
            grid.addView(row);
        }
        scroll.addView(grid);

        AlertDialog dlg = new AlertDialog.Builder(host)
                .setTitle((es ? "Preajustes · " : "Presets · ") + actionTitle(action, macroSummary, frameStep, es))
                .setView(scroll)
                .setNegativeButton(es ? "Volver" : "Back", null)
                .create();
        dlgRef[0] = dlg;
        dlg.show();
    }

    private static String assignBindDedup(Map<String, String> binds, String targetAction, String newValue) {
        String removedFrom = null;
        for (Map.Entry<String, String> e : binds.entrySet()) {
            if (!e.getKey().equals(targetAction) && newValue.equalsIgnoreCase(e.getValue())) {
                removedFrom = e.getKey();
                break;
            }
        }
        if (removedFrom != null) binds.remove(removedFrom);
        binds.put(targetAction, newValue);
        return removedFrom;
    }

    private static GradientDrawable boxBg(int fillColor, int strokeColor, int strokePx, float radiusPx) {
        GradientDrawable gd = new GradientDrawable();
        gd.setColor(fillColor);
        gd.setCornerRadius(radiusPx);
        if (strokePx > 0) gd.setStroke(strokePx, strokeColor);
        return gd;
    }

    private static String connectedGamepadName() {
        int[] ids = InputDevice.getDeviceIds();
        if (ids == null) return null;
        for (int id : ids) {
            InputDevice dev = InputDevice.getDevice(id);
            if (dev == null || dev.isVirtual()) continue;
            int src = dev.getSources();
            if ((src & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                    || (src & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK) {
                String name = dev.getName();
                return (name != null && !name.trim().isEmpty()) ? name.trim() : "Gamepad";
            }
        }
        return null;
    }

    private static boolean isFromPhysicalGamepad(KeyEvent event) {
        int src = event.getSource();
        if ((src & (InputDevice.SOURCE_GAMEPAD | InputDevice.SOURCE_JOYSTICK)) != 0) return true;
        if (event.getDeviceId() <= 0 || event.getDeviceId() == KeyCharacterMap.VIRTUAL_KEYBOARD) return false;
        InputDevice dev = event.getDevice();
        if (dev == null || dev.isVirtual()) return false;
        int dsrc = dev.getSources();
        return (dsrc & (InputDevice.SOURCE_GAMEPAD | InputDevice.SOURCE_JOYSTICK)) != 0;
    }

    private static boolean isSystemIgnoredKey(int keyCode) {
        switch (keyCode) {
            case KeyEvent.KEYCODE_UNKNOWN:
            case KeyEvent.KEYCODE_VOLUME_UP:
            case KeyEvent.KEYCODE_VOLUME_DOWN:
            case KeyEvent.KEYCODE_VOLUME_MUTE:
            case KeyEvent.KEYCODE_POWER:
            case KeyEvent.KEYCODE_HOME:
            case KeyEvent.KEYCODE_APP_SWITCH:
            case KeyEvent.KEYCODE_BRIGHTNESS_DOWN:
            case KeyEvent.KEYCODE_BRIGHTNESS_UP:
            case KeyEvent.KEYCODE_SLEEP:
            case KeyEvent.KEYCODE_WAKEUP:
                return true;
            default:
                return false;
        }
    }

    private static String joinTokens(Set<String> tokens) {
        StringBuilder sb = new StringBuilder();
        for (String t : tokens) {
            if (sb.length() > 0) sb.append('+');
            sb.append(t);
        }
        return sb.toString();
    }

    private static String keyCodeToToken(int keyCode, boolean swapAbxy, boolean fromPad, boolean fromHw) {
        if (swapAbxy) {
            switch (keyCode) {
                case KeyEvent.KEYCODE_BUTTON_A:
                case KeyEvent.KEYCODE_BUTTON_3: return "A";
                case KeyEvent.KEYCODE_BUTTON_B:
                case KeyEvent.KEYCODE_BUTTON_2: return "B";
                case KeyEvent.KEYCODE_BUTTON_X:
                case KeyEvent.KEYCODE_BUTTON_4: return "X";
                case KeyEvent.KEYCODE_BUTTON_Y:
                case KeyEvent.KEYCODE_BUTTON_1: return "Y";
                default: break;
            }
        } else {
            switch (keyCode) {
                case KeyEvent.KEYCODE_BUTTON_A:
                case KeyEvent.KEYCODE_BUTTON_3: return "B";
                case KeyEvent.KEYCODE_BUTTON_B:
                case KeyEvent.KEYCODE_BUTTON_2: return "A";
                case KeyEvent.KEYCODE_BUTTON_X:
                case KeyEvent.KEYCODE_BUTTON_4: return "Y";
                case KeyEvent.KEYCODE_BUTTON_Y:
                case KeyEvent.KEYCODE_BUTTON_1: return "X";
                default: break;
            }
        }
        switch (keyCode) {
            case KeyEvent.KEYCODE_BUTTON_L1:
            case KeyEvent.KEYCODE_BUTTON_7: return "L1";
            case KeyEvent.KEYCODE_BUTTON_R1:
            case KeyEvent.KEYCODE_BUTTON_8: return "R1";
            case KeyEvent.KEYCODE_BUTTON_L2:
            case KeyEvent.KEYCODE_BUTTON_5:
            case KeyEvent.KEYCODE_BUTTON_C: return "L2";
            case KeyEvent.KEYCODE_BUTTON_R2:
            case KeyEvent.KEYCODE_BUTTON_6:
            case KeyEvent.KEYCODE_BUTTON_Z: return "R2";
            case KeyEvent.KEYCODE_BUTTON_THUMBL:
            case KeyEvent.KEYCODE_BUTTON_11: return "L3";
            case KeyEvent.KEYCODE_BUTTON_THUMBR:
            case KeyEvent.KEYCODE_BUTTON_12: return "R3";
            case KeyEvent.KEYCODE_BUTTON_SELECT:
            case KeyEvent.KEYCODE_BUTTON_9: return "SELECT";
            case KeyEvent.KEYCODE_BACK: return fromPad ? "SELECT" : null;
            case KeyEvent.KEYCODE_BUTTON_START:
            case KeyEvent.KEYCODE_BUTTON_10: return "START";
            case KeyEvent.KEYCODE_BUTTON_MODE: return "MODE";
            case KeyEvent.KEYCODE_BUTTON_13: return "B13";
            case KeyEvent.KEYCODE_BUTTON_14: return "B14";
            case KeyEvent.KEYCODE_BUTTON_15: return "B15";
            case KeyEvent.KEYCODE_BUTTON_16: return "B16";
            case KeyEvent.KEYCODE_DPAD_UP: return "UP";
            case KeyEvent.KEYCODE_DPAD_DOWN: return "DOWN";
            case KeyEvent.KEYCODE_DPAD_LEFT: return "LEFT";
            case KeyEvent.KEYCODE_DPAD_RIGHT: return "RIGHT";
            default:
                // Support any extra physical controller / handheld button (back paddles, Share/Capture, M1/M2, etc.).
                if (fromHw && keyCode > 0 && keyCode != KeyEvent.KEYCODE_MENU) {
                    return "KEY_" + keyCode;
                }
                return null;
        }
    }

    private static String formatBindForDisplay(String raw) {
        if (raw == null || raw.isEmpty()) return "";
        String[] parts = raw.split("\\+");
        StringBuilder sb = new StringBuilder();
        for (String p : parts) {
            if (sb.length() > 0) sb.append('+');
            String tok = p.trim().toUpperCase(Locale.US);
            if (tok.startsWith("KEY_") && tok.length() > 4) {
                try {
                    int kc = Integer.parseInt(tok.substring(4));
                    String name = KeyEvent.keyCodeToString(kc);
                    if (name != null && name.startsWith("KEYCODE_")) {
                        name = name.substring("KEYCODE_".length());
                    }
                    sb.append(name != null && !name.isEmpty() ? name : tok);
                } catch (Exception ignored) {
                    sb.append(tok);
                }
            } else {
                sb.append(tok);
            }
        }
        return sb.toString();
    }

    private static String shortActionName(String act, boolean es) {
        if ("REPLAY".equals(act)) return "Instant Replay";
        if ("FSTEP".equals(act)) return "F+";
        if ("FREW".equals(act)) return "F-";
        if ("PAUSE".equals(act)) return es ? "Pausa" : "Pause";
        if ("SLOW".equals(act)) return "SLOW";
        if ("MENU".equals(act)) return es ? "Menú" : "Menu";
        return act;
    }

    private static String actionTitle(String act, String macroDesc, int frameStep, boolean es) {
        if ("REPLAY".equals(act)) {
            return es ? "🎬 Instant Replay (abrir estudio)" : "🎬 Instant Replay (open studio)";
        }
        if ("FSTEP".equals(act)) {
            return es
                    ? ("F+ (+" + frameStep + "f / mant. 1s: jugar)")
                    : ("F+ (+" + frameStep + "f / hold 1s: play)");
        }
        if ("FREW".equals(act)) {
            return es
                    ? ("F- (-" + frameStep + "f / mant. 1s: jugar)")
                    : ("F- (-" + frameStep + "f / hold 1s: play)");
        }
        if ("PAUSE".equals(act)) return es ? "Pausar / Reanudar cuadro" : "Pause / Resume Frame";
        if ("SLOW".equals(act)) return es ? "Cámara lenta (SLOW)" : "Slow-Motion (SLOW)";
        if ("MENU".equals(act)) return es ? "Abrir menú lateral" : "Open In-Game Sidebar";
        if (macroDesc != null && !macroDesc.isEmpty()) return "Macro " + act + " " + macroDesc;
        return "Macro " + act + (es ? " (vacío)" : " (empty)");
    }

    private static Map<String, String> parseBinds(String raw) {
        Map<String, String> out = new LinkedHashMap<>();
        if (raw == null || raw.isEmpty()) return out;
        for (String item : raw.split(";")) {
            int c = item.indexOf(':');
            if (c <= 0) continue;
            String k = item.substring(0, c).trim().toUpperCase(Locale.US);
            String v = item.substring(c + 1).trim().toUpperCase(Locale.US);
            if (!k.isEmpty() && !v.isEmpty()) out.put(k, v);
        }
        return out;
    }

    private static Map<String, String> parseMacroSummaries(String raw) {
        Map<String, String> out = new LinkedHashMap<>();
        if (raw == null || raw.isEmpty()) return out;
        for (String item : raw.split(";")) {
            String[] p = item.split(":", 4);
            if (p.length < 4) continue;
            String slot = p[0].trim().toUpperCase(Locale.US);
            out.put(slot, "[" + p[1].trim() + "] " + p[2].trim() + ":" + p[3].trim());
        }
        return out;
    }

    private static void saveBinds(File cfgFile, Map<String, String> binds) {
        if (!Launcher.dataDir().exists()) Launcher.dataDir().mkdirs();
        Map<String, String> config = Launcher.readConfig(cfgFile);
        StringBuilder sb = new StringBuilder();
        for (String act : ACTIONS) {
            String val = binds.get(act);
            if (val == null || val.isEmpty()) continue;
            if (sb.length() > 0) sb.append(';');
            sb.append(act).append(':').append(val);
        }
        if (sb.length() == 0) config.remove("NX_GAMEPAD_BINDS");
        else config.put("NX_GAMEPAD_BINDS", sb.toString());
        Launcher.writeConfig(cfgFile, config);
    }
}
