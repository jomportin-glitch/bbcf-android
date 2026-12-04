package io.github.bbcfrecomp;

import android.app.AlertDialog;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewParent;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.window.OnBackInvokedCallback;
import android.window.OnBackInvokedDispatcher;

import java.util.Locale;

/**
 * Clean, responsive cinema-style Instant Replay Studio overlay for BBCF.
 *
 * Features:
 *  - Minimal translucent floating HUD (top status pill, right-edge camera pill, bottom transport capsule)
 *    leaving the battle viewport unobstructed, with smooth fade-to-cinema mode (tap viewport or press -).
 *  - Zero-lag tactile touch controls (no HorizontalScrollView touch stealing, diff-checked UI updates only):
 *      Timeline scrubber with live thumb preview & A-B loop bar, Hold Rewind/Fast-Forward, Tap/Hold ±1f step,
 *      inline Slow-Motion speed picker (0.10x..2.00x), Reverse toggle, A-B loop, smooth Zoom/Pan/Reset.
 *  - Direct viewport touch gestures:
 *      2-finger pinch zoom (focal-anchored), 1-finger drag pan (when zoomed) or scrub (at 1.0x), double-tap zoom/reset.
 *  - Full Nintendo Switch physical controller mapping (all buttons, analog sticks, analog ZL/ZR triggers, D-Pad/HAT).
 */
public final class InstantReplayOverlay extends FrameLayout {
    // Switch NpadButton bit constants matching runtime/src/platform.h
    private static final long K_A = 1L << 0;
    private static final long K_B = 1L << 1;
    private static final long K_X = 1L << 2;
    private static final long K_Y = 1L << 3;
    private static final long K_STICK_L = 1L << 4;
    private static final long K_STICK_R = 1L << 5;
    private static final long K_L = 1L << 6;
    private static final long K_R = 1L << 7;
    private static final long K_ZL = 1L << 8;
    private static final long K_ZR = 1L << 9;
    private static final long K_PLUS = 1L << 10;
    private static final long K_MINUS = 1L << 11;
    private static final long K_LEFT = 1L << 12;
    private static final long K_UP = 1L << 13;
    private static final long K_RIGHT = 1L << 14;
    private static final long K_DOWN = 1L << 15;

    private static final int[] SPEED_STOPS = {10, 25, 50, 75, 100, 150, 200};

    private final GameActivity host;
    private final boolean es = Locale.getDefault().getLanguage().equals("es");
    private final boolean swapAbxy;
    private final float captureFps;
    private final Runnable onExit;
    private final Handler ui = new Handler(Looper.getMainLooper());

    private final LinearLayout topBar;
    private final LinearLayout camPill;
    private final LinearLayout speedStrip;
    private final LinearLayout bottomDock;
    private final Button cinemaRestoreBtn;
    private final Button cinemaBackBtn;
    private Object backInvokedCallback;

    private final View statusDot;
    private final TextView timeLabel;
    private final TextView resBadge;
    private final Button trimBtn;
    private final Button playBtn;
    private final Button revBtn;
    private final Button speedBtn;
    private final Button abBtn;
    private final Button zoomBtn;
    private final Button rotCamBtn;
    private final Button orientBtn;
    private final Button resetCamBtn;
    private final TextView scrubToast;
    private final Button[] speedChips = new Button[SPEED_STOPS.length];
    private final TimelineView timeline;

    // Reusable status buffers (zero per-frame allocations)
    private final int[] stInts = new int[12];
    private final float[] stFloats = new float[3];
    private boolean exiting = false;
    private boolean attached = false;
    private boolean speedStripOpen = false;

    // Cached UI state so buttons ONLY mutate text/background when their state actually changes (prevents tap drops!)
    private int lastPlaying = -1;
    private int lastReverse = -1;
    private int lastHudHidden = -1;
    private int lastSpeed = -1;
    private int lastLoopA = Integer.MIN_VALUE;
    private int lastLoopB = Integer.MIN_VALUE;
    private int lastZoomTenths = -1;
    private int lastCamRot = -1;
    private int lastTrim = -1;
    private int lastResKey = -1;
    private int lastFrame = -1;
    private int lastClipCount = -1;

    // Physical controller state forwarded to native Replay engine
    private long padKeyBits = 0;
    private long padAxisBits = 0;
    private float padLx, padLy, padRx, padRy, padLt, padRt;

    private String t(String spanish, String english) { return es ? spanish : english; }
    private int dp(int v) { return Math.round(v * getResources().getDisplayMetrics().density); }

    private static GradientDrawable pill(int fill, int stroke, int strokePx, float radiusPx) {
        GradientDrawable gd = new GradientDrawable();
        gd.setColor(fill);
        gd.setCornerRadius(radiusPx);
        if (strokePx > 0) gd.setStroke(strokePx, stroke);
        return gd;
    }

    public InstantReplayOverlay(GameActivity host, boolean swapAbxy, float captureFps, Runnable onExit) {
        super(host);
        this.host = host;
        this.swapAbxy = swapAbxy;
        this.captureFps = captureFps > 1f ? captureFps : 30.0f;
        this.onExit = onExit;

        setFocusable(true);
        setFocusableInTouchMode(true);
        setClickable(true);

        final int screenW = getResources().getDisplayMetrics().widthPixels;
        final int dockMaxW = Math.min(screenW - dp(24), dp(620));

        // 1. Full-screen transparent viewport gesture layer (1-finger timeline scrub, 2-finger pan + pinch zoom, double-tap).
        ViewportGestureLayer viewport = new ViewportGestureLayer(host);
        addView(viewport, new LayoutParams(-1, -1));

        // Subtle compact scrub readout pill tucked in the lower-left corner (low opacity so gameplay stays clear)
        scrubToast = new TextView(host);
        scrubToast.setTextColor(Color.argb(215, 235, 245, 255));
        scrubToast.setTextSize(9.5f);
        scrubToast.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        scrubToast.setPadding(dp(7), dp(2), dp(7), dp(2));
        scrubToast.setBackground(pill(Color.argb(128, 8, 16, 30), Color.argb(72, 68, 206, 255), dp(1), dp(9)));
        scrubToast.setAlpha(0.58f);
        scrubToast.setVisibility(View.GONE);
        LayoutParams stLp = new LayoutParams(-2, -2, Gravity.BOTTOM | Gravity.START);
        stLp.leftMargin = dp(10);
        stLp.bottomMargin = dp(10);
        addView(scrubToast, stLp);

        // 2. Subtle floating buttons visible ONLY in clean Cinema Mode (when HUD is hidden)
        cinemaBackBtn = makeButton("←", Color.argb(130, 148, 42, 54), Color.argb(95, 255, 175, 175), 13, 14);
        cinemaBackBtn.setVisibility(View.GONE);
        cinemaBackBtn.setAlpha(0f);
        cinemaBackBtn.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) { triggerExit(); }
        });
        LayoutParams cbLp = new LayoutParams(dp(38), dp(34), Gravity.TOP | Gravity.START);
        cbLp.topMargin = dp(10);
        cbLp.leftMargin = dp(12);
        addView(cinemaBackBtn, cbLp);

        cinemaRestoreBtn = makeButton("👁", Color.argb(140, 12, 20, 36), Color.argb(100, 96, 204, 255), 13, 14);
        cinemaRestoreBtn.setVisibility(View.GONE);
        cinemaRestoreBtn.setAlpha(0f);
        cinemaRestoreBtn.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                GameActivity.nativeReplayToggleHud();
                syncUiFromNative();
            }
        });
        LayoutParams crLp = new LayoutParams(dp(38), dp(34), Gravity.TOP | Gravity.END);
        crLp.topMargin = dp(10);
        crLp.rightMargin = dp(12);
        addView(cinemaRestoreBtn, crLp);

        // 3. Minimal sleek top floating status pill
        topBar = new LinearLayout(host);
        topBar.setOrientation(LinearLayout.HORIZONTAL);
        topBar.setGravity(Gravity.CENTER_VERTICAL);
        topBar.setPadding(dp(8), dp(4), dp(6), dp(4));
        topBar.setBackground(pill(Color.argb(182, 8, 14, 26), Color.argb(95, 76, 196, 255), dp(1), dp(18)));
        topBar.setClickable(true);

        Button backBtn = makeButton(t("← Volver", "← Back"), Color.argb(205, 168, 46, 58), Color.argb(85, 255, 180, 180), 10, 10);
        backBtn.setPadding(dp(8), 0, dp(8), 0);
        backBtn.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) { triggerExit(); }
        });
        LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(-2, dp(26));
        blp.rightMargin = dp(8);
        topBar.addView(backBtn, blp);

        statusDot = new View(host);
        statusDot.setBackground(pill(Color.rgb(56, 208, 255), 0, 0, dp(4)));
        LinearLayout.LayoutParams dotLp = new LinearLayout.LayoutParams(dp(8), dp(8));
        dotLp.rightMargin = dp(7);
        topBar.addView(statusDot, dotLp);

        timeLabel = new TextView(host);
        timeLabel.setTextColor(Color.WHITE);
        timeLabel.setTextSize(12);
        timeLabel.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        timeLabel.setText("0.00s / 0.00s");
        topBar.addView(timeLabel, new LinearLayout.LayoutParams(-2, -2));

        resBadge = new TextView(host);
        resBadge.setTextColor(Color.rgb(138, 232, 186));
        resBadge.setTextSize(10);
        resBadge.setTypeface(Typeface.DEFAULT_BOLD);
        resBadge.setPadding(dp(6), dp(2), dp(6), dp(2));
        resBadge.setBackground(pill(Color.argb(120, 18, 58, 46), Color.argb(75, 96, 230, 168), dp(1), dp(8)));
        LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(-2, -2);
        rlp.leftMargin = dp(8);
        rlp.rightMargin = dp(8);
        topBar.addView(resBadge, rlp);

        trimBtn = makeButton(t("✂ Pre-Pausa", "✂ Pre-Pause"), Color.argb(190, 32, 84, 128), Color.argb(70, 255, 255, 255), 10, 10);
        trimBtn.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                GameActivity.nativeReplayToggleTrim();
                syncUiFromNative();
            }
        });
        LinearLayout.LayoutParams tlp = new LinearLayout.LayoutParams(-2, dp(26));
        tlp.rightMargin = dp(4);
        topBar.addView(trimBtn, tlp);

        orientBtn = makeButton(host.isReplayPortrait() ? "🖥" : "📱", Color.argb(185, 36, 78, 118), Color.argb(80, 120, 214, 255), 12, 10);
        orientBtn.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                boolean nextPortrait = !host.isReplayPortrait();
                host.setReplayPortrait(nextPortrait);
                updateOrientButton(nextPortrait);
            }
        });
        LinearLayout.LayoutParams olp = new LinearLayout.LayoutParams(dp(30), dp(26));
        olp.rightMargin = dp(4);
        topBar.addView(orientBtn, olp);

        Button bugSwitchBtn = makeButton(t("🐞 Bug", "🐞 Bug"), Color.argb(210, 194, 48, 66), Color.argb(95, 255, 195, 195), 10, 10);
        bugSwitchBtn.setPadding(dp(7), 0, dp(7), 0);
        bugSwitchBtn.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                GameActivity.nativeReplaySetPlaying(false);
                host.switchReplayToBugReport();
            }
        });
        LinearLayout.LayoutParams bslp = new LinearLayout.LayoutParams(-2, dp(26));
        bslp.rightMargin = dp(4);
        topBar.addView(bugSwitchBtn, bslp);

        Button helpBtn = makeButton("?", Color.argb(180, 62, 54, 118), Color.argb(70, 255, 255, 255), 12, 10);
        helpBtn.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) { showControlsDialog(); }
        });
        LinearLayout.LayoutParams hlp = new LinearLayout.LayoutParams(dp(28), dp(26));
        hlp.rightMargin = dp(4);
        topBar.addView(helpBtn, hlp);

        Button hudBtn = makeButton("👁", Color.argb(180, 38, 54, 78), Color.argb(70, 255, 255, 255), 12, 10);
        hudBtn.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                GameActivity.nativeReplayToggleHud();
                syncUiFromNative();
            }
        });
        LinearLayout.LayoutParams elp = new LinearLayout.LayoutParams(dp(30), dp(26));
        elp.rightMargin = dp(4);
        topBar.addView(hudBtn, elp);

        Button exitBtn = makeButton("✕", Color.argb(205, 168, 46, 58), Color.argb(80, 255, 180, 180), 12, 10);
        exitBtn.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) { triggerExit(); }
        });
        topBar.addView(exitBtn, new LinearLayout.LayoutParams(dp(30), dp(26)));

        LayoutParams topLp = new LayoutParams(-2, -2, Gravity.TOP | Gravity.CENTER_HORIZONTAL);
        topLp.topMargin = dp(8);
        addView(topBar, topLp);

        // 4. Floating vertical Camera Zoom pill tucked cleanly on the right edge
        camPill = new LinearLayout(host);
        camPill.setOrientation(LinearLayout.VERTICAL);
        camPill.setGravity(Gravity.CENTER_HORIZONTAL);
        camPill.setPadding(dp(4), dp(5), dp(4), dp(5));
        camPill.setBackground(pill(Color.argb(176, 8, 14, 26), Color.argb(85, 76, 196, 255), dp(1), dp(16)));
        camPill.setClickable(true);

        Button zoomInBtn = makeButton("+", Color.argb(175, 36, 56, 82), Color.argb(55, 255, 255, 255), 16, 11);
        zoomInBtn.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                GameActivity.nativeReplayZoomBy(1.30f, 0.5f, 0.5f);
                syncUiFromNative();
            }
        });

        zoomBtn = makeButton("1.0×", Color.argb(190, 26, 98, 128), Color.argb(75, 120, 224, 255), 10, 10);
        zoomBtn.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                GameActivity.nativeReplayCycleZoomPreset();
                syncUiFromNative();
            }
        });

        Button zoomOutBtn = makeButton("−", Color.argb(175, 36, 56, 82), Color.argb(55, 255, 255, 255), 16, 11);
        zoomOutBtn.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                GameActivity.nativeReplayZoomBy(0.76f, 0.5f, 0.5f);
                syncUiFromNative();
            }
        });

        rotCamBtn = makeButton("↻0°", Color.argb(175, 48, 60, 92), Color.argb(65, 160, 210, 255), 10, 11);
        rotCamBtn.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                GameActivity.nativeReplayRotateCamera(1);
                syncUiFromNative();
            }
        });

        resetCamBtn = makeButton("⌖", Color.argb(150, 42, 52, 70), Color.argb(50, 255, 255, 255), 14, 11);
        resetCamBtn.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                GameActivity.nativeReplayResetCamera();
                syncUiFromNative();
            }
        });

        Button[] camBtns = {zoomInBtn, zoomBtn, zoomOutBtn, rotCamBtn, resetCamBtn};
        for (int i = 0; i < camBtns.length; i++) {
            LinearLayout.LayoutParams clp = new LinearLayout.LayoutParams(dp(40), dp(30));
            if (i > 0) clp.topMargin = dp(4);
            camPill.addView(camBtns[i], clp);
        }

        LayoutParams camLp = new LayoutParams(-2, -2, Gravity.END | Gravity.CENTER_VERTICAL);
        camLp.rightMargin = dp(10);
        addView(camPill, camLp);

        // 5. Inline Speed Picker popup strip (floats cleanly right above bottom dock when speed pill is tapped)
        speedStrip = new LinearLayout(host);
        speedStrip.setOrientation(LinearLayout.HORIZONTAL);
        speedStrip.setGravity(Gravity.CENTER);
        speedStrip.setPadding(dp(6), dp(5), dp(6), dp(5));
        speedStrip.setBackground(pill(Color.argb(222, 10, 18, 34), Color.argb(135, 64, 198, 255), dp(1), dp(14)));
        speedStrip.setVisibility(View.GONE);
        speedStrip.setClickable(true);

        for (int i = 0; i < SPEED_STOPS.length; i++) {
            final int spd = SPEED_STOPS[i];
            String lbl = (spd == 100) ? "1×" : (spd == 200 ? "2×" : String.format(Locale.US, "%.2g×", spd / 100.0f));
            Button chip = makeButton(lbl, Color.argb(180, 34, 48, 72), Color.argb(55, 255, 255, 255), 11, 9);
            chip.setOnClickListener(new OnClickListener() {
                @Override
                public void onClick(View v) {
                    GameActivity.nativeReplaySetSpeed(spd);
                    setSpeedStripOpen(false);
                    syncUiFromNative();
                }
            });
            speedChips[i] = chip;
            LinearLayout.LayoutParams slp = new LinearLayout.LayoutParams(dp(44), dp(30));
            slp.leftMargin = dp(2);
            slp.rightMargin = dp(2);
            speedStrip.addView(chip, slp);
        }

        LayoutParams spdLp = new LayoutParams(-2, -2, Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
        spdLp.bottomMargin = dp(96);
        addView(speedStrip, spdLp);

        // 6. Clean centered floating bottom Replay Dock (Timeline + single uncluttered transport row — NO horizontal scroll!)
        bottomDock = new LinearLayout(host);
        bottomDock.setOrientation(LinearLayout.VERTICAL);
        bottomDock.setPadding(dp(10), dp(6), dp(10), dp(8));
        bottomDock.setBackground(pill(Color.argb(188, 8, 14, 26), Color.argb(105, 66, 190, 255), dp(1), dp(18)));
        bottomDock.setClickable(true);

        timeline = new TimelineView(host);
        bottomDock.addView(timeline, new LinearLayout.LayoutParams(-1, dp(34)));

        LinearLayout row = new LinearLayout(host);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(0, dp(2), 0, 0);

        Button startBtn = makeButton("⏮", Color.argb(185, 38, 52, 74), Color.argb(50, 255, 255, 255), 13, 11);
        startBtn.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                GameActivity.nativeReplayJumpStart();
                syncUiFromNative();
            }
        });

        Button rewHoldBtn = makeButton("⏪", Color.argb(195, 152, 90, 22), Color.argb(65, 255, 210, 140), 13, 11);
        rewHoldBtn.setOnTouchListener(holdActionListener(-1));

        Button stepBackBtn = makeButton("◀1", Color.argb(185, 44, 66, 98), Color.argb(55, 255, 255, 255), 11, 11);
        stepBackBtn.setOnTouchListener(holdActionListener(-2));

        playBtn = makeButton("⏸", Color.argb(225, 24, 150, 102), Color.argb(110, 255, 255, 255), 15, 13);
        playBtn.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                GameActivity.nativeReplayTogglePlay();
                syncUiFromNative();
            }
        });

        Button stepFwdBtn = makeButton("1▶", Color.argb(185, 44, 66, 98), Color.argb(55, 255, 255, 255), 11, 11);
        stepFwdBtn.setOnTouchListener(holdActionListener(2));

        Button fwdHoldBtn = makeButton("⏩", Color.argb(195, 28, 114, 188), Color.argb(65, 160, 220, 255), 13, 11);
        fwdHoldBtn.setOnTouchListener(holdActionListener(1));

        revBtn = makeButton("⇄", Color.argb(185, 62, 52, 108), Color.argb(55, 255, 255, 255), 13, 11);
        revBtn.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                GameActivity.nativeReplayToggleReverse();
                syncUiFromNative();
            }
        });

        speedBtn = makeButton("1.0×", Color.argb(185, 36, 72, 112), Color.argb(65, 130, 210, 255), 11, 11);
        speedBtn.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                setSpeedStripOpen(!speedStripOpen);
            }
        });

        abBtn = makeButton("A–B", Color.argb(185, 48, 58, 78), Color.argb(55, 255, 255, 255), 11, 11);
        abBtn.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                GameActivity.nativeReplayToggleAbLoop();
                syncUiFromNative();
            }
        });

        Button[] rowBtns = {startBtn, rewHoldBtn, stepBackBtn, playBtn, stepFwdBtn, fwdHoldBtn, revBtn, speedBtn, abBtn};
        float[] weights = {0.9f, 1.0f, 1.0f, 1.35f, 1.0f, 1.0f, 0.9f, 1.15f, 1.05f};
        for (int i = 0; i < rowBtns.length; i++) {
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, dp(36), weights[i]);
            lp.leftMargin = dp(2);
            lp.rightMargin = dp(2);
            row.addView(rowBtns[i], lp);
        }
        bottomDock.addView(row, new LinearLayout.LayoutParams(-1, -2));

        LayoutParams botLp = new LayoutParams(dockMaxW, -2, Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
        botLp.bottomMargin = dp(8);
        addView(bottomDock, botLp);
    }

    @Override
    protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        super.onSizeChanged(w, h, oldw, oldh);
        if (w > 0 && h > 0 && (w != oldw || h != oldh)) {
            updateDockWidthForScreen(w, h);
        }
    }

    public void onOrientationChanged(boolean isPortrait) {
        updateOrientButton(isPortrait);
        int w = getWidth();
        int h = getHeight();
        if (w > 0 && h > 0) updateDockWidthForScreen(w, h);
    }

    private void updateOrientButton(boolean isPortrait) {
        if (orientBtn == null) return;
        orientBtn.setText(isPortrait ? "🖥" : "📱");
        orientBtn.setBackground(pill(
                isPortrait ? Color.argb(215, 28, 128, 178) : Color.argb(185, 36, 78, 118),
                isPortrait ? Color.WHITE : Color.argb(80, 120, 214, 255), dp(1), dp(10)));
    }

    private void updateDockWidthForScreen(int w, int h) {
        int margin = (w < h) ? dp(10) : dp(24);
        int targetW = Math.min(Math.max(dp(260), w - margin), dp(620));
        LayoutParams lp = (LayoutParams) bottomDock.getLayoutParams();
        if (lp != null && lp.width != targetW) {
            lp.width = targetW;
            bottomDock.setLayoutParams(lp);
        }
    }

    @Override
    protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        attached = true;
        exiting = false;
        if (Build.VERSION.SDK_INT >= 33) {
            try {
                OnBackInvokedDispatcher disp = findOnBackInvokedDispatcher();
                if (disp != null) {
                    OnBackInvokedCallback cb = new OnBackInvokedCallback() {
                        @Override
                        public void onBackInvoked() {
                            triggerExit();
                        }
                    };
                    disp.registerOnBackInvokedCallback(OnBackInvokedDispatcher.PRIORITY_DEFAULT, cb);
                    backInvokedCallback = cb;
                }
            } catch (Throwable ignored) {
            }
        }
        syncUiFromNative();
        ui.removeCallbacks(refreshTask);
        ui.postDelayed(refreshTask, 33);
    }

    @Override
    protected void onDetachedFromWindow() {
        attached = false;
        ui.removeCallbacks(refreshTask);
        if (Build.VERSION.SDK_INT >= 33 && backInvokedCallback != null) {
            try {
                OnBackInvokedDispatcher disp = findOnBackInvokedDispatcher();
                if (disp != null) {
                    disp.unregisterOnBackInvokedCallback((OnBackInvokedCallback) backInvokedCallback);
                }
            } catch (Throwable ignored) {
            }
            backInvokedCallback = null;
        }
        GameActivity.nativeReplaySetHoldScrub(0);
        super.onDetachedFromWindow();
    }

    private void setSpeedStripOpen(boolean open) {
        speedStripOpen = open;
        if (open) {
            speedStrip.setVisibility(View.VISIBLE);
            speedStrip.setAlpha(0f);
            speedStrip.animate().alpha(1f).setDuration(130).start();
            updateSpeedChipHighlights(lastSpeed > 0 ? lastSpeed : 100);
        } else {
            speedStrip.animate().cancel();
            speedStrip.setVisibility(View.GONE);
        }
    }

    private void updateSpeedChipHighlights(int speedPct) {
        for (int i = 0; i < SPEED_STOPS.length; i++) {
            boolean active = (SPEED_STOPS[i] == speedPct);
            speedChips[i].setBackground(pill(
                    active ? Color.rgb(24, 148, 198) : Color.argb(180, 34, 48, 72),
                    active ? Color.WHITE : Color.argb(55, 255, 255, 255), dp(1), dp(9)));
        }
    }

    /** Hold-to-scrub (-1 rew, +1 fwd) and tap/hold-to-step (-2 step back, +2 step fwd) with tactile press animation. */
    private OnTouchListener holdActionListener(final int dir) {
        return new OnTouchListener() {
            @Override
            public boolean onTouch(View v, MotionEvent e) {
                int act = e.getActionMasked();
                if (act == MotionEvent.ACTION_DOWN) {
                    ViewParent p = v.getParent();
                    if (p != null) p.requestDisallowInterceptTouchEvent(true);
                    v.setPressed(true);
                    v.animate().scaleX(0.92f).scaleY(0.92f).setDuration(60).start();
                    GameActivity.nativeReplaySetHoldScrub(dir);
                    syncUiFromNative();
                    return true;
                } else if (act == MotionEvent.ACTION_UP || act == MotionEvent.ACTION_CANCEL) {
                    v.setPressed(false);
                    v.animate().scaleX(1f).scaleY(1f).setDuration(80).start();
                    GameActivity.nativeReplaySetHoldScrub(0);
                    syncUiFromNative();
                    return true;
                }
                return true;
            }
        };
    }

    private Button makeButton(String text, int bg, int stroke, int textSp, int radiusDp) {
        final Button b = new Button(host);
        b.setText(text);
        b.setAllCaps(false);
        b.setTextColor(Color.WHITE);
        b.setTextSize(textSp);
        b.setTypeface(Typeface.DEFAULT_BOLD);
        b.setBackground(pill(bg, stroke, dp(1), dp(radiusDp)));
        b.setPadding(dp(4), 0, dp(4), 0);
        b.setMinWidth(0);
        b.setMinimumWidth(0);
        b.setMinHeight(0);
        b.setMinimumHeight(0);
        b.setFocusable(false);
        b.setOnTouchListener(new OnTouchListener() {
            @Override
            public boolean onTouch(View v, MotionEvent e) {
                int a = e.getActionMasked();
                if (a == MotionEvent.ACTION_DOWN) {
                    v.animate().scaleX(0.92f).scaleY(0.92f).setDuration(60).start();
                } else if (a == MotionEvent.ACTION_UP || a == MotionEvent.ACTION_CANCEL) {
                    v.animate().scaleX(1f).scaleY(1f).setDuration(80).start();
                }
                return false;  // let standard OnClickListener fire cleanly
            }
        });
        return b;
    }

    private void applyHudVisibility(boolean hidden) {
        if (hidden && speedStripOpen) setSpeedStripOpen(false);
        View[] hudViews = {topBar, camPill, bottomDock};
        for (final View v : hudViews) {
            v.animate().cancel();
            if (hidden) {
                v.animate().alpha(0f).setDuration(170).withEndAction(new Runnable() {
                    @Override
                    public void run() {
                        if (lastHudHidden == 1) v.setVisibility(View.GONE);
                    }
                }).start();
            } else {
                v.setVisibility(View.VISIBLE);
                v.animate().alpha(1f).setDuration(170).start();
            }
        }
        View[] cinemaBtns = {cinemaRestoreBtn, cinemaBackBtn};
        for (final View cb : cinemaBtns) {
            cb.animate().cancel();
            if (hidden) {
                cb.setVisibility(View.VISIBLE);
                cb.animate().alpha(0.45f).setDuration(200).start();
            } else {
                cb.animate().alpha(0f).setDuration(140).withEndAction(new Runnable() {
                    @Override
                    public void run() {
                        if (lastHudHidden == 0) cb.setVisibility(View.GONE);
                    }
                }).start();
            }
        }
    }

    private void syncUiFromNative() {
        if (exiting) return;
        if (GameActivity.nativeConsumeReplayExitRequest()) {
            triggerExit();
            return;
        }
        GameActivity.nativeGetReplayStatus(stInts, stFloats);
        boolean active = stInts[0] != 0;
        if (!active) {
            triggerExit();
            return;
        }
        int playing = stInts[1] != 0 ? 1 : 0;
        int reverse = stInts[2] != 0 ? 1 : 0;
        int hudHidden = stInts[3] != 0 ? 1 : 0;
        int frameIdx = stInts[4];
        int clipCount = Math.max(1, stInts[5]);
        int loopA = stInts[6];
        int loopB = stInts[7];
        int speedPct = stInts[8];
        int w = stInts[9];
        int h = stInts[10];
        int flags = stInts[11];
        int isYuv = (flags & 1) != 0 ? 1 : 0;
        int trimActive = (flags & 2) != 0 ? 1 : 0;
        int camRot = (flags >> 3) & 3;
        float zoom = stFloats[0];
        int zoomTenths = Math.round(zoom * 10f);

        if (hudHidden != lastHudHidden) {
            boolean first = (lastHudHidden == -1);
            lastHudHidden = hudHidden;
            if (first) {
                int vis = hudHidden != 0 ? View.GONE : View.VISIBLE;
                topBar.setVisibility(vis);
                camPill.setVisibility(vis);
                bottomDock.setVisibility(vis);
                cinemaRestoreBtn.setVisibility(hudHidden != 0 ? View.VISIBLE : View.GONE);
                cinemaBackBtn.setVisibility(hudHidden != 0 ? View.VISIBLE : View.GONE);
            } else {
                applyHudVisibility(hudHidden != 0);
            }
        }

        if (hudHidden != 0) return;

        // Timecode + timeline (lightweight text/canvas updates only when frame/count/reverse changed)
        if (frameIdx != lastFrame || clipCount != lastClipCount || reverse != lastReverse) {
            lastFrame = frameIdx;
            lastClipCount = clipCount;
            float curSec = frameIdx / captureFps;
            float totSec = Math.max(0, clipCount - 1) / captureFps;
            timeLabel.setText(String.format(Locale.US, "%.2fs / %.2fs%s",
                    curSec, totSec, reverse != 0 ? " ◀" : ""));
            timeline.updateState(frameIdx, clipCount, loopA, loopB);
        } else if (loopA != lastLoopA || loopB != lastLoopB) {
            timeline.updateState(frameIdx, clipCount, loopA, loopB);
        }

        // Resolution badge (updates only when resolution/format changes)
        int resKey = (h << 1) | isYuv;
        if (resKey != lastResKey) {
            lastResKey = resKey;
            if (w > 0 && h > 0) {
                resBadge.setText(String.format(Locale.US, "%dp %s", h, isYuv != 0 ? "YUV" : "RGB"));
                resBadge.setVisibility(View.VISIBLE);
            } else {
                resBadge.setVisibility(View.GONE);
            }
        }

        // Pre-pause trim button
        if (trimActive != lastTrim) {
            lastTrim = trimActive;
            trimBtn.setText(trimActive != 0 ? t("✂ Pre-Pausa", "✂ Pre-Pause") : t("Completo", "Full Clip"));
            trimBtn.setBackground(pill(trimActive != 0 ? Color.argb(205, 26, 118, 168) : Color.argb(175, 44, 54, 72),
                    trimActive != 0 ? Color.argb(130, 128, 224, 255) : Color.argb(60, 255, 255, 255), dp(1), dp(10)));
        }

        // Play / Pause button & live status dot
        if (playing != lastPlaying || reverse != lastReverse) {
            lastPlaying = playing;
            playBtn.setText(playing != 0 ? "⏸" : "▶");
            playBtn.setBackground(pill(playing != 0 ? Color.argb(225, 198, 122, 24) : Color.argb(225, 26, 152, 100),
                    Color.argb(115, 255, 255, 255), dp(1), dp(13)));
            int dotColor = playing == 0 ? Color.rgb(255, 194, 68)
                    : (reverse != 0 ? Color.rgb(236, 98, 198) : Color.rgb(56, 214, 255));
            statusDot.setBackground(pill(dotColor, 0, 0, dp(4)));
        }

        // Reverse button
        if (reverse != lastReverse) {
            lastReverse = reverse;
            revBtn.setBackground(pill(reverse != 0 ? Color.argb(220, 174, 58, 146) : Color.argb(185, 62, 52, 108),
                    reverse != 0 ? Color.WHITE : Color.argb(55, 255, 255, 255), dp(1), dp(11)));
        }

        // Speed pill
        if (speedPct != lastSpeed) {
            lastSpeed = speedPct;
            String lbl = (speedPct == 100) ? "1.0×" : String.format(Locale.US, "%.2g×", speedPct / 100.0f);
            speedBtn.setText(lbl);
            speedBtn.setBackground(pill(speedPct != 100 ? Color.argb(220, 22, 142, 176) : Color.argb(185, 36, 72, 112),
                    speedPct != 100 ? Color.WHITE : Color.argb(65, 130, 210, 255), dp(1), dp(11)));
            if (speedStripOpen) updateSpeedChipHighlights(speedPct);
        }

        // A-B Loop button
        if (loopA != lastLoopA || loopB != lastLoopB) {
            lastLoopA = loopA;
            lastLoopB = loopB;
            if (loopA >= 0 && loopB > loopA) {
                abBtn.setText("A↔B");
                abBtn.setBackground(pill(Color.argb(225, 202, 134, 20), Color.WHITE, dp(1), dp(11)));
            } else if (loopA >= 0) {
                abBtn.setText("A→?");
                abBtn.setBackground(pill(Color.argb(215, 148, 98, 24), Color.rgb(255, 224, 130), dp(1), dp(11)));
            } else {
                abBtn.setText("A–B");
                abBtn.setBackground(pill(Color.argb(185, 48, 58, 78), Color.argb(55, 255, 255, 255), dp(1), dp(11)));
            }
        }

        // Camera zoom pill, rotation badge & reset highlight
        if (zoomTenths != lastZoomTenths || camRot != lastCamRot) {
            lastZoomTenths = zoomTenths;
            lastCamRot = camRot;
            boolean zoomed = zoom > 1.05f;
            boolean rotated = camRot != 0;
            boolean modified = zoomed || rotated;
            zoomBtn.setText(String.format(Locale.US, "%.1f×", zoom));
            zoomBtn.setBackground(pill(zoomed ? Color.argb(220, 24, 138, 168) : Color.argb(190, 26, 98, 128),
                    zoomed ? Color.WHITE : Color.argb(75, 120, 224, 255), dp(1), dp(10)));
            rotCamBtn.setText("↻" + (camRot * 90) + "°");
            rotCamBtn.setBackground(pill(rotated ? Color.argb(220, 74, 96, 178) : Color.argb(175, 48, 60, 92),
                    rotated ? Color.WHITE : Color.argb(65, 160, 210, 255), dp(1), dp(11)));
            resetCamBtn.setAlpha(modified ? 1.0f : 0.48f);
            resetCamBtn.setBackground(pill(modified ? Color.argb(205, 44, 108, 152) : Color.argb(150, 42, 52, 70),
                    modified ? Color.argb(140, 140, 226, 255) : Color.argb(50, 255, 255, 255), dp(1), dp(11)));
        }
    }

    private final Runnable refreshTask = new Runnable() {
        @Override
        public void run() {
            if (exiting || !attached) return;
            syncUiFromNative();
            if (!exiting && attached) ui.postDelayed(this, 33);
        }
    };

    private void triggerExit() {
        if (exiting) return;
        exiting = true;
        ui.removeCallbacks(refreshTask);
        scrubToast.setVisibility(View.GONE);
        GameActivity.nativeReplaySetHoldScrub(0);
        if (onExit != null) onExit.run();
    }

    public void cleanup() {
        exiting = true;
        attached = false;
        ui.removeCallbacks(refreshTask);
        scrubToast.setVisibility(View.GONE);
        GameActivity.nativeReplaySetHoldScrub(0);
    }

    private void showControlsDialog() {
        GameActivity.nativeReplaySetPlaying(false);
        syncUiFromNative();
        String msg = t(
                "MANDO NINTENDO SWITCH:\n\n"
                        + "• Stick Izquierdo — Mover cámara (Pan 360°)\n"
                        + "• Stick Derecho ▲ / ▼ — Zoom suave (1.0× a 5.0×)\n"
                        + "• Stick Derecho ◀ / ▶ — Avance/retroceso fino\n"
                        + "• ZL / ZR — Rebobinar / Adelantar suave\n"
                        + "• L / R — Cuadro a cuadro (−1f / +1f; mantener repite)\n"
                        + "• Cruceta ▲ / ▼ — Velocidad (0.10× a 2.00×)\n"
                        + "• Cruceta ◀ / ▶ — Saltar −0.5s / +0.5s\n"
                        + "• A — Reproducir / Pausar\n"
                        + "• Y — Reproducción inversa\n"
                        + "• X — Bucle A–B (A → B → quitar)\n"
                        + "• L3 — Restablecer cámara · R3 — Zoom preajustado\n"
                        + "• − (Minus) — Modo cine (ocultar HUD)\n"
                        + "• + (Plus) — Ir al inicio / A · B — Salir\n\n"
                        + "GESTOS TÁCTILES:\n"
                        + "• Deslizar 1 dedo (◀ / ▶): Adelantar / retroceder línea de tiempo\n"
                        + "• 2 dedos arrastrar: Mover cámara (Pan) · Pellizcar: Zoom (1×–5×)\n"
                        + "• Botón 📱/🖥: Pantalla Vertical / Horizontal · ↻: Rotar cámara 90°\n"
                        + "• Toque simple en pantalla: Pausar / Reproducir\n"
                        + "• Doble toque en pantalla: Ocultar / mostrar UI de replay",
                "NINTENDO SWITCH CONTROLLER:\n\n"
                        + "• Left Stick — Smooth 360° Camera Pan (when zoomed)\n"
                        + "• Right Stick ▲ / ▼ — Smooth Camera Zoom (1.0×–5.0×)\n"
                        + "• Right Stick ◀ / ▶ — Fine Analog Timeline Jog\n"
                        + "• ZL / ZR — Smooth Rewind / Fast-Forward (pressure-sensitive)\n"
                        + "• L / R — Frame Step (−1f / +1f; hold to repeat)\n"
                        + "• D-Pad ▲ / ▼ — Playback Speed (0.10×–2.00×)\n"
                        + "• D-Pad ◀ / ▶ — Jump Back / Forward 0.5s (±30f)\n"
                        + "• A — Play / Pause\n"
                        + "• Y — Toggle Reverse Playback\n"
                        + "• X — A–B Loop Marker (A → B → Clear)\n"
                        + "• L3 — Reset Camera · R3 — Cycle Zoom Presets\n"
                        + "• − (Minus) — Clean Cinema View (Hide/Show HUD)\n"
                        + "• + (Plus) — Jump to Start / A · B — Exit\n\n"
                        + "TOUCHSCREEN GESTURES:\n"
                        + "• 1-finger slide (◀ / ▶): Scrub timeline backward / forward\n"
                        + "• 2-finger drag: Smooth Camera Pan · 2-finger pinch: Zoom (1×–5×)\n"
                        + "• 📱/🖥 button: Portrait / Landscape mode · ↻: Rotate camera 90°\n"
                        + "• Single-tap viewport: Pause / Play\n"
                        + "• Double-tap viewport: Show / Hide Replay UI");
        ScrollView sv = new ScrollView(host);
        TextView tv = new TextView(host);
        tv.setText(msg);
        tv.setTextSize(12);
        tv.setPadding(dp(18), dp(12), dp(18), dp(12));
        sv.addView(tv);
        new AlertDialog.Builder(host)
                .setTitle(t("Controles de Instant Replay", "Instant Replay Controls"))
                .setView(sv)
                .setPositiveButton(t("Entendido", "Got it"), null)
                .show();
    }

    // ---- Full Nintendo Switch Physical Gamepad Interception ----------------------------------------------------

    private long mapKeyToSwitchBit(int kc) {
        if (swapAbxy) {
            switch (kc) {
                case KeyEvent.KEYCODE_BUTTON_A:
                case KeyEvent.KEYCODE_BUTTON_3: return K_A;
                case KeyEvent.KEYCODE_BUTTON_B:
                case KeyEvent.KEYCODE_BUTTON_2: return K_B;
                case KeyEvent.KEYCODE_BUTTON_X:
                case KeyEvent.KEYCODE_BUTTON_4: return K_X;
                case KeyEvent.KEYCODE_BUTTON_Y:
                case KeyEvent.KEYCODE_BUTTON_1: return K_Y;
                default: break;
            }
        } else {
            switch (kc) {
                case KeyEvent.KEYCODE_BUTTON_A:
                case KeyEvent.KEYCODE_BUTTON_3: return K_B;
                case KeyEvent.KEYCODE_BUTTON_B:
                case KeyEvent.KEYCODE_BUTTON_2: return K_A;
                case KeyEvent.KEYCODE_BUTTON_X:
                case KeyEvent.KEYCODE_BUTTON_4: return K_Y;
                case KeyEvent.KEYCODE_BUTTON_Y:
                case KeyEvent.KEYCODE_BUTTON_1: return K_X;
                default: break;
            }
        }
        switch (kc) {
            case KeyEvent.KEYCODE_BUTTON_L1:
            case KeyEvent.KEYCODE_BUTTON_7: return K_L;
            case KeyEvent.KEYCODE_BUTTON_R1:
            case KeyEvent.KEYCODE_BUTTON_8: return K_R;
            case KeyEvent.KEYCODE_BUTTON_L2:
            case KeyEvent.KEYCODE_BUTTON_5:
            case KeyEvent.KEYCODE_BUTTON_C: return K_ZL;
            case KeyEvent.KEYCODE_BUTTON_R2:
            case KeyEvent.KEYCODE_BUTTON_6:
            case KeyEvent.KEYCODE_BUTTON_Z: return K_ZR;
            case KeyEvent.KEYCODE_BUTTON_THUMBL:
            case KeyEvent.KEYCODE_BUTTON_11: return K_STICK_L;
            case KeyEvent.KEYCODE_BUTTON_THUMBR:
            case KeyEvent.KEYCODE_BUTTON_12: return K_STICK_R;
            case KeyEvent.KEYCODE_BUTTON_START:
            case KeyEvent.KEYCODE_BUTTON_10: return K_PLUS;
            case KeyEvent.KEYCODE_BUTTON_SELECT:
            case KeyEvent.KEYCODE_BUTTON_9: return K_MINUS;
            case KeyEvent.KEYCODE_DPAD_LEFT: return K_LEFT;
            case KeyEvent.KEYCODE_DPAD_UP: return K_UP;
            case KeyEvent.KEYCODE_DPAD_RIGHT: return K_RIGHT;
            case KeyEvent.KEYCODE_DPAD_DOWN: return K_DOWN;
            case KeyEvent.KEYCODE_SPACE:
            case KeyEvent.KEYCODE_ENTER: return K_A;
            case KeyEvent.KEYCODE_ESCAPE: return K_B;
            default: return 0;
        }
    }

    private void pushPadState() {
        GameActivity.nativeReplayUpdatePad(padKeyBits | padAxisBits, padLx, padLy, padRx, padRy, padLt, padRt);
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        int kc = event.getKeyCode();
        int act = event.getAction();
        boolean fromPad = (event.getSource() & (InputDevice.SOURCE_GAMEPAD | InputDevice.SOURCE_JOYSTICK)) != 0;
        if (kc == KeyEvent.KEYCODE_BACK && !fromPad) {
            if (act == KeyEvent.ACTION_UP) triggerExit();
            return true;
        }
        long bit = (kc == KeyEvent.KEYCODE_BACK && fromPad) ? K_MINUS : mapKeyToSwitchBit(kc);
        if (bit == 0) return super.dispatchKeyEvent(event);
        if (act == KeyEvent.ACTION_DOWN) {
            padKeyBits |= bit;
            pushPadState();
            syncUiFromNative();
            return true;
        } else if (act == KeyEvent.ACTION_UP) {
            padKeyBits &= ~bit;
            pushPadState();
            if (bit == K_B) triggerExit();
            return true;
        }
        return true;
    }

    private static float[] radialDeadzone(float x, float y) {
        float mag = (float) Math.hypot(x, y);
        if (mag <= 0.12f) return new float[] {0f, 0f};
        float sc = Math.min(1.0f, (mag - 0.12f) / 0.83f) / mag;
        return new float[] {Math.max(-1f, Math.min(1f, x * sc)), Math.max(-1f, Math.min(1f, y * sc))};
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent e) {
        int src = e.getSource();
        if ((src & (InputDevice.SOURCE_JOYSTICK | InputDevice.SOURCE_GAMEPAD | InputDevice.SOURCE_CLASS_JOYSTICK)) == 0) {
            return super.dispatchGenericMotionEvent(e);
        }
        float[] ls = radialDeadzone(e.getAxisValue(MotionEvent.AXIS_X), -e.getAxisValue(MotionEvent.AXIS_Y));
        padLx = ls[0];
        padLy = ls[1];

        float rxRaw = e.getAxisValue(MotionEvent.AXIS_Z);
        float ryRaw = -e.getAxisValue(MotionEvent.AXIS_RZ);
        if (Math.abs(rxRaw) < 0.05f && Math.abs(ryRaw) < 0.05f) {
            rxRaw = e.getAxisValue(MotionEvent.AXIS_RX);
            ryRaw = -e.getAxisValue(MotionEvent.AXIS_RY);
        }
        float[] rs = radialDeadzone(rxRaw, ryRaw);
        padRx = rs[0];
        padRy = rs[1];

        padLt = Math.max(0f, Math.min(1f, Math.max(e.getAxisValue(MotionEvent.AXIS_LTRIGGER), e.getAxisValue(MotionEvent.AXIS_BRAKE))));
        padRt = Math.max(0f, Math.min(1f, Math.max(e.getAxisValue(MotionEvent.AXIS_RTRIGGER), e.getAxisValue(MotionEvent.AXIS_GAS))));

        float hx = e.getAxisValue(MotionEvent.AXIS_HAT_X);
        float hy = e.getAxisValue(MotionEvent.AXIS_HAT_Y);
        long ab = 0;
        if (hx < -0.5f) ab |= K_LEFT;
        if (hx > 0.5f) ab |= K_RIGHT;
        if (hy < -0.5f) ab |= K_UP;
        if (hy > 0.5f) ab |= K_DOWN;
        if (padLt > 0.5f) ab |= K_ZL;
        if (padRt > 0.5f) ab |= K_ZR;
        padAxisBits = ab;
        pushPadState();
        return true;
    }

    // ---- Custom Precision Cinema Timeline Scrubber View -------------------------------------------------------

    private final class TimelineView extends View {
        private final Paint trackPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint progPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint abPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint pinPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint knobGlowPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint knobPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint knobRingPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint tickPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final RectF rect = new RectF();

        private int frameIdx = 0;
        private int clipCount = 1;
        private int loopA = -1;
        private int loopB = -1;
        private boolean dragging = false;
        private boolean wasPlayingBeforeDrag = false;

        TimelineView(Context ctx) {
            super(ctx);
            trackPaint.setColor(Color.argb(120, 86, 112, 148));
            progPaint.setColor(Color.rgb(58, 206, 255));
            abPaint.setColor(Color.argb(205, 255, 186, 48));
            pinPaint.setColor(Color.rgb(255, 224, 118));
            knobGlowPaint.setColor(Color.argb(90, 58, 206, 255));
            knobPaint.setColor(Color.WHITE);
            knobRingPaint.setColor(Color.rgb(58, 206, 255));
            knobRingPaint.setStyle(Paint.Style.STROKE);
            knobRingPaint.setStrokeWidth(dp(2));
            tickPaint.setColor(Color.argb(80, 210, 232, 255));
            tickPaint.setStrokeWidth(dp(1));
        }

        void updateState(int idx, int count, int a, int b) {
            if (!dragging) this.frameIdx = idx;
            this.clipCount = Math.max(1, count);
            this.loopA = a;
            this.loopB = b;
            invalidate();
        }

        private int xToFrame(float x) {
            float pad = dp(12);
            float w = Math.max(1f, getWidth() - pad * 2f);
            float t = Math.max(0f, Math.min(1f, (x - pad) / w));
            return Math.round(t * Math.max(0, clipCount - 1));
        }

        @Override
        public boolean onTouchEvent(MotionEvent e) {
            int act = e.getActionMasked();
            if (act == MotionEvent.ACTION_DOWN) {
                ViewParent p = getParent();
                if (p != null) p.requestDisallowInterceptTouchEvent(true);
                if (speedStripOpen) setSpeedStripOpen(false);
                dragging = true;
                wasPlayingBeforeDrag = (lastPlaying == 1);
                GameActivity.nativeReplaySetPlaying(false);
                int f = xToFrame(e.getX());
                frameIdx = f;
                GameActivity.nativeReplayScrub(f);
                invalidate();
                return true;
            } else if (act == MotionEvent.ACTION_MOVE && dragging) {
                int f = xToFrame(e.getX());
                if (f != frameIdx) {
                    frameIdx = f;
                    GameActivity.nativeReplayScrub(f);
                    float curSec = f / captureFps;
                    float totSec = Math.max(0, clipCount - 1) / captureFps;
                    timeLabel.setText(String.format(Locale.US, "%.2fs / %.2fs", curSec, totSec));
                    invalidate();
                }
                return true;
            } else if ((act == MotionEvent.ACTION_UP || act == MotionEvent.ACTION_CANCEL) && dragging) {
                dragging = false;
                if (wasPlayingBeforeDrag) GameActivity.nativeReplaySetPlaying(true);
                syncUiFromNative();
                invalidate();
                return true;
            }
            return super.onTouchEvent(e);
        }

        @Override
        protected void onDraw(Canvas c) {
            float pad = dp(12);
            float w = Math.max(1f, getWidth() - pad * 2f);
            float cy = getHeight() * 0.5f;
            float h = dragging ? dp(6) : dp(4);
            float maxF = Math.max(1f, clipCount - 1);

            // Subtle 1-second tick marks along the track
            int stepSec = Math.max(15, Math.round(captureFps));
            if (clipCount > stepSec) {
                for (int s = stepSec; s < clipCount - (stepSec / 4); s += stepSec) {
                    float tx = pad + w * (s / maxF);
                    c.drawLine(tx, cy - dp(6), tx, cy + dp(6), tickPaint);
                }
            }

            rect.set(pad, cy - h * 0.5f, pad + w, cy + h * 0.5f);
            c.drawRoundRect(rect, h * 0.5f, h * 0.5f, trackPaint);

            float frac = Math.max(0f, Math.min(1f, frameIdx / maxF));
            rect.set(pad, cy - h * 0.5f, pad + w * frac, cy + h * 0.5f);
            c.drawRoundRect(rect, h * 0.5f, h * 0.5f, progPaint);

            if (loopA >= 0) {
                float pw = Math.max(1.5f, dp(2));
                float ax = pad + w * Math.max(0f, Math.min(1f, loopA / maxF));
                if (loopB > loopA) {
                    float bx = pad + w * Math.max(0f, Math.min(1f, loopB / maxF));
                    rect.set(ax, cy - h * 0.75f, bx, cy + h * 0.75f);
                    c.drawRoundRect(rect, h * 0.5f, h * 0.5f, abPaint);
                    rect.set(bx - pw, cy - dp(8), bx + pw, cy + dp(8));
                    c.drawRoundRect(rect, dp(1), dp(1), pinPaint);
                }
                rect.set(ax - pw, cy - dp(8), ax + pw, cy + dp(8));
                c.drawRoundRect(rect, dp(1), dp(1), pinPaint);
            }

            float kx = pad + w * frac;
            float kr = dragging ? dp(9) : dp(7);
            if (dragging) c.drawCircle(kx, cy, dp(14), knobGlowPaint);
            c.drawCircle(kx, cy, kr, knobPaint);
            c.drawCircle(kx, cy, kr, knobRingPaint);
        }
    }

    // ---- Direct Viewport Touch Gesture Layer: 1-Finger Timeline Slide, 2-Finger Pan & Pinch Zoom, Double-Tap ----

    private final class ViewportGestureLayer extends View {
        private float downX, downY;
        private float lastX, lastY;
        private float prevPinchDist = 0f;
        private boolean twoFingerActive = false;
        private boolean suppressScrubUntilUp = false;
        private boolean oneFingerDown = false;
        private boolean edgeBackCandidate = false;
        private boolean edgeFromLeft = false;
        private boolean scrubbing = false;
        private boolean wasPlayingBeforeScrub = false;
        private int scrubStartFrame = 0;
        private int scrubDeltaFrames = 0;
        private float totalMove = 0f;
        private long lastTapMs = 0;
        private float lastTapX = 0, lastTapY = 0;
        private float scrubAccum = 0f;
        private final Runnable pendingSingleTap = new Runnable() {
            @Override
            public void run() {
                if (!exiting && attached) {
                    if (speedStripOpen) {
                        setSpeedStripOpen(false);
                    } else {
                        GameActivity.nativeReplayTogglePlay();
                        syncUiFromNative();
                    }
                }
            }
        };

        ViewportGestureLayer(Context ctx) {
            super(ctx);
        }

        private void showScrubReadout(int deltaFrames) {
            int clipCnt = Math.max(1, stInts[5]);
            int curF = Math.max(0, Math.min(clipCnt - 1, scrubStartFrame + deltaFrames));
            float deltaSec = deltaFrames / captureFps;
            String arrow = deltaFrames < 0 ? "◀ " : (deltaFrames > 0 ? "▶ " : "");
            scrubToast.setText(String.format(Locale.US, "%s%+.2fs · F %d/%d", arrow, deltaSec, curF + 1, clipCnt));
            if (scrubToast.getVisibility() != View.VISIBLE) {
                scrubToast.setVisibility(View.VISIBLE);
            }
        }

        private void hideScrubReadout() {
            if (scrubToast.getVisibility() != View.GONE) {
                scrubToast.setVisibility(View.GONE);
            }
        }

        @Override
        public boolean onTouchEvent(MotionEvent e) {
            int act = e.getActionMasked();
            float vw = Math.max(1f, getWidth());
            float vh = Math.max(1f, getHeight());

            switch (act) {
                case MotionEvent.ACTION_DOWN:
                    downX = lastX = e.getX();
                    downY = lastY = e.getY();
                    oneFingerDown = true;
                    twoFingerActive = false;
                    suppressScrubUntilUp = false;
                    scrubbing = false;
                    hideScrubReadout();
                    totalMove = 0f;
                    scrubAccum = 0f;
                    scrubDeltaFrames = 0;
                    // Detect swiping inward from either screen edge to close Instant Replay and resume real-time play.
                    float edgeZone = dp(28);
                    edgeFromLeft = downX <= edgeZone;
                    edgeBackCandidate = edgeFromLeft || (downX >= vw - edgeZone);
                    return true;

                case MotionEvent.ACTION_POINTER_DOWN:
                    if (e.getPointerCount() >= 2) {
                        ui.removeCallbacks(pendingSingleTap);
                        if (speedStripOpen) setSpeedStripOpen(false);
                        // Entering 2-finger Pan + Pinch-Zoom mode: cancel any in-progress 1-finger scrub cleanly!
                        if (scrubbing) {
                            scrubbing = false;
                            hideScrubReadout();
                            if (wasPlayingBeforeScrub) GameActivity.nativeReplaySetPlaying(true);
                        }
                        twoFingerActive = true;
                        suppressScrubUntilUp = true;
                        oneFingerDown = false;
                        edgeBackCandidate = false;
                        prevPinchDist = (float) Math.hypot(e.getX(0) - e.getX(1), e.getY(0) - e.getY(1));
                        lastX = (e.getX(0) + e.getX(1)) * 0.5f;
                        lastY = (e.getY(0) + e.getY(1)) * 0.5f;
                    }
                    return true;

                case MotionEvent.ACTION_MOVE:
                    if (twoFingerActive && e.getPointerCount() >= 2) {
                        // Two fingers: smooth 1:1 Camera Pan + simultaneous focal Pinch-Zoom!
                        float dist = (float) Math.hypot(e.getX(0) - e.getX(1), e.getY(0) - e.getY(1));
                        float midX = (e.getX(0) + e.getX(1)) * 0.5f;
                        float midY = (e.getY(0) + e.getY(1)) * 0.5f;
                        if (prevPinchDist > 10f && dist > 10f) {
                            float factor = dist / prevPinchDist;
                            if (Math.abs(factor - 1.0f) > 0.004f) {
                                factor = Math.max(0.86f, Math.min(1.16f, factor));
                                GameActivity.nativeReplayZoomBy(factor, midX / vw, midY / vh);
                            }
                        }
                        float dx = midX - lastX;
                        float dy = midY - lastY;
                        if (Math.abs(dx) > 0.4f || Math.abs(dy) > 0.4f) {
                            GameActivity.nativeReplayPanBy(-dx / vw, -dy / vh);
                        }
                        prevPinchDist = dist;
                        lastX = midX;
                        lastY = midY;
                        totalMove += dp(10);
                    } else if (oneFingerDown && !suppressScrubUntilUp && e.getPointerCount() == 1) {
                        // One finger slide: edge-swipe back OR forward/backward timeline scrubbing at ANY zoom level!
                        float dx = e.getX() - lastX;
                        float dy = e.getY() - lastY;
                        totalMove += (float) Math.hypot(dx, dy);
                        lastX = e.getX();
                        lastY = e.getY();
                        float signedX = e.getX() - downX;
                        float netX = Math.abs(signedX);
                        float netY = Math.abs(e.getY() - downY);
                        if (edgeBackCandidate && !scrubbing) {
                            float inward = edgeFromLeft ? signedX : -signedX;
                            if (inward >= dp(44) && inward >= netY * 1.25f) {
                                ui.removeCallbacks(pendingSingleTap);
                                oneFingerDown = false;
                                edgeBackCandidate = false;
                                triggerExit();
                                return true;
                            }
                            if (netY > dp(36) || inward < -dp(12)) {
                                edgeBackCandidate = false;
                            } else {
                                return true;  // hold off timeline scrub while finishing edge-back swipe
                            }
                        }
                        if (!scrubbing && netX > dp(8) && netX >= netY * 0.9f) {
                            ui.removeCallbacks(pendingSingleTap);
                            if (speedStripOpen) setSpeedStripOpen(false);
                            scrubbing = true;
                            wasPlayingBeforeScrub = (lastPlaying == 1);
                            scrubStartFrame = stInts[4];
                            scrubDeltaFrames = 0;
                            GameActivity.nativeReplaySetPlaying(false);
                        }
                        if (scrubbing) {
                            // Responsive precision: ~4dp horizontal slide per frame (smooth 1-frame control & fast swipe).
                            float pxPerFrame = Math.max(3.0f, dp(4));
                            scrubAccum += dx / pxPerFrame;
                            int steps = (int) scrubAccum;
                            if (steps != 0) {
                                scrubAccum -= steps;
                                scrubDeltaFrames += steps;
                                GameActivity.nativeReplayStep(steps);
                                showScrubReadout(scrubDeltaFrames);
                            }
                        }
                    }
                    return true;

                case MotionEvent.ACTION_POINTER_UP:
                    if (e.getPointerCount() <= 2) {
                        twoFingerActive = false;
                        // Keep suppressScrubUntilUp = true so lifting 1 finger after a 2-finger pan/zoom never scrubs!
                        syncUiFromNative();
                    }
                    return true;

                case MotionEvent.ACTION_UP:
                    if (scrubbing) {
                        scrubbing = false;
                        hideScrubReadout();
                        if (wasPlayingBeforeScrub) GameActivity.nativeReplaySetPlaying(true);
                        syncUiFromNative();
                    } else if (!suppressScrubUntilUp && totalMove < dp(12)) {
                        long now = System.currentTimeMillis();
                        if (now - lastTapMs < 260 && Math.hypot(e.getX() - lastTapX, e.getY() - lastTapY) < dp(48)) {
                            // Double-tap: show / hide the Replay UI cleanly!
                            ui.removeCallbacks(pendingSingleTap);
                            GameActivity.nativeReplayToggleHud();
                            syncUiFromNative();
                            lastTapMs = 0;
                        } else {
                            lastTapMs = now;
                            lastTapX = e.getX();
                            lastTapY = e.getY();
                            ui.removeCallbacks(pendingSingleTap);
                            ui.postDelayed(pendingSingleTap, 260);
                        }
                    }
                    oneFingerDown = false;
                    twoFingerActive = false;
                    suppressScrubUntilUp = false;
                    return true;

                case MotionEvent.ACTION_CANCEL:
                    if (scrubbing) {
                        scrubbing = false;
                        hideScrubReadout();
                        if (wasPlayingBeforeScrub) GameActivity.nativeReplaySetPlaying(true);
                    }
                    oneFingerDown = false;
                    twoFingerActive = false;
                    suppressScrubUntilUp = false;
                    return true;
                default:
                    return false;
            }
        }
    }
}
