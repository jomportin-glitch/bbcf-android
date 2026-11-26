package io.github.avatarrecomp;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.DialogInterface;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.DashPathEffect;
import android.graphics.Paint;
import android.graphics.Typeface;
import android.text.InputFilter;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.widget.Button;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/**
 * Reusable fighting-game touchscreen layout editor for Avatar Legends: The Fighting Game.
 * Works both inside the standalone ControlsEditor activity (from Launcher) and as a live translucent overlay
 * directly over the running game inside GameActivity.
 */
public class ControlsEditorPanel extends FrameLayout {
    // Standard indices 0..17 match runtime/src/touch_layout.cpp (including L3/R3/STICK/RSTICK);
    // 18 = SLOW; 19..20 = FREW/FSTEP; 21 = REPLAY; 22..27 = M1..M6.
    static final String[] NAMES = {
            "A", "B", "X", "Y", "R", "ZR", "L", "ZL", "MINUS", "PLUS",
            "UP", "DOWN", "LEFT", "RIGHT",
            "L3", "R3",
            "STICK", "RSTICK",
            "SLOW",
            "FREW", "FSTEP",
            "REPLAY",
            "M1", "M2", "M3", "M4", "M5", "M6"
    };
    static final String[] LABELS_SWITCH = {
            "A", "B", "X", "Y", "R", "ZR", "L", "ZL", "-", "+",
            "▲", "▼", "◀", "▶",
            "L3", "R3",
            "L-Stick", "R-Stick",
            "SL",
            "F-", "F+",
            "RP",
            "M1", "M2", "M3", "M4", "M5", "M6"
    };
    static final String[] LABELS_AVATAR = {
            "A", "B", "X", "Y", "R", "ZR", "L", "ZL", "-", "+",
            "▲", "▼", "◀", "▶",
            "L3", "R3",
            "L-Stick", "R-Stick",
            "SL",
            "F-", "F+",
            "RP",
            "M1", "M2", "M3", "M4", "M5", "M6"
    };
    static final float[][] DEFAULTS = {
            {0.950f, 0.80f, 0.070f}, {0.855f, 0.80f, 0.070f}, {0.925f, 0.58f, 0.070f}, {0.830f, 0.58f, 0.070f},
            {0.735f, 0.58f, 0.060f}, {0.760f, 0.80f, 0.060f}, {0.055f, 0.08f, 0.052f}, {0.055f, 0.24f, 0.052f},
            {0.440f, 0.07f, 0.045f}, {0.560f, 0.07f, 0.045f},
            {0.135f, 0.31f, 0.048f}, {0.135f, 0.49f, 0.048f}, {0.085f, 0.40f, 0.048f}, {0.185f, 0.40f, 0.048f},
            {0.290f, 0.84f, 0.048f}, {0.630f, 0.84f, 0.048f},
            {0.150f, 0.76f, 0.120f}, {0.635f, 0.76f, 0.095f},
            {0.500f, 0.175f, 0.048f},
            {0.355f, 0.175f, 0.044f}, {0.645f, 0.175f, 0.044f},
            {0.500f, 0.070f, 0.042f},
            {0.735f, 0.37f, 0.056f}, {0.835f, 0.37f, 0.056f}, {0.930f, 0.37f, 0.056f},
            {0.640f, 0.58f, 0.056f}, {0.665f, 0.80f, 0.056f}, {0.640f, 0.37f, 0.056f}
    };
    static final int[] GROUP = {
            0, 0, 0, 0, 0, 0, 3, 4, 5, 6,
            7, 7, 7, 7,
            18, 19,
            8, 20,
            9,
            10, 11,
            21,
            12, 13, 14, 15, 16, 17
    };
    static final int DPAD_FIRST = 10, DPAD_LAST = 13;
    static final int L3 = 14, R3 = 15;
    static final int STICK = 16, RSTICK = 17;
    static final int SLOW = 18;
    static final int FRAME_FIRST = 19, FRAME_LAST = 20;
    static final int FREW = 19, FSTEP = 20;
    static final int REPLAY = 21;
    static final int MACRO_FIRST = 22;
    static final int MACRO_COUNT = 6;

    static final class MacroDef {
        boolean active;
        String label = "M1";
        String type = "BTN";  // "BTN" or "SEQ"
        String spec = "Y+B";
    }

    static final class MacroPreset {
        final String nameEs, nameEn, label, type, spec;
        MacroPreset(String nameEs, String nameEn, String label, String type, String spec) {
            this.nameEs = nameEs;
            this.nameEn = nameEn;
            this.label = label;
            this.type = type;
            this.spec = spec;
        }
    }

    static final MacroPreset[] MACRO_PRESETS = {
            new MacroPreset("A+D — Reversal / Pushblock (Y+B)", "A+D — Reversal Action / Pushblock (Y+B)", "AD", "BTN", "Y+B"),
            new MacroPreset("B+C — Agarre / Distortion (X+A)", "B+C — Throw / Distortion (X+A)", "BC", "BTN", "X+A"),
            new MacroPreset("A+B — Dash instantáneo (Y+X)", "A+B — Instant Dash (Y+X)", "AB", "BTN", "Y+X"),
            new MacroPreset("D+P — Cross Burst / Combo (B+R)", "D+P — Cross Burst / Cross Combo (B+R)", "DP", "BTN", "B+R"),
            new MacroPreset("A+D+P — Resonance / Burst (Y+B+R)", "A+D+P — Resonance / Burst (Y+B+R)", "RP", "BTN", "Y+B+R"),
            new MacroPreset("A+B+C — Todos los ataques (Y+X+A)", "A+B+C — All Attacks (Y+X+A)", "3B", "BTN", "Y+X+A"),
            new MacroPreset("236 (↓↘→) Cuarto de círculo →", "236 (↓↘→) Quarter-Circle Forward →", "23", "SEQ", "236"),
            new MacroPreset("214 (↓↙←) Cuarto de círculo ←", "214 (↓↙←) Quarter-Circle Back ←", "21", "SEQ", "214"),
            new MacroPreset("236 + A — Especial ligero →", "236 + A — Light Special →", "QA", "SEQ", "236+Y"),
            new MacroPreset("236 + B — Especial fuerte →", "236 + B — Heavy Special →", "QB", "SEQ", "236+X"),
            new MacroPreset("236 + C — Especial EX →", "236 + C — EX Special →", "QC", "SEQ", "236+A"),
            new MacroPreset("236 + B+C — Distortion Super →", "236 + B+C — Distortion Super →", "S6", "SEQ", "236+X+A"),
            new MacroPreset("214 + A — Especial ligero ←", "214 + A — Light Special ←", "LA", "SEQ", "214+Y"),
            new MacroPreset("214 + B — Especial fuerte ←", "214 + B — Heavy Special ←", "LB", "SEQ", "214+X"),
            new MacroPreset("214 + C — Especial EX ←", "214 + C — EX Special ←", "LC", "SEQ", "214+A"),
            new MacroPreset("214 + B+C — Distortion Super ←", "214 + B+C — Distortion Super ←", "S4", "SEQ", "214+X+A"),
            new MacroPreset("22 + A — Doble abajo A", "22 + A — Double-Down Special A", "2A", "SEQ", "22+Y"),
            new MacroPreset("22 + B — Doble abajo B", "22 + B — Double-Down Special B", "2B", "SEQ", "22+X"),
            new MacroPreset("22 + C — Doble abajo EX", "22 + C — Double-Down EX", "2C", "SEQ", "22+A"),
            new MacroPreset("222 + B+C — Astral Heat", "222 + B+C — Astral Heat", "AH", "SEQ", "222+X+A"),
            new MacroPreset("623 (→↓↘) Dragon Punch →", "623 (→↓↘) Dragon Punch →", "D6", "SEQ", "623"),
            new MacroPreset("421 (←↓↙) Dragon Punch ←", "421 (←↓↙) Dragon Punch ←", "D4", "SEQ", "421"),
            new MacroPreset("66 (→→) Carrera adelante", "66 (→→) Forward Dash / Run", "66", "SEQ", "66"),
            new MacroPreset("44 (←←) Esquive atrás", "44 (←←) Backdash", "44", "SEQ", "44"),
    };

    static final int[] SPEED_VALUES = {75, 50, 35, 25, 15, 10};

    final Activity host;
    final boolean liveOverlay;
    final Runnable onSaved;
    final Runnable onCancelled;
    final boolean es = Locale.getDefault().getLanguage().equals("es");
    final float[][] pos = new float[NAMES.length][];
    final boolean[] vis = new boolean[NAMES.length];
    final MacroDef[] macros = new MacroDef[MACRO_COUNT];
    float sizeScale = 1f;
    boolean bbtagLabels = true;
    boolean moveGroup = false;
    int slowmoMode = 0;
    int slowmoSpeed = 50;
    boolean frameCtrlEnabled = false;
    int frameStepCount = 1;
    int stickMode = 1;
    int rstickMode = 1;
    int selected = -1;

    final EditorView view;
    final LinearLayout topPanel;
    int panelGravity = Gravity.CENTER;
    final Button moveModeBtn;
    final Button frameBtn;
    final LinearLayout inspectorBar;
    final TextView inspectorInfo;
    final Button inspectorEditBtn;
    final Button inspectorHideBtn;

    String t(String spanish, String english) { return es ? spanish : english; }

    File configFile() { return new File(Launcher.dataDir(), "config.txt"); }

    public ControlsEditorPanel(Activity host, boolean liveOverlay, Runnable onSaved, Runnable onCancelled) {
        super(host);
        this.host = host;
        this.liveOverlay = liveOverlay;
        this.onSaved = onSaved;
        this.onCancelled = onCancelled;

        for (int m = 0; m < MACRO_COUNT; m++) macros[m] = new MacroDef();

        Map<String, String> config = Launcher.readConfig(configFile());
        try {
            sizeScale = Math.max(50, Math.min(160, Integer.parseInt(config.get("NX_TOUCH_SIZE")))) / 100f;
        } catch (Exception ignored) {
        }
        bbtagLabels = !"1".equals(config.get("NX_TOUCH_LABELS"));
        try {
            if (config.containsKey("NX_SLOWMO_MODE"))
                slowmoMode = Math.max(0, Math.min(3, Integer.parseInt(config.get("NX_SLOWMO_MODE"))));
        } catch (Exception ignored) {
        }
        try {
            if (config.containsKey("NX_SLOWMO_SPEED"))
                slowmoSpeed = Math.max(5, Math.min(100, Integer.parseInt(config.get("NX_SLOWMO_SPEED"))));
        } catch (Exception ignored) {
        }
        frameCtrlEnabled = "1".equals(config.get("NX_FRAME_CTRL"));
        frameStepCount = FrameStepDialog.readStep(config);
        try {
            if (config.containsKey("NX_TOUCH_STICK_MODE"))
                stickMode = Math.max(0, Math.min(2, Integer.parseInt(config.get("NX_TOUCH_STICK_MODE"))));
        } catch (Exception ignored) {
        }
        try {
            if (config.containsKey("NX_TOUCH_RSTICK_MODE"))
                rstickMode = Math.max(0, Math.min(2, Integer.parseInt(config.get("NX_TOUCH_RSTICK_MODE"))));
        } catch (Exception ignored) {
        }

        resetDefaults("1".equals(config.get("NX_TOUCH_MIRROR")));
        parseMacros(config.get("NX_TOUCH_MACROS"));
        parseLayout(config.get("NX_TOUCH_LAYOUT"));
        vis[SLOW] = slowmoMode > 0;
        if (!frameCtrlEnabled) {
            for (int k = FRAME_FIRST; k <= FRAME_LAST; k++) vis[k] = false;
        }
        for (int m = 0; m < MACRO_COUNT; m++) {
            vis[MACRO_FIRST + m] = macros[m].active;
        }

        setBackgroundColor(liveOverlay ? Color.argb(105, 6, 12, 22) : Color.rgb(8, 16, 30));
        view = new EditorView(host);
        addView(view, new FrameLayout.LayoutParams(-1, -1));

        topPanel = new LinearLayout(host);
        topPanel.setOrientation(LinearLayout.VERTICAL);
        topPanel.setGravity(Gravity.CENTER_HORIZONTAL);
        topPanel.setPadding(dp(8), dp(6), dp(8), dp(4));

        HorizontalScrollView barScroll = new HorizontalScrollView(host);
        barScroll.setHorizontalScrollBarEnabled(false);
        LinearLayout bar = new LinearLayout(host);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setBackgroundColor(Color.argb(215, 14, 24, 42));
        bar.setPadding(dp(4), dp(4), dp(4), dp(4));

        Button presetsBtn = toolBtn(t("Preajustes", "Presets"), Color.rgb(46, 98, 168));
        moveModeBtn = toolBtn(t("Mover: 1", "Move: Single"), Color.rgb(58, 72, 96));
        Button macroBtn = toolBtn("+ Macro", Color.rgb(120, 66, 186));
        Button slowBtn = toolBtn(t("Cám. Lenta", "Slow-Mo"), Color.rgb(22, 138, 102));
        frameBtn = toolBtn(frameCtrlEnabled ? t("Cuadros: Sí", "Frame: On") : t("Cuadros: No", "Frame: Off"),
                frameCtrlEnabled ? Color.rgb(196, 124, 24) : Color.rgb(58, 72, 96));
        Button buttonsBtn = toolBtn(t("+ Botones", "+ Buttons"), Color.rgb(44, 108, 146));
        Button dockBtn = toolBtn("⇅", Color.rgb(58, 72, 96));
        Button saveBtn = toolBtn(t("Guardar", "Save"), Color.rgb(32, 136, 230));
        Button cancelBtn = toolBtn(t("Cancelar", "Cancel"), Color.rgb(110, 48, 56));

        presetsBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) { showPresetsDialog(); }
        });
        moveModeBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                moveGroup = !moveGroup;
                moveModeBtn.setText(moveGroup ? t("Mover: Grupo", "Move: Group") : t("Mover: 1", "Move: Single"));
                moveModeBtn.setBackgroundColor(moveGroup ? Color.rgb(36, 120, 152) : Color.rgb(58, 72, 96));
            }
        });
        macroBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) { showMacroManagerDialog(); }
        });
        slowBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) { showSlowMoDialog(); }
        });
        frameBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                frameCtrlEnabled = !frameCtrlEnabled;
                for (int k = FRAME_FIRST; k <= FRAME_LAST; k++) vis[k] = frameCtrlEnabled;
                if (frameCtrlEnabled) selected = FSTEP;
                else if (selected >= FRAME_FIRST && selected <= FRAME_LAST) selected = -1;
                updateFrameBtn();
                updateInspector();
                view.invalidate();
            }
        });
        buttonsBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) { showVisibilityDialog(); }
        });
        dockBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                panelGravity = (panelGravity == Gravity.CENTER)
                        ? (Gravity.TOP | Gravity.CENTER_HORIZONTAL)
                        : (panelGravity == (Gravity.TOP | Gravity.CENTER_HORIZONTAL)
                                ? (Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL)
                                : Gravity.CENTER);
                FrameLayout.LayoutParams lp = (FrameLayout.LayoutParams) topPanel.getLayoutParams();
                lp.gravity = panelGravity;
                topPanel.setLayoutParams(lp);
            }
        });
        cancelBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                if (onCancelled != null) onCancelled.run();
            }
        });
        saveBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) { saveAndClose(); }
        });

        for (Button b : new Button[] {presetsBtn, moveModeBtn, macroBtn, slowBtn, frameBtn, buttonsBtn, dockBtn, saveBtn, cancelBtn}) {
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-2, dp(36));
            lp.leftMargin = dp(3);
            lp.rightMargin = dp(3);
            bar.addView(b, lp);
        }
        barScroll.addView(bar);
        topPanel.addView(barScroll, new LinearLayout.LayoutParams(-2, -2));

        inspectorBar = new LinearLayout(host);
        inspectorBar.setOrientation(LinearLayout.HORIZONTAL);
        inspectorBar.setGravity(Gravity.CENTER_VERTICAL);
        inspectorBar.setBackgroundColor(Color.argb(215, 16, 30, 52));
        inspectorBar.setPadding(dp(8), dp(4), dp(8), dp(4));

        inspectorInfo = new TextView(host);
        inspectorInfo.setTextColor(Color.rgb(228, 238, 250));
        inspectorInfo.setTextSize(12);
        inspectorInfo.setPadding(dp(4), 0, dp(8), 0);
        inspectorBar.addView(inspectorInfo);

        Button sizeDown = smallBtn("−", Color.rgb(62, 78, 102));
        Button sizeUp = smallBtn("+", Color.rgb(62, 78, 102));
        inspectorEditBtn = smallBtn(t("Editar", "Edit"), Color.rgb(120, 66, 186));
        inspectorHideBtn = smallBtn(t("Ocultar", "Hide"), Color.rgb(140, 56, 62));

        sizeDown.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) { resizeSelected(-0.005f); }
        });
        sizeUp.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) { resizeSelected(0.005f); }
        });
        inspectorEditBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                if (selected == SLOW) showSlowMoDialog();
                else if (selected == FREW || selected == FSTEP) showFrameStepPicker();
                else if (selected == STICK) showStickModeDialog(false);
                else if (selected == RSTICK) showStickModeDialog(true);
                else if (selected >= MACRO_FIRST) showMacroConfigDialog(selected - MACRO_FIRST);
            }
        });
        inspectorHideBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                if (selected < 0) return;
                if (selected == SLOW) {
                    slowmoMode = 0;
                    vis[SLOW] = false;
                } else if (selected >= MACRO_FIRST) {
                    macros[selected - MACRO_FIRST].active = false;
                    vis[selected] = false;
                } else if (moveGroup && selected >= DPAD_FIRST && selected <= DPAD_LAST) {
                    for (int k = DPAD_FIRST; k <= DPAD_LAST; k++) vis[k] = false;
                } else {
                    vis[selected] = false;
                    if (selected >= FRAME_FIRST && selected <= FRAME_LAST) {
                        boolean anyFrame = vis[FREW] || vis[FSTEP];
                        if (!anyFrame) {
                            frameCtrlEnabled = false;
                            updateFrameBtn();
                        }
                    }
                }
                selected = -1;
                updateInspector();
                view.invalidate();
            }
        });

        for (Button b : new Button[] {sizeDown, sizeUp, inspectorEditBtn, inspectorHideBtn}) {
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-2, dp(32));
            lp.leftMargin = dp(3);
            lp.rightMargin = dp(3);
            inspectorBar.addView(b, lp);
        }
        LinearLayout.LayoutParams ilp = new LinearLayout.LayoutParams(-2, -2);
        ilp.topMargin = dp(4);
        topPanel.addView(inspectorBar, ilp);

        FrameLayout.LayoutParams tlp = new FrameLayout.LayoutParams(-2, -2, panelGravity);
        addView(topPanel, tlp);

        updateInspector();
    }

    void updateFrameBtn() {
        frameBtn.setText(frameCtrlEnabled ? t("Cuadros: Sí", "Frame: On") : t("Cuadros: No", "Frame: Off"));
        frameBtn.setBackgroundColor(frameCtrlEnabled ? Color.rgb(196, 124, 24) : Color.rgb(58, 72, 96));
    }

    Button toolBtn(String text, int color) {
        Button b = new Button(host);
        b.setText(text);
        b.setAllCaps(false);
        b.setTextColor(Color.WHITE);
        b.setTextSize(12);
        b.setBackgroundColor(color);
        b.setPadding(dp(10), 0, dp(10), 0);
        b.setMinWidth(0);
        b.setMinimumWidth(0);
        b.setMinHeight(0);
        b.setMinimumHeight(0);
        return b;
    }

    Button smallBtn(String text, int color) {
        Button b = toolBtn(text, color);
        b.setPadding(dp(10), 0, dp(10), 0);
        return b;
    }

    void resetDefaults(boolean mirrored) {
        for (int i = 0; i < NAMES.length; i++) {
            pos[i] = DEFAULTS[i].clone();
            vis[i] = (i < L3) || (i == STICK);
        }
        vis[SLOW] = slowmoMode > 0;
        for (int k = FRAME_FIRST; k <= FRAME_LAST; k++) vis[k] = frameCtrlEnabled;
        for (int m = 0; m < MACRO_COUNT; m++) {
            macros[m].active = false;
            vis[MACRO_FIRST + m] = false;
        }
        if (mirrored) {
            pos[STICK][0] = 1f - pos[STICK][0];
            pos[RSTICK][0] = 1f - pos[RSTICK][0];
        }
    }

    void applyPreset(int presetIdx) {
        boolean mirrored = "1".equals(Launcher.readConfig(configFile()).get("NX_TOUCH_MIRROR"));
        resetDefaults(mirrored);
        if (presetIdx == 0) {
            vis[STICK] = false;
            pos[10] = new float[] {0.145f, 0.56f, 0.062f};
            pos[11] = new float[] {0.145f, 0.82f, 0.062f};
            pos[12] = new float[] {0.075f, 0.69f, 0.062f};
            pos[13] = new float[] {0.215f, 0.69f, 0.062f};
            pos[3] = new float[] {0.790f, 0.60f, 0.074f};
            pos[2] = new float[] {0.885f, 0.56f, 0.074f};
            pos[0] = new float[] {0.945f, 0.76f, 0.074f};
            pos[1] = new float[] {0.845f, 0.80f, 0.074f};
            pos[4] = new float[] {0.740f, 0.80f, 0.066f};
            vis[5] = false;
            setMacro(0, "AD", "BTN", "Y+B", 0.720f, 0.39f, 0.058f);
            setMacro(1, "BC", "BTN", "X+A", 0.820f, 0.36f, 0.058f);
            setMacro(2, "AB", "BTN", "Y+X", 0.920f, 0.36f, 0.058f);
            setMacro(3, "DP", "BTN", "B+R", 0.635f, 0.62f, 0.056f);
        } else if (presetIdx == 1) {
            vis[STICK] = false;
            pos[10] = new float[] {0.145f, 0.56f, 0.060f};
            pos[11] = new float[] {0.145f, 0.82f, 0.060f};
            pos[12] = new float[] {0.075f, 0.69f, 0.060f};
            pos[13] = new float[] {0.215f, 0.69f, 0.060f};
            pos[3] = new float[] {0.790f, 0.60f, 0.072f};
            pos[2] = new float[] {0.885f, 0.56f, 0.072f};
            pos[0] = new float[] {0.945f, 0.76f, 0.072f};
            pos[1] = new float[] {0.845f, 0.80f, 0.072f};
            pos[4] = new float[] {0.740f, 0.80f, 0.064f};
            vis[5] = false;
            setMacro(0, "AD", "BTN", "Y+B", 0.640f, 0.60f, 0.056f);
            setMacro(1, "BC", "BTN", "X+A", 0.640f, 0.80f, 0.056f);
            setMacro(2, "23", "SEQ", "236", 0.720f, 0.37f, 0.056f);
            setMacro(3, "21", "SEQ", "214", 0.820f, 0.37f, 0.056f);
            setMacro(4, "S6", "SEQ", "236+X+A", 0.920f, 0.37f, 0.056f);
            setMacro(5, "66", "SEQ", "66", 0.250f, 0.42f, 0.054f);
        } else if (presetIdx == 2) {
            for (int k = DPAD_FIRST; k <= DPAD_LAST; k++) vis[k] = false;
            vis[STICK] = true;
            pos[STICK] = new float[] {0.155f, 0.70f, 0.145f};
            stickMode = 0;
            pos[3] = new float[] {0.790f, 0.60f, 0.074f};
            pos[2] = new float[] {0.885f, 0.56f, 0.074f};
            pos[0] = new float[] {0.945f, 0.76f, 0.074f};
            pos[1] = new float[] {0.845f, 0.80f, 0.074f};
            pos[4] = new float[] {0.740f, 0.80f, 0.066f};
            vis[5] = false;
            setMacro(0, "AD", "BTN", "Y+B", 0.720f, 0.39f, 0.058f);
            setMacro(1, "BC", "BTN", "X+A", 0.820f, 0.36f, 0.058f);
            setMacro(2, "AB", "BTN", "Y+X", 0.920f, 0.36f, 0.058f);
        } else if (presetIdx == 3) {
            stickMode = 1;
            setMacro(0, "AD", "BTN", "Y+B", 0.735f, 0.37f, 0.056f);
            setMacro(1, "BC", "BTN", "X+A", 0.835f, 0.37f, 0.056f);
            setMacro(2, "AB", "BTN", "Y+X", 0.930f, 0.37f, 0.056f);
        } else if (presetIdx == 4) {
            // Full Nintendo Switch Controller: all 16 buttons + Left & Right Sticks cleanly placed.
            stickMode = 1;
            vis[L3] = true;
            vis[R3] = true;
            vis[STICK] = true;
            vis[RSTICK] = true;
            pos[0] = new float[] {0.945f, 0.64f, 0.064f};  // A
            pos[1] = new float[] {0.880f, 0.78f, 0.064f};  // B
            pos[2] = new float[] {0.880f, 0.50f, 0.064f};  // X
            pos[3] = new float[] {0.815f, 0.64f, 0.064f};  // Y
            pos[4] = new float[] {0.945f, 0.08f, 0.052f};  // R
            pos[5] = new float[] {0.945f, 0.24f, 0.052f};  // ZR
            pos[6] = new float[] {0.055f, 0.08f, 0.052f};  // L
            pos[7] = new float[] {0.055f, 0.24f, 0.052f};  // ZL
            pos[8] = new float[] {0.435f, 0.07f, 0.045f};  // MINUS
            pos[9] = new float[] {0.565f, 0.07f, 0.045f};  // PLUS
            pos[10] = new float[] {0.135f, 0.31f, 0.046f}; // UP
            pos[11] = new float[] {0.135f, 0.49f, 0.046f}; // DOWN
            pos[12] = new float[] {0.085f, 0.40f, 0.046f}; // LEFT
            pos[13] = new float[] {0.185f, 0.40f, 0.046f}; // RIGHT
            pos[L3] = new float[] {0.285f, 0.84f, 0.046f};
            pos[R3] = new float[] {0.565f, 0.84f, 0.046f};
            pos[STICK] = new float[] {0.145f, 0.76f, 0.115f};
            pos[RSTICK] = new float[] {0.700f, 0.78f, 0.100f};
        } else {
            stickMode = 1;
        }
        if (slowmoMode > 0) vis[SLOW] = true;
        if (frameCtrlEnabled) {
            for (int k = FRAME_FIRST; k <= FRAME_LAST; k++) vis[k] = true;
        }
        selected = -1;
        updateInspector();
        view.invalidate();
    }

    void setMacro(int slot, String label, String type, String spec, float x, float y, float r) {
        if (slot < 0 || slot >= MACRO_COUNT) return;
        macros[slot].active = true;
        macros[slot].label = label;
        macros[slot].type = type;
        macros[slot].spec = spec;
        int idx = MACRO_FIRST + slot;
        pos[idx] = new float[] {x, y, r};
        vis[idx] = true;
    }

    void parseLayout(String layout) {
        if (layout == null || layout.isEmpty()) return;
        for (String item : layout.split(";")) {
            int colon = item.indexOf(':');
            if (colon < 0) continue;
            String name = item.substring(0, colon);
            String[] v = item.substring(colon + 1).split(",");
            if (v.length < 3) continue;
            for (int i = 0; i < NAMES.length; i++) {
                if (NAMES[i].equals(name)) {
                    try {
                        pos[i] = new float[] {Float.parseFloat(v[0]), Float.parseFloat(v[1]), Float.parseFloat(v[2])};
                        if (v.length >= 4) vis[i] = !"0".equals(v[3].trim());
                    } catch (NumberFormatException ignored) {
                    }
                    break;
                }
            }
        }
    }

    void parseMacros(String raw) {
        if (raw == null || raw.isEmpty()) return;
        for (String item : raw.split(";")) {
            String[] p = item.split(":", 4);
            if (p.length < 4) continue;
            String slotName = p[0].trim().toUpperCase(Locale.US);
            if (slotName.length() == 2 && slotName.charAt(0) == 'M') {
                int slot = slotName.charAt(1) - '1';
                if (slot >= 0 && slot < MACRO_COUNT) {
                    macros[slot].active = true;
                    macros[slot].label = p[1].trim().toUpperCase(Locale.US);
                    macros[slot].type = p[2].trim().toUpperCase(Locale.US);
                    macros[slot].spec = p[3].trim().toUpperCase(Locale.US);
                    vis[MACRO_FIRST + slot] = true;
                }
            }
        }
    }

    String serializeLayout() {
        StringBuilder s = new StringBuilder();
        for (int i = 0; i < NAMES.length; i++) {
            if (i >= MACRO_FIRST && !macros[i - MACRO_FIRST].active) continue;
            if (s.length() > 0) s.append(';');
            int v;
            if (i == SLOW) v = 1;
            else if (i >= FRAME_FIRST && i <= FRAME_LAST) v = (frameCtrlEnabled ? (vis[i] ? 1 : 0) : 1);
            else v = vis[i] ? 1 : 0;
            s.append(String.format(Locale.US, "%s:%.4f,%.4f,%.4f,%d", NAMES[i], pos[i][0], pos[i][1], pos[i][2], v));
        }
        return s.toString();
    }

    String serializeMacros() {
        StringBuilder s = new StringBuilder();
        for (int m = 0; m < MACRO_COUNT; m++) {
            if (!macros[m].active || !vis[MACRO_FIRST + m]) continue;
            if (s.length() > 0) s.append(';');
            String lbl = sanitizeLabel(macros[m].label, "M" + (m + 1));
            s.append("M").append(m + 1).append(':').append(lbl).append(':')
                    .append(macros[m].type).append(':').append(macros[m].spec);
        }
        return s.toString();
    }

    static String sanitizeLabel(String raw, String fallback) {
        if (raw == null) return fallback;
        StringBuilder sb = new StringBuilder();
        String u = raw.toUpperCase(Locale.US);
        for (int i = 0; i < u.length() && sb.length() < 2; i++) {
            char c = u.charAt(i);
            if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '+' || c == '-') sb.append(c);
        }
        return sb.length() > 0 ? sb.toString() : fallback;
    }

    String controlLabel(int i) {
        if (i == SLOW) return slowmoMode == 3 ? "SL" : (slowmoSpeed + "");
        if (i >= MACRO_FIRST) return macros[i - MACRO_FIRST].label;
        if (i == STICK) return "L-Stick";
        if (i == RSTICK) return "R-Stick";
        return bbtagLabels ? LABELS_AVATAR[i] : LABELS_SWITCH[i];
    }

    String describeControl(int i) {
        if (i < 0) {
            return t("Toca un botón para ajustar tamaño/ocultar · Arrastra para mover",
                    "Tap any button to resize/edit/hide · Drag to move");
        }
        int pct = Math.round(pos[i][2] / DEFAULTS[i][2] * 100f);
        if (i == SLOW) {
            String[] modesEs = {"Off", "Alternar", "Mantener", "Ciclar"};
            String[] modesEn = {"Off", "Toggle", "Hold", "Cycle"};
            return String.format(Locale.US, "SLOW (%s %d%%) · %d%%",
                    (es ? modesEs : modesEn)[slowmoMode], slowmoSpeed, pct);
        }
        if (i == FREW) return String.format(Locale.US, t("F- (-%df · mant. 1s: jugar) · %d%%", "F- (-%df · hold 1s: play) · %d%%"), frameStepCount, pct);
        if (i == FSTEP) return String.format(Locale.US, t("F+ (+%df · mant. 1s: jugar) · %d%%", "F+ (+%df · hold 1s: play) · %d%%"), frameStepCount, pct);
        if (i == REPLAY) return String.format(Locale.US, t("Instant Replay (RP) · %d%%", "Instant Replay (RP) · %d%%"), pct);
        if (i >= MACRO_FIRST) {
            MacroDef m = macros[i - MACRO_FIRST];
            return String.format(Locale.US, "M%d [%s] %s:%s · %d%%",
                    i - MACRO_FIRST + 1, m.label, m.type, m.spec, pct);
        }
        if (i == STICK) {
            String[] mEs = {"Fijo 8-dir", "Flotante 8-dir", "Analógico"};
            String[] mEn = {"Fixed 8-Way", "Floating 8-Way", "Classic"};
            return String.format(Locale.US, "Left Stick (%s) · %d%%", (es ? mEs : mEn)[stickMode], pct);
        }
        if (i == RSTICK) {
            String[] mEs = {"Fijo", "Flotante", "Clásico"};
            String[] mEn = {"Fixed", "Floating", "Classic"};
            return String.format(Locale.US, "Right Stick (%s) · %d%%", (es ? mEs : mEn)[rstickMode], pct);
        }
        String lbl = controlLabel(i);
        return String.format(Locale.US, "%s (%s) · %d%%", NAMES[i], lbl, pct);
    }

    void updateInspector() {
        inspectorInfo.setText(describeControl(selected));
        boolean hasSel = selected >= 0;
        inspectorEditBtn.setVisibility(hasSel && (selected == STICK || selected == RSTICK || selected == SLOW
                || selected == FREW || selected == FSTEP || selected >= MACRO_FIRST)
                ? View.VISIBLE : View.GONE);
        inspectorHideBtn.setVisibility(hasSel ? View.VISIBLE : View.GONE);
        inspectorHideBtn.setText(selected >= MACRO_FIRST ? t("Borrar", "Delete") : t("Ocultar", "Hide"));
    }

    void showStickModeDialog(final boolean rightStick) {
        final int[] values = {1, 0, 2};
        final String[] labels = rightStick
                ? new String[] {
                        t("Flotante (Antideriva — aparece bajo el pulgar)", "Floating (Anti-Drift — spawns under thumb)"),
                        t("Fijo (anclado en el círculo)", "Fixed (anchored at drawn ring)"),
                        t("Flotante clásico (cámara libre)", "Classic Floating (free camera drag)")
                }
                : new String[] {
                        t("Flotante 8-dir (Lucha — aparece bajo el pulgar)", "Floating 8-Way (Fighting — spawns under thumb)"),
                        t("Fijo 8-dir (Arcade — anclado en el círculo)", "Fixed 8-Way (Arcade — anchored at ring)"),
                        t("Analógico clásico (flotante)", "Classic Analog (floating)")
                };
        int curMode = rightStick ? rstickMode : stickMode;
        int curIdx = 0;
        for (int i = 0; i < values.length; i++) if (values[i] == curMode) curIdx = i;
        new AlertDialog.Builder(host)
                .setTitle(rightStick ? t("Modo del Stick derecho (R-Stick)", "Right Stick Mode (R-Stick)")
                        : t("Modo del Stick izquierdo (L-Stick)", "Left Stick Mode (L-Stick)"))
                .setSingleChoiceItems(labels, curIdx, new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface d, int which) {
                        if (rightStick) rstickMode = values[which];
                        else stickMode = values[which];
                        updateInspector();
                        view.invalidate();
                        d.dismiss();
                    }
                })
                .setNegativeButton(t("Cerrar", "Close"), null)
                .show();
    }

    void showFrameStepPicker() {
        FrameStepDialog.show(host, frameStepCount, new FrameStepDialog.Listener() {
            @Override
            public void onStepSelected(int frames) {
                frameStepCount = frames;
                updateInspector();
                view.invalidate();
            }
        });
    }

    void resizeSelected(float delta) {
        if (selected < 0) return;
        if (moveGroup && selected >= DPAD_FIRST && selected <= DPAD_LAST) {
            float cx = 0, cy = 0;
            for (int k = DPAD_FIRST; k <= DPAD_LAST; k++) {
                cx += pos[k][0];
                cy += pos[k][1];
            }
            cx /= 4f;
            cy /= 4f;
            float oldR = pos[selected][2];
            float newR = Math.max(0.030f, Math.min(0.110f, oldR + delta));
            float factor = newR / Math.max(0.001f, oldR);
            for (int k = DPAD_FIRST; k <= DPAD_LAST; k++) {
                pos[k][0] = Math.max(0.03f, Math.min(0.97f, cx + (pos[k][0] - cx) * factor));
                pos[k][1] = Math.max(0.04f, Math.min(0.96f, cy + (pos[k][1] - cy) * factor));
                pos[k][2] = newR;
            }
        } else if (moveGroup && GROUP[selected] == 0) {
            for (int k = 0; k < 6; k++) {
                if (vis[k]) pos[k][2] = Math.max(0.035f, Math.min(0.130f, pos[k][2] + delta));
            }
        } else {
            boolean isStick = (selected == STICK || selected == RSTICK);
            float minR = isStick ? 0.065f : 0.030f;
            float maxR = isStick ? 0.220f : 0.140f;
            pos[selected][2] = Math.max(minR, Math.min(maxR, pos[selected][2] + delta));
        }
        updateInspector();
        view.invalidate();
    }

    void showPresetsDialog() {
        String[] items = {
                t("Avatar Legends Pro D-Pad (Recomendado — D-Pad grande + 4 macros)",
                        "Avatar Legends Pro D-Pad (Recommended — Big 8-Way D-Pad + 4 macros)"),
                t("Avatar Legends Asistente de Comandos (236 / 214 / Super / Dash)",
                        "Avatar Legends Command Assist (236 / 214 / Super / Dash macros)"),
                t("Avatar Legends Arcade Stick (Stick fijo 8-dir + 3 macros)",
                        "Avatar Legends Arcade Stick (Fixed 8-Way Stick + 3 macros)"),
                t("Avatar Legends Completo (D-Pad + Stick + 3 macros)",
                        "Avatar Legends Full (D-Pad + Stick + 3 macros)"),
                t("Mando Nintendo Switch completo (todos los botones + L3/R3 + Stick R)",
                        "Full Nintendo Switch Controller (All Buttons + L3/R3 + R-Stick)"),
                t("Clásico predeterminado (sin macros)",
                        "Classic Default (no macros)")
        };
        new AlertDialog.Builder(host)
                .setTitle(t("Elegir preajuste de lucha", "Choose Fighting Preset"))
                .setItems(items, new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface d, int which) {
                        applyPreset(which);
                    }
                })
                .setNegativeButton(t("Cancelar", "Cancel"), null)
                .show();
    }

    void showSlowMoDialog() {
        final String[] modes = {
                t("Desactivado (sin botón)", "Off (no button)"),
                t("Alternar — tocar para activar/desactivar", "Toggle — tap on / off"),
                t("Mantener — cámara lenta mientras se mantiene", "Hold — slow-mo while held"),
                t("Ciclar — 100% → 75% → 50% → 25% → 10%", "Cycle — 100% → 75% → 50% → 25% → 10%")
        };
        new AlertDialog.Builder(host)
                .setTitle(t("Botón de Cámara Lenta (SLOW)", "Slow-Motion Button (SLOW)"))
                .setSingleChoiceItems(modes, slowmoMode, new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface d, int which) {
                        slowmoMode = which;
                        vis[SLOW] = slowmoMode > 0;
                        if (vis[SLOW]) selected = SLOW;
                        else if (selected == SLOW) selected = -1;
                        updateInspector();
                        view.invalidate();
                    }
                })
                .setNeutralButton(t("Velocidad (" + slowmoSpeed + "%)", "Speed (" + slowmoSpeed + "%)"),
                        new DialogInterface.OnClickListener() {
                            @Override
                            public void onClick(DialogInterface d, int which) {
                                showSlowMoSpeedDialog();
                            }
                        })
                .setPositiveButton("OK", null)
                .show();
    }

    void showSlowMoSpeedDialog() {
        String[] labels = new String[SPEED_VALUES.length];
        int cur = 1;
        for (int i = 0; i < SPEED_VALUES.length; i++) {
            int fps = Math.max(1, Math.round(60f * SPEED_VALUES[i] / 100f));
            labels[i] = SPEED_VALUES[i] + "% (" + fps + " fps)";
            if (SPEED_VALUES[i] == slowmoSpeed) cur = i;
        }
        new AlertDialog.Builder(host)
                .setTitle(t("Velocidad deseada en cámara lenta", "Desired Slow-Motion Speed"))
                .setSingleChoiceItems(labels, cur, new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface d, int which) {
                        slowmoSpeed = SPEED_VALUES[which];
                        if (slowmoMode == 0) {
                            slowmoMode = 1;
                            vis[SLOW] = true;
                            selected = SLOW;
                        }
                        updateInspector();
                        view.invalidate();
                        d.dismiss();
                    }
                })
                .setNegativeButton(t("Cerrar", "Close"), null)
                .show();
    }

    void showVisibilityDialog() {
        final String[] names = {
                bbtagLabels ? "A (Avatar Legends C)" : "A",
                bbtagLabels ? "B (Avatar Legends D)" : "B",
                bbtagLabels ? "X (Avatar Legends B)" : "X",
                bbtagLabels ? "Y (Avatar Legends A)" : "Y",
                bbtagLabels ? "R (Avatar Legends P)" : "R",
                "ZR", "L", "ZL", "− (Minus)", "+ (Plus)",
                t("L3 (Clic Stick izquierdo)", "L3 (Left Stick Click)"),
                t("R3 (Clic Stick derecho)", "R3 (Right Stick Click)"),
                t("Cruceta (D-Pad 8-dir: ▲ ▼ ◀ ▶)", "D-Pad (8-Way: ▲ ▼ ◀ ▶)"),
                t("Stick izquierdo (L-Stick)", "Left Stick (L-Stick)"),
                t("Stick derecho (R-Stick)", "Right Stick (R-Stick)"),
                t("Botón Cámara Lenta (SLOW)", "Slow-Motion Button (SLOW)"),
                t("Botón Avanzar +" + frameStepCount + "f / mant. jugar (F+)", "Frame +" + frameStepCount + "f / Hold to Play (F+)"),
                t("Botón Rebobinar -" + frameStepCount + "f / mant. jugar (F-)", "Rewind -" + frameStepCount + "f / Hold to Play (F-)"),
                t("Botón Instant Replay (RP)", "Instant Replay Button (RP)")
        };
        final boolean[] checked = {
                vis[0], vis[1], vis[2], vis[3], vis[4], vis[5], vis[6], vis[7], vis[8], vis[9],
                vis[L3], vis[R3],
                vis[DPAD_FIRST] || vis[DPAD_FIRST + 1] || vis[DPAD_FIRST + 2] || vis[DPAD_FIRST + 3],
                vis[STICK], vis[RSTICK],
                slowmoMode > 0 && vis[SLOW],
                frameCtrlEnabled && vis[FSTEP],
                frameCtrlEnabled && vis[FREW],
                vis[REPLAY]
        };
        new AlertDialog.Builder(host)
                .setTitle(t("Añadir / Ocultar botones Nintendo Switch", "Add / Hide Nintendo Switch Buttons"))
                .setMultiChoiceItems(names, checked, new DialogInterface.OnMultiChoiceClickListener() {
                    @Override
                    public void onClick(DialogInterface d, int which, boolean isChecked) {
                        checked[which] = isChecked;
                    }
                })
                .setNeutralButton(t("Todos Switch", "All Switch"), new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface d, int w) {
                        for (int k = 0; k <= 9; k++) vis[k] = true;
                        vis[L3] = true;
                        vis[R3] = true;
                        for (int k = DPAD_FIRST; k <= DPAD_LAST; k++) vis[k] = true;
                        vis[STICK] = true;
                        vis[RSTICK] = true;
                        updateInspector();
                        view.invalidate();
                    }
                })
                .setPositiveButton("OK", new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface d, int w) {
                        for (int k = 0; k <= 9; k++) vis[k] = checked[k];
                        vis[L3] = checked[10];
                        vis[R3] = checked[11];
                        for (int k = DPAD_FIRST; k <= DPAD_LAST; k++) vis[k] = checked[12];
                        vis[STICK] = checked[13];
                        vis[RSTICK] = checked[14];
                        if (checked[15]) {
                            if (slowmoMode == 0) slowmoMode = 1;
                            vis[SLOW] = true;
                        } else {
                            slowmoMode = 0;
                            vis[SLOW] = false;
                        }
                        vis[FSTEP] = checked[16];
                        vis[FREW] = checked[17];
                        vis[REPLAY] = checked[18];
                        frameCtrlEnabled = checked[16] || checked[17];
                        updateFrameBtn();
                        if (selected >= 0 && !vis[selected]) selected = -1;
                        updateInspector();
                        view.invalidate();
                    }
                })
                .setNegativeButton(t("Cancelar", "Cancel"), null)
                .show();
    }

    void showMacroManagerDialog() {
        String[] items = new String[MACRO_COUNT];
        for (int m = 0; m < MACRO_COUNT; m++) {
            if (macros[m].active && vis[MACRO_FIRST + m]) {
                items[m] = String.format(Locale.US, "M%d [%s] — %s: %s",
                        m + 1, macros[m].label, macros[m].type, macros[m].spec);
            } else {
                items[m] = String.format(Locale.US, "M%d — %s", m + 1, t("(vacío — tocar para añadir)", "(empty — tap to add)"));
            }
        }
        new AlertDialog.Builder(host)
                .setTitle(t("Botones Macro (M1–M6)", "Macro Buttons (M1–M6)"))
                .setItems(items, new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface d, int slot) {
                        showMacroConfigDialog(slot);
                    }
                })
                .setNegativeButton(t("Cerrar", "Close"), null)
                .show();
    }

    void showMacroConfigDialog(final int slot) {
        String[] modes = {
                t("Preajuste rápido de lucha (Avatar Legends / 236 / 214 / DP…)", "Quick Fighting Preset (Avatar Legends combos & 236/214/DP…)"),
                t("Combinación de botones personalizada (ej. Y+B, X+A+R)", "Custom Button Combo (multi-select buttons)"),
                t("Comando de movimiento personalizado (236 / 623 / 22 + botón)", "Custom Command Input (236 / 623 / 22 + follow-up)"),
                t("Cambiar etiqueta del botón (1–2 letras)", "Rename Button Label (1–2 chars)"),
                t("Quitar este macro", "Remove This Macro")
        };
        new AlertDialog.Builder(host)
                .setTitle(String.format(Locale.US, "Macro M%d%s", slot + 1,
                        macros[slot].active ? " [" + macros[slot].label + "]" : ""))
                .setItems(modes, new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface d, int which) {
                        if (which == 0) showMacroPresetPicker(slot);
                        else if (which == 1) showCustomComboDialog(slot);
                        else if (which == 2) showCustomMotionDialog(slot);
                        else if (which == 3) showRenameMacroDialog(slot);
                        else {
                            macros[slot].active = false;
                            vis[MACRO_FIRST + slot] = false;
                            if (selected == MACRO_FIRST + slot) selected = -1;
                            updateInspector();
                            view.invalidate();
                        }
                    }
                })
                .setNegativeButton(t("Cancelar", "Cancel"), null)
                .show();
    }

    void showMacroPresetPicker(final int slot) {
        String[] labels = new String[MACRO_PRESETS.length];
        for (int i = 0; i < MACRO_PRESETS.length; i++) {
            labels[i] = es ? MACRO_PRESETS[i].nameEs : MACRO_PRESETS[i].nameEn;
        }
        new AlertDialog.Builder(host)
                .setTitle(String.format(Locale.US, t("Elegir acción para M%d", "Choose Action for M%d"), slot + 1))
                .setItems(labels, new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface d, int which) {
                        MacroPreset p = MACRO_PRESETS[which];
                        macros[slot].active = true;
                        macros[slot].label = p.label;
                        macros[slot].type = p.type;
                        macros[slot].spec = p.spec;
                        vis[MACRO_FIRST + slot] = true;
                        selected = MACRO_FIRST + slot;
                        updateInspector();
                        view.invalidate();
                    }
                })
                .setNegativeButton(t("Cancelar", "Cancel"), null)
                .show();
    }

    void showCustomComboDialog(final int slot) {
        final String[] tokens = {"Y", "X", "A", "B", "R", "ZR", "L", "ZL", "L3", "R3", "PLUS", "MINUS", "UP", "DOWN", "LEFT", "RIGHT"};
        final String[] labels = {
                "Y (Avatar Legends A — Light)", "X (Avatar Legends B — Heavy)", "A (Avatar Legends C — Clash)", "B (Avatar Legends D — Tag)",
                "R (Avatar Legends P — Partner)", "ZR", "L", "ZL", "L3", "R3", "+ (Plus)", "− (Minus)",
                "▲ Up", "▼ Down", "◀ Left", "▶ Right"
        };
        final boolean[] checked = new boolean[tokens.length];
        if (macros[slot].active && "BTN".equals(macros[slot].type)) {
            for (String cur : macros[slot].spec.split("\\+")) {
                for (int i = 0; i < tokens.length; i++) {
                    if (tokens[i].equalsIgnoreCase(cur.trim())) checked[i] = true;
                }
            }
        }
        new AlertDialog.Builder(host)
                .setTitle(String.format(Locale.US, t("Combo de botones para M%d", "Button Combo for M%d"), slot + 1))
                .setMultiChoiceItems(labels, checked, new DialogInterface.OnMultiChoiceClickListener() {
                    @Override
                    public void onClick(DialogInterface d, int which, boolean isChecked) {
                        checked[which] = isChecked;
                    }
                })
                .setPositiveButton("OK", new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface d, int w) {
                        List<String> picked = new ArrayList<>();
                        for (int i = 0; i < tokens.length; i++) if (checked[i]) picked.add(tokens[i]);
                        if (picked.isEmpty()) {
                            Toast.makeText(host,
                                    t("Elige al menos un botón", "Select at least one button"), Toast.LENGTH_SHORT).show();
                            return;
                        }
                        StringBuilder spec = new StringBuilder();
                        for (int i = 0; i < picked.size(); i++) {
                            if (i > 0) spec.append('+');
                            spec.append(picked.get(i));
                        }
                        macros[slot].active = true;
                        macros[slot].type = "BTN";
                        macros[slot].spec = spec.toString();
                        macros[slot].label = "M" + (slot + 1);
                        vis[MACRO_FIRST + slot] = true;
                        selected = MACRO_FIRST + slot;
                        updateInspector();
                        view.invalidate();
                        showRenameMacroDialog(slot);
                    }
                })
                .setNegativeButton(t("Cancelar", "Cancel"), null)
                .show();
    }

    void showCustomMotionDialog(final int slot) {
        final String[] motions = {"236", "214", "623", "421", "41236", "63214", "22", "222", "66", "44"};
        final String[] motionNames = {
                "236 (↓↘→ QCF →)", "214 (↓↙← QCB ←)", "623 (→↓↘ DP →)", "421 (←↓↙ DP ←)",
                "41236 (←↙↓↘→ HCF →)", "63214 (→↘↓↙← HCB ←)", "22 (↓↓ Double-Down)",
                "222 (↓↓↓ Triple-Down)", "66 (→→ Forward Dash)", "44 (←← Backdash)"
        };
        new AlertDialog.Builder(host)
                .setTitle(t("1. Elegir movimiento", "1. Choose Command Motion"))
                .setItems(motionNames, new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface d, final int mIdx) {
                        final String[] followSpecs = {"", "+Y", "+X", "+A", "+B", "+R", "+X+A", "+Y+B"};
                        final String[] followNames = {
                                t("Solo movimiento (sin botón)", "Motion only (no attack button)"),
                                "+ A (Switch Y — Light)", "+ B (Switch X — Heavy)", "+ C (Switch A — Clash/EX)",
                                "+ D (Switch B — Tag)", "+ P (Switch R — Partner)",
                                "+ B+C (Distortion Super)", "+ A+D (Reversal)"
                        };
                        new AlertDialog.Builder(host)
                                .setTitle(t("2. Botón al final del movimiento", "2. Follow-Up Button"))
                                .setItems(followNames, new DialogInterface.OnClickListener() {
                                    @Override
                                    public void onClick(DialogInterface d2, int fIdx) {
                                        macros[slot].active = true;
                                        macros[slot].type = "SEQ";
                                        macros[slot].spec = motions[mIdx] + followSpecs[fIdx];
                                        macros[slot].label = sanitizeLabel(motions[mIdx], "M" + (slot + 1));
                                        vis[MACRO_FIRST + slot] = true;
                                        selected = MACRO_FIRST + slot;
                                        updateInspector();
                                        view.invalidate();
                                        showRenameMacroDialog(slot);
                                    }
                                })
                                .setNegativeButton(t("Cancelar", "Cancel"), null)
                                .show();
                    }
                })
                .setNegativeButton(t("Cancelar", "Cancel"), null)
                .show();
    }

    void showRenameMacroDialog(final int slot) {
        if (!macros[slot].active) return;
        final EditText input = new EditText(host);
        input.setSingleLine(true);
        input.setFilters(new InputFilter[] {new InputFilter.LengthFilter(2)});
        input.setText(macros[slot].label);
        input.setHint("AD / BC / QC / M1");
        new AlertDialog.Builder(host)
                .setTitle(t("Etiqueta del botón (1–2 caracteres)", "Button Label (1–2 chars)"))
                .setView(input)
                .setPositiveButton("OK", new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface d, int w) {
                        macros[slot].label = sanitizeLabel(input.getText().toString(), "M" + (slot + 1));
                        updateInspector();
                        view.invalidate();
                    }
                })
                .setNegativeButton(t("Mantener", "Keep"), null)
                .show();
    }

    void saveAndClose() {
        if (!Launcher.dataDir().exists()) Launcher.dataDir().mkdirs();
        Map<String, String> config = Launcher.readConfig(configFile());
        config.put("NX_TOUCH_LAYOUT", serializeLayout());
        String macroStr = serializeMacros();
        if (macroStr.isEmpty()) config.remove("NX_TOUCH_MACROS");
        else config.put("NX_TOUCH_MACROS", macroStr);
        config.put("NX_SLOWMO_MODE", String.valueOf(slowmoMode));
        config.put("NX_SLOWMO_SPEED", String.valueOf(slowmoSpeed));
        config.put("NX_FRAME_CTRL", frameCtrlEnabled ? "1" : "0");
        config.put("NX_FRAME_STEP", String.valueOf(frameStepCount));
        config.put("NX_TOUCH_STICK_MODE", String.valueOf(stickMode));
        config.put("NX_TOUCH_RSTICK_MODE", String.valueOf(rstickMode));
        if (Launcher.writeConfig(configFile(), config)) {
            Toast.makeText(host, t("Controles y macros guardados", "Controls & macros saved"),
                    Toast.LENGTH_SHORT).show();
            if (onSaved != null) onSaved.run();
        } else {
            Toast.makeText(host, t("No se pudo guardar config.txt", "Could not write config.txt"),
                    Toast.LENGTH_LONG).show();
        }
    }

    int dp(int v) { return Math.round(v * host.getResources().getDisplayMetrics().density); }

    final class EditorView extends View {
        final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        final Paint dashPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        int dragging = -1;
        float lastX, lastY;

        EditorView(Context c) {
            super(c);
            paint.setTypeface(Typeface.DEFAULT_BOLD);
            dashPaint.setStyle(Paint.Style.STROKE);
            dashPaint.setStrokeWidth(dp(1));
            dashPaint.setPathEffect(new DashPathEffect(new float[] {dp(6), dp(6)}, 0));
        }

        float radius(int i) {
            return pos[i][2] * ((i == STICK || i == RSTICK) ? 1f : sizeScale) * getHeight();
        }

        boolean isActive(int i) {
            if (i == SLOW) return slowmoMode > 0 && vis[SLOW];
            if (i >= FRAME_FIRST && i <= FRAME_LAST) return frameCtrlEnabled && vis[i];
            if (i >= MACRO_FIRST) return macros[i - MACRO_FIRST].active && vis[i];
            return vis[i];
        }

        boolean touches(int i) {
            if (!isActive(i)) return false;
            float w = getWidth(), h = getHeight();
            for (int j = 0; j < NAMES.length; j++) {
                if (j == i || !isActive(j)) continue;
                if (GROUP[j] == GROUP[i] && (i >= DPAD_FIRST && i <= DPAD_LAST)) continue;
                if (Math.hypot((pos[i][0] - pos[j][0]) * w, (pos[i][1] - pos[j][1]) * h) < radius(i) + radius(j))
                    return true;
            }
            return false;
        }

        int baseColor(int i) {
            if (i == SLOW) return Color.rgb(24, 196, 138);
            if (i >= FRAME_FIRST && i <= FRAME_LAST) return Color.rgb(242, 162, 42);
            if (i == REPLAY) return Color.rgb(34, 168, 232);
            if (i == STICK || i == RSTICK) return Color.rgb(45, 212, 191);
            if (i >= DPAD_FIRST && i <= DPAD_LAST) return Color.rgb(90, 200, 250);
            if (i >= MACRO_FIRST) {
                return "SEQ".equals(macros[i - MACRO_FIRST].type)
                        ? Color.rgb(245, 166, 35)
                        : Color.rgb(176, 106, 255);
            }
            return Color.rgb(56, 182, 255);
        }

        @Override
        protected void onDraw(Canvas c) {
            float w = getWidth(), h = getHeight();

            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeWidth(1);
            paint.setColor(Color.argb(liveOverlay ? 36 : 26, 140, 180, 230));
            for (int g = 1; g < 10; g++) {
                c.drawLine(w * g / 10f, 0, w * g / 10f, h, paint);
                c.drawLine(0, h * g / 10f, w, h * g / 10f, paint);
            }

            if (vis[DPAD_FIRST] && vis[DPAD_FIRST + 1] && vis[DPAD_FIRST + 2] && vis[DPAD_FIRST + 3]) {
                float dcx = 0, dcy = 0;
                for (int k = DPAD_FIRST; k <= DPAD_LAST; k++) {
                    dcx += pos[k][0] * w;
                    dcy += pos[k][1] * h;
                }
                dcx /= 4f;
                dcy /= 4f;
                float outer = 0;
                for (int k = DPAD_FIRST; k <= DPAD_LAST; k++) {
                    float d = (float) Math.hypot(pos[k][0] * w - dcx, pos[k][1] * h - dcy) + radius(k);
                    if (d > outer) outer = d;
                }
                dashPaint.setColor(Color.argb(110, 90, 200, 250));
                c.drawCircle(dcx, dcy, outer * 1.12f, dashPaint);
            }

            for (int i = 0; i < NAMES.length; i++) {
                if (!isActive(i)) continue;
                float cx = pos[i][0] * w, cy = pos[i][1] * h, r = radius(i);
                boolean bad = touches(i);
                boolean isSel = (i == selected) || (moveGroup && selected >= 0 && GROUP[i] == GROUP[selected]);
                int col = baseColor(i);
                int fillAlpha = isSel ? 165 : (liveOverlay ? 105 : 85);

                paint.setStyle(Paint.Style.FILL);
                paint.setColor(bad ? Color.argb(150, 230, 32, 48)
                        : Color.argb(fillAlpha, Color.red(col), Color.green(col), Color.blue(col)));
                c.drawCircle(cx, cy, r, paint);

                paint.setStyle(Paint.Style.STROKE);
                paint.setStrokeWidth(isSel ? dp(3) : dp(2));
                paint.setColor(bad ? Color.rgb(255, 72, 72)
                        : (isSel ? Color.WHITE : Color.argb(230, Color.red(col), Color.green(col), Color.blue(col))));
                c.drawCircle(cx, cy, r, paint);

                if (isSel) {
                    dashPaint.setColor(Color.argb(210, 255, 255, 255));
                    c.drawCircle(cx, cy, r + dp(5), dashPaint);
                }

                paint.setStyle(Paint.Style.FILL);
                paint.setColor(Color.WHITE);
                paint.setTextAlign(Paint.Align.CENTER);
                String label = controlLabel(i);
                float textSize = (i == STICK || i == RSTICK) ? r * 0.28f : (label.length() > 1 ? r * 0.62f : r * 0.80f);
                paint.setTextSize(textSize);
                c.drawText(label, cx, cy - (paint.ascent() + paint.descent()) / 2f, paint);

                if (i == STICK || i == RSTICK || i == SLOW || i >= MACRO_FIRST || (i >= FRAME_FIRST && i <= FRAME_LAST)) {
                    String sub;
                    if (i == STICK) sub = stickMode == 0 ? "FIX" : (stickMode == 1 ? "FLT" : "ANA");
                    else if (i == RSTICK) sub = rstickMode == 0 ? "FIX" : (rstickMode == 1 ? "FLT" : "ANA");
                    else if (i == SLOW) sub = slowmoMode == 3 ? "CYC" : (slowmoMode == 2 ? "HLD" : "TGL");
                    else if (i == FREW) sub = "-" + frameStepCount + "F";
                    else if (i == FSTEP) sub = "+" + frameStepCount + "F";
                    else sub = macros[i - MACRO_FIRST].type;
                    paint.setTextSize(Math.max(dp(8), r * 0.28f));
                    paint.setColor(Color.argb(225, 230, 244, 255));
                    c.drawText(sub, cx, cy + r * 0.65f, paint);
                }
            }
        }

        @Override
        public boolean onTouchEvent(MotionEvent e) {
            float w = getWidth(), h = getHeight();
            switch (e.getActionMasked()) {
                case MotionEvent.ACTION_DOWN: {
                    dragging = -1;
                    float best = 1e9f;
                    for (int i = 0; i < NAMES.length; i++) {
                        if (!isActive(i)) continue;
                        float d = (float) Math.hypot(e.getX() - pos[i][0] * w, e.getY() - pos[i][1] * h) / radius(i);
                        if (d < 1.30f && d < best) {
                            best = d;
                            dragging = i;
                        }
                    }
                    selected = dragging;
                    lastX = e.getX();
                    lastY = e.getY();
                    updateInspector();
                    invalidate();
                    return true;
                }
                case MotionEvent.ACTION_MOVE: {
                    if (dragging < 0) return true;
                    float dx = (e.getX() - lastX) / w, dy = (e.getY() - lastY) / h;
                    int grp = GROUP[dragging];
                    boolean useGrp = moveGroup && (grp == 0 || grp == 7);
                    for (int i = 0; i < NAMES.length; i++) {
                        if (!isActive(i)) continue;
                        if (useGrp ? (GROUP[i] != grp) : (i != dragging)) continue;
                        float rx = radius(i) / w, ry = radius(i) / h;
                        dx = Math.max(rx - pos[i][0], Math.min(1f - rx - pos[i][0], dx));
                        dy = Math.max(ry - pos[i][1], Math.min(1f - ry - pos[i][1], dy));
                    }
                    for (int i = 0; i < NAMES.length; i++) {
                        if (!isActive(i)) continue;
                        if (useGrp ? (GROUP[i] == grp) : (i == dragging)) {
                            pos[i][0] += dx;
                            pos[i][1] += dy;
                        }
                    }
                    lastX = e.getX();
                    lastY = e.getY();
                    invalidate();
                    return true;
                }
                default:
                    dragging = -1;
                    invalidate();
                    return true;
            }
        }
    }
}
