package io.github.bbcfrecomp;

import android.app.AlertDialog;
import android.app.NativeActivity;
import android.content.DialogInterface;
import android.content.pm.ActivityInfo;
import android.content.res.Configuration;
import android.graphics.Color;
import android.graphics.PixelFormat;
import android.graphics.Rect;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Date;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/**
 * In-game host activity for BlazBlue: Central Fiction (wraps NativeActivity / libbbcf.so).
 * Provides:
 *  - Outer-left-to-right slide gesture & subtle edge grab handle to open the in-game sidebar
 *  - Live display/input/touch/slow-motion/frame settings without restarting the game
 *  - Live translucent Controls Editor right over the frozen gameplay frame
 *  - Frame Pause, Frame-by-Frame Forward (+1), and Visual Frame-History Rewind (-1)
 *  - Save-data backup & restore slots (user/save/ -> save_slots/slot1..3)
 */
public class GameActivity extends NativeActivity {
    private static final String TAG = "bbcf-game";
    private static boolean nativeOk;

    static {
        try {
            System.loadLibrary("bbcf");
            nativeOk = true;
        } catch (Throwable t) {
            Log.e(TAG, "libbbcf.so load failed: " + t);
        }
    }

    private static native void nativeReloadConfig();
    private static native void nativeSetMenuPaused(boolean paused);
    private static native void nativeSetOverlaySuppressed(boolean suppressed);
    private static native void nativeSetUserFramePaused(boolean paused);
    private static native boolean nativeIsUserFramePaused();
    private static native void nativeFrameStep();
    static native void nativeFrameStepExact(int frames);
    private static native void nativeFrameRewind();
    private static native int nativeGetRewindOffset();
    private static native int nativeGetHistoryCount();
    private static native int nativeGetSpeedPct();
    private static native void nativeSetSpeedPct(int pct);
    private static native long nativeGetFrameNumber();
    private static native void nativeLeaveGame();

    // Instant Replay Studio JNI bridge (package-private for InstantReplayOverlay & BugReportOverlay).
    static native boolean nativeEnterInstantReplay(boolean fromPause);
    static native void nativeExitInstantReplay();
    static native boolean nativeIsInstantReplayActive();
    static native boolean nativeConsumeReplayExitRequest();
    static native void nativeGetReplayStatus(int[] intsOut, float[] floatsOut);
    static native void nativeReplayTogglePlay();
    static native void nativeReplaySetPlaying(boolean playing);
    static native void nativeReplayToggleReverse();
    static native void nativeReplayStep(int delta);
    static native void nativeReplayScrub(int frameIndex);
    static native void nativeReplaySetSpeed(int pct);
    static native void nativeReplayCycleSpeed(int dir);
    static native void nativeReplayToggleAbLoop();
    static native void nativeReplayClearAbLoop();
    static native void nativeReplayJumpStart();
    static native void nativeReplayToggleTrim();
    static native void nativeReplayPanBy(float dx, float dy);
    static native void nativeReplayZoomBy(float factor, float fx, float fy);
    static native void nativeReplayResetCamera();
    static native void nativeReplayCycleZoomPreset();
    static native void nativeReplayRotateCamera(int quarterTurnsCw);
    static native void nativeReplaySetCameraRot(int quarterTurnsCw);
    static native void nativeReplayToggleHud();
    static native void nativeReplaySetHoldScrub(int dir);
    static native void nativeReplayUpdatePad(long buttons, float lx, float ly, float rx, float ry, float lt, float rt);

    // Bug Report mode JNI bridge (package-private for BugReportOverlay).
    static native int nativeGetInstantReplayOffset();
    static native float[] nativeGetPresentTransform();
    static native String nativeGetReplayFrameInfo(int offset);
    static native byte[] nativeGetReplayFrameJpeg(int offset);
    static native void nativeArmDeepCapture();
    static native boolean nativeHasDeepCapture();
    static native void nativeClearDeepCapture();
    static native String nativeExportBugReport(
            String outDir, int bugOff, int beforeOff, int afterOff, boolean includeBurst,
            boolean hasRoi, float u0, float v0, float u1, float v1,
            String tags, String notes, String deviceInfo);

    private final boolean es = Locale.getDefault().getLanguage().equals("es");
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final Map<String, String> config = new LinkedHashMap<>();

    private View edgePanel;
    private FrameLayout menuPanel;
    private FrameLayout editorPanel;
    private InstantReplayOverlay replayPanel;
    private FrameLayout bugReportPanel;
    private BugReportOverlay bugReportView;
    private LinearLayout pauseBarPanel;
    private TextView pauseBarLabel;
    private boolean edgeAttached;
    private boolean pauseBarAttached;
    private boolean menuOpen;
    private boolean editorOpen;
    private boolean replayOpen;
    private boolean bugReportOpen;
    private boolean replayPortrait;

    // Live UI references inside the open sidebar so frame/speed controls refresh instantly.
    private TextView menuSubtitle;
    private TextView frameStatusText;
    private Button menuReplayBtn;
    private Button pauseToggleBtn;
    private Button menuRewBtn;
    private Button menuStepBtn;
    private Button pauseBarRewBtn;
    private Button pauseBarStepBtn;
    private final List<Button> speedChips = new ArrayList<>();
    private final int[] speedChipVals = {100, 75, 50, 35, 25, 10};

    private String t(String spanish, String english) { return es ? spanish : english; }

    private int dp(int v) { return Math.round(v * getResources().getDisplayMetrics().density); }

    private static GradientDrawable pillBg(int fillColor, int strokeColor, int strokePx, float radiusPx) {
        GradientDrawable gd = new GradientDrawable();
        gd.setColor(fillColor);
        gd.setCornerRadius(radiusPx);
        if (strokePx > 0) gd.setStroke(strokePx, strokeColor);
        return gd;
    }

    private final Runnable pausePollTask = new Runnable() {
        @Override
        public void run() {
            if (isFinishing() || isDestroyed()) return;
            if (nativeOk) {
                boolean upaused = nativeIsUserFramePaused();
                if (upaused && !menuOpen && !editorOpen && !replayOpen && !bugReportOpen) {
                    ensurePauseBar();
                    refreshPauseBarText();
                } else {
                    removePauseBar();
                }
                if (menuOpen) refreshMenuPlaybackState();
            }
            ui.postDelayed(this, 180);
        }
    };

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        final View decor = getWindow().getDecorView();
        decor.post(new Runnable() {
            @Override
            public void run() {
                applyGestureExclusion(decor);
                attachEdgeHandle(decor);
            }
        });
        decor.addOnLayoutChangeListener(new View.OnLayoutChangeListener() {
            @Override
            public void onLayoutChange(View v, int l, int t, int r, int b, int ol, int ot, int or_, int ob) {
                if (r - l != or_ - ol || b - t != ob - ot) applyGestureExclusion(v);
                if (!edgeAttached) attachEdgeHandle(v);
            }
        });
        ui.postDelayed(pausePollTask, 400);
    }

    @Override
    public void onAttachedToWindow() {
        super.onAttachedToWindow();
        View decor = getWindow().getDecorView();
        applyGestureExclusion(decor);
        attachEdgeHandle(decor);
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) {
            View decor = getWindow().getDecorView();
            applyGestureExclusion(decor);
            attachEdgeHandle(decor);
        }
    }

    @Override
    protected void onDestroy() {
        ui.removeCallbacks(pausePollTask);
        if (nativeOk) {
            try {
                nativeExitInstantReplay();
                nativeSetOverlaySuppressed(false);
                nativeSetMenuPaused(false);
            } catch (Throwable ignored) {
            }
        }
        if (bugReportView != null) {
            bugReportView.cleanup();
            bugReportView = null;
        }
        removePanelQuiet(bugReportPanel);
        bugReportPanel = null;
        bugReportOpen = false;
        if (replayPanel != null) {
            replayPanel.cleanup();
            removePanelQuiet(replayPanel);
            replayPanel = null;
        }
        replayOpen = false;
        if (replayPortrait) {
            replayPortrait = false;
            try { setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE); } catch (Throwable ignored) {}
        }
        removePanelQuiet(editorPanel);
        editorPanel = null;
        editorOpen = false;
        removePanelQuiet(menuPanel);
        menuPanel = null;
        menuOpen = false;
        removePauseBar();
        removePanelQuiet(edgePanel);
        edgePanel = null;
        edgeAttached = false;
        super.onDestroy();
    }

    private void applyGestureExclusion(View v) {
        if (Build.VERSION.SDK_INT < 29 || v == null) return;
        int h = v.getHeight();
        if (h <= 0) return;
        // Android caps system gesture exclusion to 200dp per edge: center it vertically on the outer left edge so
        // sliding from outer left -> right opens the in-game sidebar instead of firing System Back.
        int band = Math.min(h, dp(200));
        int top = Math.max(0, (h - band) / 2);
        v.setSystemGestureExclusionRects(Collections.singletonList(new Rect(0, top, dp(42), top + band)));
    }

    private void removePanelQuiet(View v) {
        if (v == null) return;
        try {
            getWindowManager().removeViewImmediate(v);
        } catch (Throwable ignored) {
        }
    }

    /** Called from C++ (platform_android.cpp UI pipe) when a swipe from the outer left edge is detected on the game surface. */
    public void openMenuFromNative() {
        if (isFinishing() || isDestroyed() || menuOpen || editorOpen || replayOpen || bugReportOpen) return;
        openSidebar();
    }

    /** Called from C++ when the Instant Replay hotkey or on-screen RP button is triggered. */
    public void openReplayFromNative() {
        if (isFinishing() || isDestroyed() || editorOpen || replayOpen || bugReportOpen) return;
        openInstantReplay(false);
    }

    /** Called from C++ when + (Start) is pressed during battle. */
    public void showPauseReplayPromptFromNative() {
        // Keep unobstructed during battle; open Instant Replay via sidebar, pause bar, or hotkey.
    }

    // ---- Outer-left-edge grab strip ----------------------------------------------------------------------------

    private void attachEdgeHandle(View decor) {
        if (edgeAttached || isFinishing() || isDestroyed() || decor.getWindowToken() == null) return;
        edgeAttached = true;
        try {
            FrameLayout handle = new FrameLayout(this);
            View pill = new View(this);
            pill.setBackground(pillBg(Color.argb(85, 110, 206, 255), Color.argb(120, 255, 255, 255), dp(1), dp(3)));
            FrameLayout.LayoutParams plp = new FrameLayout.LayoutParams(dp(3), dp(46), Gravity.START | Gravity.CENTER_VERTICAL);
            plp.leftMargin = dp(1);
            handle.addView(pill, plp);

            handle.setOnTouchListener(new View.OnTouchListener() {
                float downX, downY;
                long downTime;
                boolean edgeValid;
                boolean fired;

                @Override
                public boolean onTouch(View v, MotionEvent e) {
                    if (menuOpen || editorOpen || replayOpen || bugReportOpen) return false;
                    switch (e.getActionMasked()) {
                        case MotionEvent.ACTION_DOWN:
                            downX = e.getRawX();
                            downY = e.getRawY();
                            downTime = e.getEventTime();
                            // Require starting strictly at the outer left edge of the display.
                            edgeValid = downX <= dp(18);
                            fired = false;
                            return edgeValid;
                        case MotionEvent.ACTION_MOVE: {
                            if (!edgeValid || fired) return edgeValid;
                            float dx = e.getRawX() - downX;
                            float dy = Math.abs(e.getRawY() - downY);
                            if (dy > dp(42) || dx < -dp(8)) {
                                edgeValid = false;
                                return false;
                            }
                            if (e.getEventTime() - downTime <= 550 && dx >= dp(64) && dx > dy * 2.0f) {
                                fired = true;
                                openSidebar();
                            }
                            return true;
                        }
                        case MotionEvent.ACTION_UP: {
                            if (edgeValid && !fired) {
                                float dx = e.getRawX() - downX;
                                float dy = Math.abs(e.getRawY() - downY);
                                if (e.getEventTime() - downTime <= 550 && dx >= dp(64) && dx > dy * 2.0f) {
                                    openSidebar();
                                }
                            }
                            edgeValid = false;
                            return true;
                        }
                        default:
                            edgeValid = false;
                            return false;
                    }
                }
            });

            if (Build.VERSION.SDK_INT >= 29) {
                handle.addOnLayoutChangeListener(new View.OnLayoutChangeListener() {
                    @Override
                    public void onLayoutChange(View v, int l, int t, int r, int b, int ol, int ot, int or_, int ob) {
                        int h = b - t;
                        if (r > l && h > 0) {
                            int band = Math.min(h, dp(200));
                            int top = Math.max(0, (h - band) / 2);
                            v.setSystemGestureExclusionRects(Collections.singletonList(new Rect(0, top, r - l, top + band)));
                        }
                    }
                });
            }

            WindowManager.LayoutParams lp = new WindowManager.LayoutParams(
                    dp(12), dp(180),
                    WindowManager.LayoutParams.TYPE_APPLICATION_PANEL,
                    WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE
                            | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN
                            | WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS,
                    PixelFormat.TRANSLUCENT);
            lp.gravity = Gravity.START | Gravity.CENTER_VERTICAL;
            lp.token = decor.getWindowToken();
            lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            lp.setTitle("bbcf-edge-handle");
            getWindowManager().addView(handle, lp);
            edgePanel = handle;
            Log.i(TAG, "Left-edge slide handle attached");
        } catch (Throwable t) {
            edgeAttached = false;
            Log.e(TAG, "Edge handle failed: " + t);
        }
    }

    // ---- Compact top-center pause / frame-step bar (shown while user-paused and menu is closed) ---------------

    private void ensurePauseBar() {
        if (pauseBarAttached || isFinishing() || isDestroyed()) return;
        View decor = getWindow().getDecorView();
        if (decor == null || decor.getWindowToken() == null) return;
        try {
            LinearLayout bar = new LinearLayout(this);
            bar.setOrientation(LinearLayout.HORIZONTAL);
            bar.setGravity(Gravity.CENTER_VERTICAL);
            bar.setPadding(dp(5), dp(2), dp(5), dp(2));
            bar.setBackground(pillBg(Color.argb(135, 10, 16, 28), Color.argb(105, 56, 182, 255), dp(1), dp(12)));
            bar.setAlpha(0.62f);

            pauseBarLabel = new TextView(this);
            pauseBarLabel.setTextColor(Color.rgb(255, 214, 112));
            pauseBarLabel.setTextSize(10);
            pauseBarLabel.setTypeface(Typeface.DEFAULT_BOLD);
            pauseBarLabel.setPadding(dp(3), 0, dp(5), 0);
            bar.addView(pauseBarLabel);

            int step = FrameStepDialog.readStep(Launcher.readConfig(configFile()));
            pauseBarRewBtn = miniBarBtn("◀-" + step, Color.argb(185, 168, 102, 24));
            pauseBarStepBtn = miniBarBtn("+" + step + "▶", Color.argb(185, 30, 122, 198));
            Button replayBtn = miniBarBtn("🎬", Color.argb(195, 22, 134, 186));
            Button playBtn = miniBarBtn("▶", Color.argb(185, 26, 138, 88));
            Button optBtn = miniBarBtn("☰", Color.argb(175, 52, 68, 92));

            pauseBarRewBtn.setOnClickListener(new View.OnClickListener() {
                @Override
                public void onClick(View v) {
                    if (nativeOk) nativeFrameRewind();
                    refreshPauseBarText();
                }
            });
            pauseBarStepBtn.setOnClickListener(new View.OnClickListener() {
                @Override
                public void onClick(View v) {
                    if (nativeOk) nativeFrameStep();
                    ui.postDelayed(new Runnable() {
                        @Override
                        public void run() { refreshPauseBarText(); }
                    }, 60);
                }
            });
            replayBtn.setOnClickListener(new View.OnClickListener() {
                @Override
                public void onClick(View v) {
                    openInstantReplay(false);
                }
            });
            playBtn.setOnClickListener(new View.OnClickListener() {
                @Override
                public void onClick(View v) {
                    if (nativeOk) nativeSetUserFramePaused(false);
                    removePauseBar();
                }
            });
            optBtn.setOnClickListener(new View.OnClickListener() {
                @Override
                public void onClick(View v) {
                    openSidebar();
                }
            });

            for (Button b : new Button[] {pauseBarRewBtn, pauseBarStepBtn, replayBtn, playBtn, optBtn}) {
                LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-2, dp(22));
                lp.leftMargin = dp(3);
                bar.addView(b, lp);
            }

            WindowManager.LayoutParams lp = new WindowManager.LayoutParams(
                    WindowManager.LayoutParams.WRAP_CONTENT, WindowManager.LayoutParams.WRAP_CONTENT,
                    WindowManager.LayoutParams.TYPE_APPLICATION_PANEL,
                    WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE
                            | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN
                            | WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS,
                    PixelFormat.TRANSLUCENT);
            lp.gravity = Gravity.TOP | Gravity.CENTER_HORIZONTAL;
            lp.y = dp(3);
            lp.token = decor.getWindowToken();
            lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            lp.setTitle("bbcf-pause-bar");
            getWindowManager().addView(bar, lp);
            pauseBarPanel = bar;
            pauseBarAttached = true;
            refreshPauseBarText();
        } catch (Throwable t) {
            Log.e(TAG, "Pause bar failed: " + t);
        }
    }

    private void refreshPauseBarText() {
        if (pauseBarLabel == null || !nativeOk) return;
        int off = nativeGetRewindOffset();
        int hist = Math.max(0, nativeGetHistoryCount() - 1);
        long frame = nativeGetFrameNumber();
        if (off > 0) {
            pauseBarLabel.setText(String.format(Locale.US, "F#%d  [-%d/%d]", frame, off, hist));
        } else {
            pauseBarLabel.setText(String.format(Locale.US, t("PAUSA · F#%d", "PAUSED · F#%d"), frame));
        }
    }

    private void removePauseBar() {
        if (!pauseBarAttached) return;
        removePanelQuiet(pauseBarPanel);
        pauseBarPanel = null;
        pauseBarLabel = null;
        pauseBarRewBtn = null;
        pauseBarStepBtn = null;
        pauseBarAttached = false;
    }

    private Button miniBarBtn(String text, int bg) {
        Button b = new Button(this);
        b.setText(text);
        b.setAllCaps(false);
        b.setTextColor(Color.WHITE);
        b.setTextSize(10);
        b.setTypeface(Typeface.DEFAULT_BOLD);
        b.setBackground(pillBg(bg, Color.argb(45, 255, 255, 255), dp(1), dp(9)));
        b.setPadding(dp(6), 0, dp(6), 0);
        b.setMinWidth(0);
        b.setMinimumWidth(0);
        b.setMinHeight(0);
        b.setMinimumHeight(0);
        return b;
    }

    // ---- In-Game Sidebar Drawer --------------------------------------------------------------------------------

    private void openSidebar() {
        if (menuOpen || editorOpen || replayOpen || bugReportOpen || isFinishing() || isDestroyed()) return;
        View decor = getWindow().getDecorView();
        if (decor == null || decor.getWindowToken() == null) return;
        menuOpen = true;
        removePauseBar();
        if (nativeOk) nativeSetMenuPaused(true);

        config.clear();
        config.putAll(Launcher.readConfig(configFile()));
        speedChips.clear();

        final FrameLayout overlay = new FrameLayout(this) {
            @Override
            public boolean dispatchKeyEvent(KeyEvent event) {
                if (event.getKeyCode() == KeyEvent.KEYCODE_BACK && event.getAction() == KeyEvent.ACTION_UP) {
                    closeSidebar();
                    return true;
                }
                return super.dispatchKeyEvent(event);
            }
        };
        overlay.setBackgroundColor(Color.argb(130, 0, 6, 16));
        overlay.setFocusableInTouchMode(true);
        overlay.requestFocus();

        int screenW = getResources().getDisplayMetrics().widthPixels;
        final int drawerW = Math.min(dp(340), Math.round(screenW * 0.78f));

        // Clicking outside the drawer closes it.
        View scrimTap = new View(this);
        scrimTap.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) { closeSidebar(); }
        });
        overlay.addView(scrimTap, new FrameLayout.LayoutParams(-1, -1));

        final LinearLayout drawer = new LinearLayout(this);
        drawer.setOrientation(LinearLayout.VERTICAL);
        drawer.setBackgroundColor(Color.argb(244, 12, 20, 34));
        drawer.setPadding(dp(14), dp(12), dp(14), dp(12));
        drawer.setClickable(true);

        // Allow swiping left on the drawer to dismiss it.
        drawer.setOnTouchListener(new View.OnTouchListener() {
            float downX;
            @Override
            public boolean onTouch(View v, MotionEvent e) {
                if (e.getActionMasked() == MotionEvent.ACTION_DOWN) {
                    downX = e.getRawX();
                } else if (e.getActionMasked() == MotionEvent.ACTION_UP) {
                    if (downX - e.getRawX() > dp(65)) closeSidebar();
                }
                return false;
            }
        });

        // Header row
        LinearLayout header = new LinearLayout(this);
        header.setOrientation(LinearLayout.HORIZONTAL);
        header.setGravity(Gravity.CENTER_VERTICAL);
        header.setPadding(0, 0, 0, dp(10));

        LinearLayout titleCol = new LinearLayout(this);
        titleCol.setOrientation(LinearLayout.VERTICAL);
        TextView title = new TextView(this);
        title.setText(t("Menú en juego · BBCF", "In-Game Menu · BBCF"));
        title.setTextColor(Color.rgb(64, 190, 255));
        title.setTextSize(17);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        titleCol.addView(title);

        menuSubtitle = new TextView(this);
        menuSubtitle.setTextColor(Color.rgb(174, 198, 224));
        menuSubtitle.setTextSize(12);
        titleCol.addView(menuSubtitle);
        header.addView(titleCol, new LinearLayout.LayoutParams(0, -2, 1));

        Button resumeBtn = actionBtn(t("▶ Volver", "▶ Resume"), Color.rgb(28, 146, 96));
        resumeBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) { closeSidebar(); }
        });
        header.addView(resumeBtn, new LinearLayout.LayoutParams(-2, dp(34)));
        drawer.addView(header);

        // Scrollable body
        ScrollView scroll = new ScrollView(this);
        LinearLayout body = new LinearLayout(this);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setPadding(0, 0, 0, dp(12));

        // 1. Frame & Speed Controls section
        body.addView(sectionHeader(t("Control de cuadros y cámara lenta", "Frame & Slow-Motion Controls")));

        menuReplayBtn = actionBtn(t("🎬 Instant Replay", "🎬 Instant Replay"), Color.rgb(24, 134, 198));
        menuReplayBtn.setTextSize(13);
        menuReplayBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) { openInstantReplay(false); }
        });
        LinearLayout.LayoutParams rblp = new LinearLayout.LayoutParams(-1, dp(38));
        rblp.topMargin = dp(4);
        rblp.bottomMargin = dp(4);
        body.addView(menuReplayBtn, rblp);

        LinearLayout frameRow = new LinearLayout(this);
        frameRow.setOrientation(LinearLayout.HORIZONTAL);
        frameRow.setPadding(0, dp(4), 0, dp(4));

        final int initStep = FrameStepDialog.readStep(config);
        pauseToggleBtn = actionBtn(t("⏸ Pausar", "⏸ Pause"), Color.rgb(196, 124, 24));
        menuRewBtn = actionBtn("⏮ -" + initStep, Color.rgb(142, 86, 36));
        menuStepBtn = actionBtn("⏭ +" + initStep, Color.rgb(32, 132, 220));

        pauseToggleBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                if (!nativeOk) return;
                boolean next = !nativeIsUserFramePaused();
                nativeSetUserFramePaused(next);
                refreshMenuPlaybackState();
            }
        });
        menuRewBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                if (!nativeOk) return;
                nativeFrameRewind();
                refreshMenuPlaybackState();
            }
        });
        menuStepBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                if (!nativeOk) return;
                nativeFrameStep();
                ui.postDelayed(new Runnable() {
                    @Override
                    public void run() { refreshMenuPlaybackState(); }
                }, 60);
            }
        });

        for (Button b : new Button[] {pauseToggleBtn, menuRewBtn, menuStepBtn}) {
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, dp(36), 1);
            lp.rightMargin = dp(4);
            frameRow.addView(b, lp);
        }
        body.addView(frameRow);

        frameStatusText = new TextView(this);
        frameStatusText.setTextColor(Color.rgb(190, 210, 232));
        frameStatusText.setTextSize(11);
        frameStatusText.setPadding(dp(2), dp(2), dp(2), dp(6));
        body.addView(frameStatusText);

        // Live speed selector chips
        LinearLayout speedRow = new LinearLayout(this);
        speedRow.setOrientation(LinearLayout.HORIZONTAL);
        speedRow.setPadding(0, dp(2), 0, dp(8));
        for (final int spd : speedChipVals) {
            Button chip = actionBtn(spd + "%", Color.rgb(36, 50, 72));
            chip.setTextSize(11);
            chip.setPadding(dp(4), 0, dp(4), 0);
            chip.setTag(spd);
            chip.setOnClickListener(new View.OnClickListener() {
                @Override
                public void onClick(View v) {
                    if (nativeOk) nativeSetSpeedPct(spd);
                    refreshMenuPlaybackState();
                }
            });
            speedChips.add(chip);
            LinearLayout.LayoutParams clp = new LinearLayout.LayoutParams(0, dp(32), 1);
            clp.rightMargin = dp(3);
            speedRow.addView(chip, clp);
        }
        body.addView(speedRow);

        // 2. Touch Controls section
        body.addView(sectionHeader(t("Controles táctiles (en vivo)", "Touchscreen Controls (Live)")));

        Button editLiveBtn = actionBtn(t("✎ Editar botones y macros en pantalla", "✎ Edit Touch Controls & Macros (Live)"),
                Color.rgb(32, 136, 230));
        editLiveBtn.setTextSize(13);
        editLiveBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) { openLiveControlsEditor(); }
        });
        LinearLayout.LayoutParams elp = new LinearLayout.LayoutParams(-1, dp(40));
        elp.topMargin = dp(4);
        elp.bottomMargin = dp(6);
        body.addView(editLiveBtn, elp);

        Button padBindBtn = actionBtn(t("🎮 Mapear mando físico (atajos y macros)", "🎮 Map Physical Gamepad (Hotkeys & Macros)"),
                Color.rgb(86, 62, 158));
        padBindBtn.setTextSize(13);
        padBindBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                GamepadBindingsDialog.show(GameActivity.this, new Runnable() {
                    @Override
                    public void run() {
                        config.clear();
                        config.putAll(Launcher.readConfig(configFile()));
                        if (nativeOk) nativeReloadConfig();
                    }
                });
            }
        });
        LinearLayout.LayoutParams glp = new LinearLayout.LayoutParams(-1, dp(38));
        glp.bottomMargin = dp(8);
        body.addView(padBindBtn, glp);

        addLiveCycleRow(body, "NX_FRAME_CTRL",
                t("Botones F- / F+ en pantalla", "On-screen Frame Buttons (F- / F+)"),
                new String[] {"0", "1"},
                new String[] {"No", "Sí"},
                new String[] {"Off", "On"}, "0", true);
        addFrameStepPickerRow(body);
        addLiveCycleRow(body, "NX_SLOWMO_MODE",
                t("Botón cámara lenta", "Slow-motion button"),
                new String[] {"0", "1", "2", "3"},
                new String[] {"No", "Alternar", "Mantener", "Ciclar"},
                new String[] {"Off", "Toggle", "Hold", "Cycle"}, "0", true);
        addLiveCycleRow(body, "NX_SLOWMO_SPEED",
                t("Velocidad cámara lenta", "Slow-motion speed"),
                new String[] {"75", "50", "35", "25", "15", "10"},
                new String[] {"75%", "50%", "35%", "25%", "15%", "10%"},
                new String[] {"75%", "50%", "35%", "25%", "15%", "10%"}, "50", true);
        addLiveCycleRow(body, "NX_TOUCH_SHOW",
                t("Controles táctiles", "On-screen controls"),
                new String[] {"1", "0"},
                new String[] {"Activados", "Desactivados"},
                new String[] {"On", "Off"}, "1", true);
        addLiveCycleRow(body, "NX_TOUCH_HIDE",
                t("Ocultar controles", "Hide controls"),
                new String[] {"0", "1"},
                new String[] {"Visibles", "Invisibles"},
                new String[] {"Visible", "Invisible"}, "0", true);
        addLiveCycleRow(body, "NX_TOUCH_LABELS",
                t("Etiquetas", "Button labels"),
                new String[] {"0", "1"},
                new String[] {"BBCF (A B C D)", "Switch"},
                new String[] {"BBCF (A B C D)", "Switch"}, "0", true);
        addLiveCycleRow(body, "NX_TOUCH_STICK_MODE",
                t("Stick táctil", "Touch stick mode"),
                new String[] {"1", "0", "2"},
                new String[] {"Flotante 8-dir", "Fijo 8-dir", "Analógico"},
                new String[] {"Floating 8-Way", "Fixed 8-Way", "Classic"}, "1", true);
        addLiveCycleRow(body, "NX_TOUCH_DIAG",
                t("Sensibilidad diagonal", "Diagonal sensitivity"),
                new String[] {"1", "0", "2"},
                new String[] {"Fácil (54°)", "Equilibrada", "Estricta"},
                new String[] {"Easy (54°)", "Balanced", "Strict"}, "1", true);
        addLiveCycleRow(body, "NX_TOUCH_SIZE",
                t("Tamaño botones", "Button size"),
                new String[] {"80", "100", "115", "130"},
                new String[] {"80%", "100%", "115%", "130%"},
                new String[] {"80%", "100%", "115%", "130%"}, "100", true);
        addLiveCycleRow(body, "NX_TOUCH_OPACITY",
                t("Opacidad", "Button opacity"),
                new String[] {"30", "50", "75", "85", "100"},
                new String[] {"30%", "50%", "75%", "85%", "100%"},
                new String[] {"30%", "50%", "75%", "85%", "100%"}, "85", true);

        // 3. Display & Gameplay Settings section
        body.addView(sectionHeader(t("Pantalla y rendimiento", "Display & Performance")));

        addLiveCycleRow(body, "NX_STRETCH",
                t("Pantalla completa", "Fullscreen"),
                new String[] {"0", "1", "2"},
                new String[] {"Bordes negros", "Estirar", "Recortar"},
                new String[] {"Black bars", "Stretch", "Fill crop"}, "0", true);
        addLiveCycleRow(body, "NX_SHOW_FPS",
                t("Contador FPS", "FPS counter"),
                new String[] {"0", "1"},
                new String[] {"No", "Sí"},
                new String[] {"Off", "On"}, "0", true);
        addLiveCycleRow(body, "NX_FRAMESKIP",
                t("Saltar cuadros", "Skip frames"),
                new String[] {"1", "0"},
                new String[] {"Automático", "Nunca"},
                new String[] {"Auto", "Never"}, "1", true);
        if ("1".equals(config.get("NX_REWIND_BUFFER"))) config.put("NX_REWIND_BUFFER", "300");
        addLiveCycleRow(body, "NX_REWIND_BUFFER",
                t("Búfer de rebobinado visual", "Visual rewind buffer"),
                new String[] {"0", "90", "180", "300", "600"},
                new String[] {"Desactivado", "90 cuadros", "180 cuadros", "300 cuadros", "600 cuadros"},
                new String[] {"Off", "90 frames", "180 frames", "300 frames", "600 frames"}, "300", true);
        addLiveCycleRow(body, "NX_REWIND_QUALITY",
                t("Calidad de repetición", "Instant Replay quality"),
                new String[] {"0", "1", "2", "3"},
                new String[] {"360p (Mín RAM)", "540p (Rápido)", "720p (HD)", "Full HD (Q93)"},
                new String[] {"360p (Low RAM)", "540p (Fast)", "720p (HD)", "Full HD (Q93)"}, "1", true);
        addLiveCycleRow(body, "NX_REPLAY_RATE",
                t("Frecuencia de repetición", "Replay capture rate"),
                new String[] {"30", "60"},
                new String[] {"Smart 30fps", "60fps (Todos)"},
                new String[] {"Smart 30fps", "60fps (All)"}, "30", true);
        addLiveCycleRow(body, "NX_REPLAY_TELEMETRY",
                t("Telemetría de bugs (NVN)", "Bug report telemetry"),
                new String[] {"1", "0"},
                new String[] {"Activada", "Desactivada"},
                new String[] {"On", "Off"}, "1", true);
        addLiveCycleRow(body, "NX_GAMEPAD_LAYOUT",
                t("Mando físico", "Physical gamepad"),
                new String[] {"0", "1"},
                new String[] {"Nintendo", "Xbox / PC"},
                new String[] {"Nintendo", "Xbox / PC"}, "0", true);
        addLiveCycleRow(body, "NX_RENDER_RES",
                t("Resolución (reiniciar)", "Resolution (restart)"),
                new String[] {"720p", "540p", "480p", "1080p"},
                new String[] {"720p", "540p (Rápido)", "480p (Máx FPS)", "1080p"},
                new String[] {"720p", "540p (Fast)", "480p (Max FPS)", "1080p"}, "720p", false);
        addLiveCycleRow(body, "GRAPHICS",
                t("Texturas (reiniciar)", "Textures (restart)"),
                new String[] {"high", "medium", "low"},
                new String[] {"Altas", "Medias", "Bajas"},
                new String[] {"High", "Medium", "Low"}, "high", false);

        // 4. Save Data Slots section (Backup / Restore user/save/)
        body.addView(sectionHeader(t("Ranuras de datos guardados", "Save Data Backup Slots")));
        TextView saveNote = new TextView(this);
        saveNote.setText(t(
                "Copia/restaura tus archivos de guardado (user/save). En modo NCE nativo no existen estados instantáneos de RAM; al restaurar una ranura, reinicia para cargarla.",
                "Backs up & restores game save files (user/save). Native NCE execution cannot snapshot live mid-match RAM/GPU state; restart after loading a slot."));
        saveNote.setTextColor(Color.rgb(156, 178, 204));
        saveNote.setTextSize(11);
        saveNote.setPadding(0, dp(2), 0, dp(6));
        body.addView(saveNote);

        for (int slot = 1; slot <= 3; slot++) {
            addSaveSlotRow(body, slot);
        }

        // 5. Exit button
        Button exitBtn = actionBtn(t("Salir al lanzador", "Exit to Launcher"), Color.rgb(148, 46, 56));
        exitBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                new AlertDialog.Builder(GameActivity.this)
                        .setTitle(t("Salir del juego", "Exit Game"))
                        .setMessage(t("¿Volver al lanzador? El progreso sin guardar se perderá.",
                                "Return to the launcher? Unsaved progress will be lost."))
                        .setPositiveButton(t("Salir", "Exit"), new DialogInterface.OnClickListener() {
                            @Override
                            public void onClick(DialogInterface d, int w) {
                                if (nativeOk) nativeLeaveGame();
                                else finish();
                            }
                        })
                        .setNegativeButton(t("Cancelar", "Cancel"), null)
                        .show();
            }
        });
        LinearLayout.LayoutParams xlp = new LinearLayout.LayoutParams(-1, dp(38));
        xlp.topMargin = dp(12);
        body.addView(exitBtn, xlp);

        scroll.addView(body);
        drawer.addView(scroll, new LinearLayout.LayoutParams(-1, 0, 1));

        overlay.addView(drawer, new FrameLayout.LayoutParams(drawerW, -1, Gravity.START));
        drawer.setTranslationX(-drawerW);
        drawer.animate().translationX(0).setDuration(170).start();

        try {
            WindowManager.LayoutParams lp = new WindowManager.LayoutParams(
                    WindowManager.LayoutParams.MATCH_PARENT, WindowManager.LayoutParams.MATCH_PARENT,
                    WindowManager.LayoutParams.TYPE_APPLICATION_PANEL,
                    WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN
                            | WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS,
                    PixelFormat.TRANSLUCENT);
            lp.token = decor.getWindowToken();
            lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            lp.setTitle("bbcf-ingame-menu");
            getWindowManager().addView(overlay, lp);
            menuPanel = overlay;
            refreshMenuPlaybackState();
        } catch (Throwable t) {
            menuOpen = false;
            if (nativeOk) nativeSetMenuPaused(false);
            Log.e(TAG, "In-game sidebar failed: " + t);
        }
    }

    private void closeSidebar() {
        if (!menuOpen) return;
        menuOpen = false;
        removePanelQuiet(menuPanel);
        menuPanel = null;
        menuSubtitle = null;
        frameStatusText = null;
        menuReplayBtn = null;
        pauseToggleBtn = null;
        menuRewBtn = null;
        menuStepBtn = null;
        speedChips.clear();
        if (nativeOk) {
            nativeSetMenuPaused(false);
            if (nativeIsUserFramePaused()) ensurePauseBar();
        }
    }

    private void refreshMenuPlaybackState() {
        if (!menuOpen || !nativeOk) return;
        long frame = nativeGetFrameNumber();
        int spd = nativeGetSpeedPct();
        boolean upaused = nativeIsUserFramePaused();
        int off = nativeGetRewindOffset();
        int hist = Math.max(0, nativeGetHistoryCount() - 1);

        if (menuSubtitle != null) {
            menuSubtitle.setText(String.format(Locale.US, "Frame #%d · %d%%", frame, spd));
        }
        if (menuReplayBtn != null) {
            int rate = "60".equals(config.get("NX_REPLAY_RATE")) ? 60 : 30;
            float sec = hist / (float) rate;
            menuReplayBtn.setText(hist > 0
                    ? String.format(Locale.US, t("🎬 Instant Replay (%.1fs listos)", "🎬 Instant Replay (%.1fs ready)"), sec)
                    : t("🎬 Instant Replay (sin búfer)", "🎬 Instant Replay (no buffer)"));
        }
        if (pauseToggleBtn != null) {
            pauseToggleBtn.setText(upaused ? t("▶ Quitar pausa", "▶ Unpause") : t("⏸ Pausar cuadro", "⏸ Pause Frame"));
            pauseToggleBtn.setBackground(pillBg(upaused ? Color.rgb(28, 146, 96) : Color.rgb(196, 124, 24),
                    Color.argb(60, 255, 255, 255), dp(1), dp(6)));
        }
        if (frameStatusText != null) {
            if (off > 0) {
                frameStatusText.setText(String.format(Locale.US,
                        t("Rebobinado visual: -%d / %d cuadros (solo inspección; +1 vuelve al directo)",
                                "Visual rewind: -%d / %d frames (inspection only; +1 returns to live)"),
                        off, hist));
            } else if (upaused) {
                frameStatusText.setText(String.format(Locale.US,
                        t("Pausado en cuadro #%d · Historial visual: %d cuadros",
                                "Paused at frame #%d · Visual history: %d frames"),
                        frame, hist));
            } else {
                frameStatusText.setText(String.format(Locale.US,
                        t("En vivo · Historial visual disponible: %d cuadros (al cerrar continúa)",
                                "Live · Visual history buffer: %d frames (resumes when menu closes)"),
                        hist));
            }
        }
        for (Button chip : speedChips) {
            int val = (Integer) chip.getTag();
            boolean active = (val == spd);
            chip.setBackground(pillBg(active ? Color.rgb(22, 152, 114) : Color.rgb(34, 48, 70),
                    active ? Color.WHITE : Color.argb(50, 255, 255, 255), dp(1), dp(6)));
        }
    }

    // ---- Instant Replay Studio Overlay & Bug Report Mode Switcher ---------------------------------------------

    private void openInstantReplay(boolean fromPausePrompt) {
        if (replayOpen || bugReportOpen || editorOpen || isFinishing() || isDestroyed() || !nativeOk) return;
        View decor = getWindow().getDecorView();
        if (decor == null || decor.getWindowToken() == null) return;

        if (!nativeEnterInstantReplay(fromPausePrompt)) {
            Toast.makeText(this,
                    t("Sin cuadros grabados para Instant Replay (activa el búfer en Ajustes)",
                            "No recorded frames for Instant Replay (enable buffer in Settings)"),
                    Toast.LENGTH_SHORT).show();
            return;
        }

        removePauseBar();
        if (menuOpen) {
            menuOpen = false;
            removePanelQuiet(menuPanel);
            menuPanel = null;
            menuSubtitle = null;
            frameStatusText = null;
            menuReplayBtn = null;
            pauseToggleBtn = null;
            menuRewBtn = null;
            menuStepBtn = null;
            speedChips.clear();
            nativeSetMenuPaused(false);
        }

        replayOpen = true;
        Map<String, String> cfg = Launcher.readConfig(configFile());
        boolean swapAbxy = "1".equals(cfg.get("NX_GAMEPAD_LAYOUT"));
        int rateHz = 30;
        try {
            String rv = cfg.get("NX_REPLAY_RATE");
            if (rv != null) rateHz = Integer.parseInt(rv.trim());
        } catch (Throwable ignored) {}
        float captureFps = (rateHz <= 35) ? 30.0f : 60.0f;

        InstantReplayOverlay overlay = new InstantReplayOverlay(this, swapAbxy, captureFps, new Runnable() {
            @Override
            public void run() { closeInstantReplay(); }
        });

        try {
            WindowManager.LayoutParams lp = new WindowManager.LayoutParams(
                    WindowManager.LayoutParams.MATCH_PARENT, WindowManager.LayoutParams.MATCH_PARENT,
                    WindowManager.LayoutParams.TYPE_APPLICATION_PANEL,
                    WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN
                            | WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS,
                    PixelFormat.TRANSLUCENT);
            lp.token = decor.getWindowToken();
            lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            lp.setTitle("bbcf-instant-replay");
            getWindowManager().addView(overlay, lp);
            replayPanel = overlay;
            overlay.requestFocus();
        } catch (Throwable t) {
            replayOpen = false;
            nativeExitInstantReplay();
            Log.e(TAG, "Instant Replay overlay failed: " + t);
        }
    }

    void setReplayPortrait(boolean portrait) {
        if (!replayOpen) return;
        replayPortrait = portrait;
        try {
            setRequestedOrientation(portrait
                    ? ActivityInfo.SCREEN_ORIENTATION_PORTRAIT
                    : ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE);
        } catch (Throwable t) {
            Log.e(TAG, "setReplayPortrait failed: " + t);
        }
    }

    boolean isReplayPortrait() { return replayPortrait; }

    @Override
    public void onConfigurationChanged(Configuration newConfig) {
        super.onConfigurationChanged(newConfig);
        if (replayOpen && replayPanel != null) {
            replayPanel.onOrientationChanged(newConfig.orientation == Configuration.ORIENTATION_PORTRAIT);
        }
    }

    /** Switch smoothly from Instant Replay Studio into Bug Report mode without losing frame/camera/A-B state. */
    void switchReplayToBugReport() {
        if (!replayOpen || bugReportOpen || isFinishing() || isDestroyed()) return;
        View decor = getWindow().getDecorView();
        if (decor == null || decor.getWindowToken() == null) return;

        bugReportOpen = true;
        if (replayPanel != null) replayPanel.setVisibility(View.GONE);

        final FrameLayout wrap = new FrameLayout(this) {
            @Override
            public boolean dispatchKeyEvent(KeyEvent event) {
                if (event.getKeyCode() == KeyEvent.KEYCODE_BACK && event.getAction() == KeyEvent.ACTION_UP) {
                    switchBugReportToReplay();
                    return true;
                }
                return super.dispatchKeyEvent(event);
            }
        };
        wrap.setFocusableInTouchMode(true);
        wrap.requestFocus();

        BugReportOverlay panel = new BugReportOverlay(
                this,
                new Runnable() {
                    @Override
                    public void run() { switchBugReportToReplay(); }
                },
                new Runnable() {
                    @Override
                    public void run() { closeInstantReplay(); }
                });
        wrap.addView(panel, new FrameLayout.LayoutParams(-1, -1));

        try {
            WindowManager.LayoutParams lp = new WindowManager.LayoutParams(
                    WindowManager.LayoutParams.MATCH_PARENT, WindowManager.LayoutParams.MATCH_PARENT,
                    WindowManager.LayoutParams.TYPE_APPLICATION_PANEL,
                    WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN
                            | WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS,
                    PixelFormat.TRANSLUCENT);
            lp.token = decor.getWindowToken();
            lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            lp.setTitle("bbcf-bug-report");
            getWindowManager().addView(wrap, lp);
            bugReportPanel = wrap;
            bugReportView = panel;
        } catch (Throwable t) {
            bugReportOpen = false;
            panel.cleanup();
            if (replayPanel != null) replayPanel.setVisibility(View.VISIBLE);
            Log.e(TAG, "Bug Report overlay failed: " + t);
        }
    }

    /** Switch cleanly back from Bug Report mode to Instant Replay Studio. */
    void switchBugReportToReplay() {
        if (!bugReportOpen) return;
        bugReportOpen = false;
        if (bugReportView != null) {
            bugReportView.cleanup();
            bugReportView = null;
        }
        removePanelQuiet(bugReportPanel);
        bugReportPanel = null;
        if (replayPanel != null) {
            replayPanel.setVisibility(View.VISIBLE);
            replayPanel.requestFocus();
        }
    }

    private void closeInstantReplay() {
        if (bugReportOpen) {
            bugReportOpen = false;
            if (bugReportView != null) {
                bugReportView.cleanup();
                bugReportView = null;
            }
            removePanelQuiet(bugReportPanel);
            bugReportPanel = null;
        }
        if (!replayOpen) return;
        replayOpen = false;
        if (replayPanel != null) {
            replayPanel.cleanup();
            removePanelQuiet(replayPanel);
            replayPanel = null;
        }
        if (replayPortrait) {
            replayPortrait = false;
            try {
                setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE);
            } catch (Throwable ignored) {
            }
        }
        if (nativeOk) {
            nativeExitInstantReplay();
        }
        removePauseBar();
    }

    // ---- Live Translucent Controls Editor Overlay --------------------------------------------------------------

    private void openLiveControlsEditor() {
        if (editorOpen || replayOpen || bugReportOpen || isFinishing() || isDestroyed()) return;
        View decor = getWindow().getDecorView();
        if (decor == null || decor.getWindowToken() == null) return;

        // Close sidebar panel without unpausing the game!
        if (menuOpen) {
            menuOpen = false;
            removePanelQuiet(menuPanel);
            menuPanel = null;
            menuSubtitle = null;
            frameStatusText = null;
            pauseToggleBtn = null;
            speedChips.clear();
        }

        editorOpen = true;
        if (nativeOk) {
            nativeSetMenuPaused(true);
            nativeSetOverlaySuppressed(true);
        }

        final FrameLayout wrap = new FrameLayout(this) {
            @Override
            public boolean dispatchKeyEvent(KeyEvent event) {
                if (event.getKeyCode() == KeyEvent.KEYCODE_BACK && event.getAction() == KeyEvent.ACTION_UP) {
                    closeLiveControlsEditor(false);
                    return true;
                }
                return super.dispatchKeyEvent(event);
            }
        };
        wrap.setFocusableInTouchMode(true);
        wrap.requestFocus();

        ControlsEditorPanel panel = new ControlsEditorPanel(
                this,
                true,
                new Runnable() {
                    @Override
                    public void run() { closeLiveControlsEditor(true); }
                },
                new Runnable() {
                    @Override
                    public void run() { closeLiveControlsEditor(false); }
                });
        wrap.addView(panel, new FrameLayout.LayoutParams(-1, -1));

        try {
            WindowManager.LayoutParams lp = new WindowManager.LayoutParams(
                    WindowManager.LayoutParams.MATCH_PARENT, WindowManager.LayoutParams.MATCH_PARENT,
                    WindowManager.LayoutParams.TYPE_APPLICATION_PANEL,
                    WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN
                            | WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS,
                    PixelFormat.TRANSLUCENT);
            lp.token = decor.getWindowToken();
            lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            lp.setTitle("bbcf-live-controls-editor");
            getWindowManager().addView(wrap, lp);
            editorPanel = wrap;
        } catch (Throwable t) {
            editorOpen = false;
            if (nativeOk) {
                nativeSetOverlaySuppressed(false);
                nativeSetMenuPaused(false);
            }
            Log.e(TAG, "Live controls editor failed: " + t);
        }
    }

    private void closeLiveControlsEditor(boolean saved) {
        if (!editorOpen) return;
        editorOpen = false;
        removePanelQuiet(editorPanel);
        editorPanel = null;
        if (nativeOk) {
            if (saved) nativeReloadConfig();
            nativeSetOverlaySuppressed(false);
            nativeSetMenuPaused(false);
            if (nativeIsUserFramePaused()) ensurePauseBar();
        }
    }

    // ---- Settings & Save-Slot Helpers --------------------------------------------------------------------------

    private File configFile() { return new File(Launcher.dataDir(), "config.txt"); }

    private void persistAndApplyConfig(boolean live) {
        if (!Launcher.dataDir().exists()) Launcher.dataDir().mkdirs();
        // Keep resolution / texture derived keys synchronized with Launcher.java.
        String res = config.get("NX_RENDER_RES");
        if ("1080p".equals(res)) {
            config.put("NX_HANDHELD", "0");
            config.put("resolution", "1080p");
            config.put("NX_RENDER_RES", "1080p");
            config.put("NX_RES", "1080p");
        } else if (res != null) {
            String r = ("480p".equals(res) || "540p".equals(res)) ? res : "720p";
            config.put("NX_HANDHELD", "1");
            config.put("resolution", r);
            config.put("NX_RENDER_RES", r);
            config.put("NX_RES", r);
        }
        String preset = config.get("GRAPHICS");
        config.remove("NX_LOD_BIAS");
        if ("low".equals(preset)) config.put("NX_LOD_BIAS", "1");
        else if ("medium".equals(preset)) config.put("NX_LOD_BIAS", "0.5");

        Launcher.writeConfig(configFile(), config);
        if (live && nativeOk) {
            nativeReloadConfig();
            refreshMenuPlaybackState();
        }
    }

    private TextView sectionHeader(String text) {
        TextView tv = new TextView(this);
        tv.setText(text);
        tv.setTextColor(Color.rgb(92, 198, 255));
        tv.setTextSize(13);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setPadding(0, dp(10), 0, dp(4));
        return tv;
    }

    private Button actionBtn(String text, int bg) {
        Button b = new Button(this);
        b.setText(text);
        b.setAllCaps(false);
        b.setTextColor(Color.WHITE);
        b.setTextSize(12);
        b.setTypeface(Typeface.DEFAULT_BOLD);
        b.setBackground(pillBg(bg, Color.argb(60, 255, 255, 255), dp(1), dp(6)));
        b.setPadding(dp(8), 0, dp(8), 0);
        b.setMinWidth(0);
        b.setMinimumWidth(0);
        b.setMinHeight(0);
        b.setMinimumHeight(0);
        return b;
    }

    private void addFrameStepPickerRow(LinearLayout parent) {
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(0, dp(3), 0, dp(3));

        TextView tv = new TextView(this);
        tv.setText(t("Cuadros por toque (F− / F+)", "Frames per press (F− / F+)"));
        tv.setTextColor(Color.rgb(232, 240, 250));
        tv.setTextSize(13);
        row.addView(tv, new LinearLayout.LayoutParams(0, -2, 1));

        int cur = FrameStepDialog.readStep(config);
        final Button btn = actionBtn(cur + (cur == 1 ? t(" cuadro", " frame") : t(" cuadros", " frames")),
                Color.rgb(34, 52, 78));
        btn.setMinWidth(dp(106));
        btn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                int now = FrameStepDialog.readStep(config);
                FrameStepDialog.show(GameActivity.this, now, new FrameStepDialog.Listener() {
                    @Override
                    public void onStepSelected(int frames) {
                        config.put("NX_FRAME_STEP", String.valueOf(frames));
                        persistAndApplyConfig(true);
                        btn.setText(frames + (frames == 1 ? t(" cuadro", " frame") : t(" cuadros", " frames")));
                        if (menuRewBtn != null) menuRewBtn.setText("⏮ -" + frames);
                        if (menuStepBtn != null) menuStepBtn.setText("⏭ +" + frames);
                        if (pauseBarRewBtn != null) pauseBarRewBtn.setText("◀-" + frames);
                        if (pauseBarStepBtn != null) pauseBarStepBtn.setText("+" + frames + "▶");
                    }
                });
            }
        });
        row.addView(btn, new LinearLayout.LayoutParams(-2, dp(32)));
        parent.addView(row);
    }

    private void addLiveCycleRow(LinearLayout parent, final String key, String label,
                                 final String[] values, final String[] labelsEs, final String[] labelsEn,
                                 String defVal, final boolean live) {
        String cur = config.get(key);
        if (cur == null) cur = defVal;
        int initIdx = 0;
        for (int i = 0; i < values.length; i++) {
            if (values[i].equals(cur)) {
                initIdx = i;
                break;
            }
        }
        final int[] pick = {initIdx};

        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(0, dp(3), 0, dp(3));

        TextView tv = new TextView(this);
        tv.setText(label);
        tv.setTextColor(Color.rgb(232, 240, 250));
        tv.setTextSize(13);
        row.addView(tv, new LinearLayout.LayoutParams(0, -2, 1));

        final Button btn = actionBtn((es ? labelsEs : labelsEn)[pick[0]], Color.rgb(34, 52, 78));
        btn.setMinWidth(dp(106));
        btn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                pick[0] = (pick[0] + 1) % values.length;
                btn.setText((es ? labelsEs : labelsEn)[pick[0]]);
                config.put(key, values[pick[0]]);
                persistAndApplyConfig(live);
                if (!live) {
                    Toast.makeText(GameActivity.this,
                            t("Guardado (se aplicará al reiniciar)", "Saved (takes effect on restart)"),
                            Toast.LENGTH_SHORT).show();
                }
            }
        });
        row.addView(btn, new LinearLayout.LayoutParams(-2, dp(32)));
        parent.addView(row);
    }

    // ---- Save Data Backup / Restore Slots (user/save <-> save_slots/slotN) ------------------------------------

    private File liveSaveDir() { return new File(Launcher.dataDir(), "user/save"); }

    private File slotDir(int slot) { return new File(Launcher.dataDir(), "save_slots/slot" + slot); }

    private String slotSummary(int slot) {
        File meta = new File(slotDir(slot), ".slot_time");
        if (!meta.exists()) return t("Ranura " + slot + " · Vacía", "Slot " + slot + " · Empty");
        String ts = new SimpleDateFormat("MM-dd HH:mm", Locale.US).format(new Date(meta.lastModified()));
        return String.format(Locale.US, t("Ranura %d · %s", "Slot %d · %s"), slot, ts);
    }

    private void addSaveSlotRow(LinearLayout parent, final int slot) {
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(0, dp(3), 0, dp(3));

        final TextView info = new TextView(this);
        info.setText(slotSummary(slot));
        info.setTextColor(Color.rgb(220, 232, 246));
        info.setTextSize(12);
        row.addView(info, new LinearLayout.LayoutParams(0, -2, 1));

        Button saveBtn = actionBtn(t("Guardar", "Save"), Color.rgb(34, 118, 186));
        Button loadBtn = actionBtn(t("Cargar", "Load"), Color.rgb(74, 88, 114));

        saveBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                File src = liveSaveDir();
                if (!src.isDirectory() || src.listFiles() == null || src.listFiles().length == 0) {
                    Toast.makeText(GameActivity.this,
                            t("Aún no hay archivos en user/save", "No save data in user/save yet"),
                            Toast.LENGTH_SHORT).show();
                    return;
                }
                File dst = slotDir(slot);
                try {
                    deleteRecursive(dst);
                    copyRecursive(src, dst);
                    try (FileOutputStream fos = new FileOutputStream(new File(dst, ".slot_time"))) {
                        fos.write(String.valueOf(System.currentTimeMillis()).getBytes());
                    }
                    info.setText(slotSummary(slot));
                    Toast.makeText(GameActivity.this,
                            String.format(Locale.US, t("Datos guardados en ranura %d", "Save data backed up to slot %d"), slot),
                            Toast.LENGTH_SHORT).show();
                } catch (Exception e) {
                    Toast.makeText(GameActivity.this,
                            t("Error al copiar guardado: ", "Backup failed: ") + e.getMessage(),
                            Toast.LENGTH_LONG).show();
                }
            }
        });

        loadBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                final File src = slotDir(slot);
                if (!new File(src, ".slot_time").exists()) {
                    Toast.makeText(GameActivity.this,
                            t("Esta ranura está vacía", "This slot is empty"),
                            Toast.LENGTH_SHORT).show();
                    return;
                }
                new AlertDialog.Builder(GameActivity.this)
                        .setTitle(String.format(Locale.US, t("Restaurar ranura %d", "Restore Slot %d"), slot))
                        .setMessage(t("¿Sobrescribir user/save con esta copia de seguridad? Reinicia el juego para cargar los datos restaurados.",
                                "Overwrite user/save with this backup? Restart the game afterwards to load the restored save data."))
                        .setPositiveButton(t("Restaurar", "Restore"), new DialogInterface.OnClickListener() {
                            @Override
                            public void onClick(DialogInterface d, int w) {
                                try {
                                    File dst = liveSaveDir();
                                    deleteRecursive(dst);
                                    copyRecursive(src, dst);
                                    new File(dst, ".slot_time").delete();
                                    Toast.makeText(GameActivity.this,
                                            t("Guardado restaurado · Reinicia para aplicarlo",
                                                    "Save restored · Restart to apply"),
                                            Toast.LENGTH_LONG).show();
                                } catch (Exception e) {
                                    Toast.makeText(GameActivity.this,
                                            t("Error al restaurar: ", "Restore failed: ") + e.getMessage(),
                                            Toast.LENGTH_LONG).show();
                                }
                            }
                        })
                        .setNegativeButton(t("Cancelar", "Cancel"), null)
                        .show();
            }
        });

        LinearLayout.LayoutParams slp = new LinearLayout.LayoutParams(-2, dp(30));
        slp.rightMargin = dp(4);
        row.addView(saveBtn, slp);
        row.addView(loadBtn, new LinearLayout.LayoutParams(-2, dp(30)));
        parent.addView(row);
    }

    private static void deleteRecursive(File f) {
        if (f == null || !f.exists()) return;
        if (f.isDirectory()) {
            File[] children = f.listFiles();
            if (children != null) {
                for (File c : children) deleteRecursive(c);
            }
        }
        f.delete();
    }

    private static void copyRecursive(File src, File dst) throws Exception {
        if (src.isDirectory()) {
            if (!dst.exists() && !dst.mkdirs()) throw new java.io.IOException("mkdir failed: " + dst);
            File[] children = src.listFiles();
            if (children != null) {
                for (File c : children) {
                    if (".slot_time".equals(c.getName())) continue;
                    copyRecursive(c, new File(dst, c.getName()));
                }
            }
            return;
        }
        try (InputStream in = new FileInputStream(src); OutputStream out = new FileOutputStream(dst)) {
            byte[] buf = new byte[32768];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
        }
    }
}
