package io.github.bbtagrecomp;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.DialogInterface;
import android.graphics.Color;
import android.graphics.Typeface;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;

/**
 * Interactive physical gamepad/controller mapper for in-game hotkeys (Menu, Slow-Motion, Pause Frame,
 * Frame Forward +1, Visual Rewind -1) and custom fighting macros (M1..M6).
 * Captures live controller button presses (including 2-button combos and analog L2/R2 triggers) or quick presets,
 * persisting NX_GAMEPAD_BINDS to config.txt.
 */
public final class GamepadBindingsDialog {
    private static final String[] ACTIONS = {
            "MENU", "SLOW", "FSTEP", "FREW",
            "M1", "M2", "M3", "M4", "M5", "M6"
    };

    private static final String[] QUICK_BINDS = {
            "L3", "R3", "L3+R3", "MODE",
            "L2", "R2", "L1", "R1",
            "SELECT", "SELECT+L1", "SELECT+R1", "SELECT+L2", "SELECT+R2", "SELECT+START"
    };

    private GamepadBindingsDialog() {}

    public static void show(final Activity host, final Runnable onChanged) {
        final boolean es = Locale.getDefault().getLanguage().equals("es");
        final File cfgFile = new File(Launcher.dataDir(), "config.txt");
        final Map<String, String> config = Launcher.readConfig(cfgFile);
        final Map<String, String> binds = parseBinds(config.get("NX_GAMEPAD_BINDS"));
        final Map<String, String> macroInfo = parseMacroSummaries(config.get("NX_TOUCH_MACROS"));
        final boolean swapAbxy = "1".equals(config.get("NX_GAMEPAD_LAYOUT"));

        String[] items = new String[ACTIONS.length];
        for (int i = 0; i < ACTIONS.length; i++) {
            String act = ACTIONS[i];
            String cur = binds.get(act);
            String curLabel = (cur == null || cur.isEmpty())
                    ? (es ? "(sin asignar)" : "(unbound)")
                    : ("[" + cur + "]");
            items[i] = actionTitle(act, macroInfo.get(act), es) + "  —  " + curLabel;
        }

        new AlertDialog.Builder(host)
                .setTitle(es ? "Controles físicos: atajos y macros" : "Physical Gamepad: Hotkeys & Macros")
                .setItems(items, new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface d, int which) {
                        showBindCaptureDialog(host, ACTIONS[which], macroInfo.get(ACTIONS[which]),
                                binds, swapAbxy, es, new Runnable() {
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

    private static void showBindCaptureDialog(final Activity host, final String action, String macroSummary,
                                              final Map<String, String> binds, final boolean swapAbxy,
                                              final boolean es, final Runnable onSaved) {
        final float density = host.getResources().getDisplayMetrics().density;
        final int pad = Math.round(14 * density);

        LinearLayout root = new LinearLayout(host);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(pad, Math.round(10 * density), pad, Math.round(6 * density));
        root.setFocusable(true);
        root.setFocusableInTouchMode(true);

        TextView hint = new TextView(host);
        hint.setText(es
                ? "Pulsa un botón (o mantén 2 botones juntos) en tu mando físico, o elige un acceso rápido abajo:"
                : "Press any button (or hold 2 buttons together) on your physical controller, or pick a quick preset below:");
        hint.setTextSize(13);
        root.addView(hint);

        final TextView livePreview = new TextView(host);
        String existing = binds.get(action);
        livePreview.setText(existing == null || existing.isEmpty()
                ? (es ? "Esperando botón del mando…" : "Waiting for controller input…")
                : (es ? "Actual: " : "Current: ") + existing);
        livePreview.setTextColor(Color.rgb(56, 182, 255));
        livePreview.setTextSize(16);
        livePreview.setTypeface(Typeface.DEFAULT_BOLD);
        livePreview.setPadding(0, Math.round(10 * density), 0, Math.round(10 * density));
        root.addView(livePreview);

        final Set<String> held = new LinkedHashSet<>();
        final Set<String> captured = new LinkedHashSet<>();
        final String[] chosen = {existing == null ? "" : existing};

        TextView quickTitle = new TextView(host);
        quickTitle.setText(es ? "Preajustes rápidos:" : "Quick presets:");
        quickTitle.setTextSize(12);
        quickTitle.setPadding(0, Math.round(4 * density), 0, Math.round(4 * density));
        root.addView(quickTitle);

        ScrollView scroll = new ScrollView(host);
        LinearLayout grid = new LinearLayout(host);
        grid.setOrientation(LinearLayout.VERTICAL);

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
                b.setPadding(Math.round(4 * density), 0, Math.round(4 * density), 0);
                b.setMinWidth(0);
                b.setMinimumWidth(0);
                b.setOnClickListener(new View.OnClickListener() {
                    @Override
                    public void onClick(View v) {
                        binds.put(action, preset);
                        if (dlgRef[0] != null) dlgRef[0].dismiss();
                        onSaved.run();
                    }
                });
                LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, Math.round(36 * density), 1);
                lp.rightMargin = Math.round(3 * density);
                lp.bottomMargin = Math.round(3 * density);
                row.addView(b, lp);
            }
            grid.addView(row);
        }
        scroll.addView(grid);
        root.addView(scroll, new LinearLayout.LayoutParams(-1, Math.round(135 * density)));

        // Capture analog L2/R2 triggers & hat axes while the dialog is focused.
        root.setOnGenericMotionListener(new View.OnGenericMotionListener() {
            @Override
            public boolean onGenericMotion(View v, MotionEvent e) {
                if ((e.getSource() & InputDevice.SOURCE_JOYSTICK) != InputDevice.SOURCE_JOYSTICK) return false;
                boolean l2 = e.getAxisValue(MotionEvent.AXIS_LTRIGGER) > 0.5f || e.getAxisValue(MotionEvent.AXIS_BRAKE) > 0.5f;
                boolean r2 = e.getAxisValue(MotionEvent.AXIS_RTRIGGER) > 0.5f || e.getAxisValue(MotionEvent.AXIS_GAS) > 0.5f;
                updateAxisToken(l2, "L2", held, captured, chosen, livePreview, es);
                updateAxisToken(r2, "R2", held, captured, chosen, livePreview, es);
                return l2 || r2;
            }
        });

        AlertDialog dlg = new AlertDialog.Builder(host)
                .setTitle(actionTitle(action, macroSummary, es))
                .setView(root)
                .setPositiveButton(es ? "Guardar" : "Apply", new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface d, int w) {
                        if (chosen[0] == null || chosen[0].isEmpty()) binds.remove(action);
                        else binds.put(action, chosen[0]);
                        onSaved.run();
                    }
                })
                .setNeutralButton(es ? "Quitar" : "Unbind", new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface d, int w) {
                        binds.remove(action);
                        onSaved.run();
                    }
                })
                .setNegativeButton(es ? "Cancelar" : "Cancel", null)
                .create();
        dlgRef[0] = dlg;

        dlg.setOnKeyListener(new DialogInterface.OnKeyListener() {
            @Override
            public boolean onKey(DialogInterface dialog, int keyCode, KeyEvent event) {
                if (keyCode == KeyEvent.KEYCODE_BACK && (event.getSource() & InputDevice.SOURCE_GAMEPAD) == 0) {
                    return false;
                }
                String tok = keyCodeToToken(keyCode, swapAbxy);
                if (tok == null) return false;
                if (event.getAction() == KeyEvent.ACTION_DOWN) {
                    if (held.isEmpty()) captured.clear();
                    held.add(tok);
                    if (captured.size() < 2) captured.add(tok);
                    chosen[0] = joinTokens(captured);
                    livePreview.setText((es ? "Capturado: " : "Captured: ") + chosen[0]);
                    return true;
                } else if (event.getAction() == KeyEvent.ACTION_UP) {
                    held.remove(tok);
                    if (held.isEmpty() && !captured.isEmpty()) {
                        binds.put(action, chosen[0]);
                        dialog.dismiss();
                        onSaved.run();
                    }
                    return true;
                }
                return true;
            }
        });
        dlg.show();
        root.requestFocus();
    }

    private static void updateAxisToken(boolean pressed, String tok, Set<String> held, Set<String> captured,
                                        String[] chosen, TextView preview, boolean es) {
        if (pressed) {
            if (held.isEmpty()) captured.clear();
            if (held.add(tok) && captured.size() < 2) {
                captured.add(tok);
                chosen[0] = joinTokens(captured);
                preview.setText((es ? "Capturado: " : "Captured: ") + chosen[0]);
            }
        } else {
            held.remove(tok);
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

    private static String keyCodeToToken(int keyCode, boolean swapAbxy) {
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
            case KeyEvent.KEYCODE_BUTTON_START:
            case KeyEvent.KEYCODE_BUTTON_10: return "START";
            case KeyEvent.KEYCODE_BUTTON_MODE: return "MODE";
            case KeyEvent.KEYCODE_DPAD_UP: return "UP";
            case KeyEvent.KEYCODE_DPAD_DOWN: return "DOWN";
            case KeyEvent.KEYCODE_DPAD_LEFT: return "LEFT";
            case KeyEvent.KEYCODE_DPAD_RIGHT: return "RIGHT";
            default: return null;
        }
    }

    private static String actionTitle(String act, String macroDesc, boolean es) {
        if ("MENU".equals(act)) return es ? "Abrir menú lateral" : "Open In-Game Sidebar";
        if ("SLOW".equals(act)) return es ? "Cámara lenta (SLOW)" : "Slow-Motion (SLOW)";
        if ("FSTEP".equals(act)) return es ? "F+ (tocar: +1 / mant. 1s: jugar)" : "F+ (tap: +1 / hold 1s: play)";
        if ("FREW".equals(act)) return es ? "F- (tocar: -1 / mant. 1s: jugar)" : "F- (tap: -1 / hold 1s: play)";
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
