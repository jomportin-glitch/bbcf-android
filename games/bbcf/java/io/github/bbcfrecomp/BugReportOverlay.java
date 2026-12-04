package io.github.bbcfrecomp;

import android.app.AlertDialog;
import android.content.ClipData;
import android.content.Context;
import android.content.DialogInterface;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.DashPathEffect;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import org.json.JSONObject;

import java.io.BufferedOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.LinkedHashSet;
import java.util.Locale;
import java.util.Set;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

/**
 * Bug Report mode overlay switched to from InstantReplayOverlay via the "🐞 Bug" button.
 * Keeps Instant Replay Studio's frame position, camera, and A-B loop intact — tapping "🎬 Replay"
 * switches right back without losing state.
 *
 * Features:
 *  - Drag or tap over the frozen frame to highlight the exact buggy area (mapped to game-framebuffer pixels)
 *  - Synced to Instant Replay's current frame (auto-imports A-B loop as Before/After if set!)
 *  - Fine -1/+1 nudge, Before / Bug ★ / After frame markers, 1-frame Deep Live Capture (targets + trace)
 *  - One-tap export of Download/bbcf-bugreport-<timestamp>.zip (REPORT.md, raw + annotated PNG,
 *    NVN per-draw telemetry JSON, Before-vs-Bug shader diff, config.txt, log tail) + Share sheet.
 */
public final class BugReportOverlay extends FrameLayout {
    private static final String TAG = "bbcf-bugreport";

    private static final String[] BUG_TAGS = {
        "Missing/Invisible",
        "Flicker/Flash",
        "Wrong Color/Dark",
        "Stretched/Clipped",
        "Shader/Artifact",
        "UI/Text",
        "Stutter/Frameskip",
        "Audio/Video"
    };

    private final GameActivity host;
    private final Runnable onSwitchToReplay;
    private final Runnable onExitAll;
    private final boolean es = Locale.getDefault().getLanguage().equals("es");
    private final Handler ui = new Handler(Looper.getMainLooper());

    private final RoiCanvasView roiCanvas;
    private final TextView infoLabel;
    private final Button beforeMarkBtn;
    private final Button bugMarkBtn;
    private final Button afterMarkBtn;
    private final Button deepBtn;

    private final int[] stInts = new int[12];
    private final float[] stFloats = new float[3];

    private int currentOffset = 0;
    private int markedBugOffset = -1;
    private int markedBeforeOffset = -1;
    private int markedAfterOffset = -1;

    // Present transform from native: [boxX, boxY, boxW, boxH, srcW, srcH, cropX, cropY, cropW, cropH]
    private float[] transform = {0f, 0f, 1f, 1f, 1280f, 720f, 0f, 0f, 1280f, 720f};
    private boolean hasRoi = false;
    private float roiU0, roiV0, roiU1, roiV1;
    private boolean destroyed = false;

    private final Runnable pollTask = new Runnable() {
        @Override
        public void run() {
            if (destroyed) return;
            syncCurrentOffset();
            refreshFrameInfo();
            ui.postDelayed(this, 320);
        }
    };

    public BugReportOverlay(GameActivity host, Runnable onSwitchToReplay, Runnable onExitAll) {
        super(host);
        this.host = host;
        this.onSwitchToReplay = onSwitchToReplay;
        this.onExitAll = onExitAll;

        refreshTransform();
        syncCurrentOffset();
        // If user already set an A-B loop in Instant Replay Studio, auto-seed Before=A and After=B!
        int clipCount = stInts[5];
        int loopA = stInts[6];
        int loopB = stInts[7];
        if (clipCount > 0 && loopA >= 0 && loopA < clipCount) {
            markedBeforeOffset = Math.max(0, clipCount - 1 - loopA);
        }
        if (clipCount > 0 && loopB >= 0 && loopB < clipCount) {
            markedAfterOffset = Math.max(0, clipCount - 1 - loopB);
        }
        markedBugOffset = currentOffset;

        // 1. Fullscreen interactive ROI drawing canvas
        roiCanvas = new RoiCanvasView(host);
        addView(roiCanvas, new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.MATCH_PARENT));

        // 2. Top compact floating bar with "🎬 Replay" switch button on the left
        LinearLayout topBar = new LinearLayout(host);
        topBar.setOrientation(LinearLayout.HORIZONTAL);
        topBar.setGravity(Gravity.CENTER_VERTICAL);
        topBar.setPadding(dp(8), dp(4), dp(8), dp(4));
        topBar.setBackground(pillBg(Color.argb(200, 14, 14, 24), Color.argb(145, 242, 78, 94), dp(1), dp(14)));
        topBar.setClickable(true);

        Button backToReplayBtn = smallBtn(t("🎬 Replay", "🎬 Replay"), Color.rgb(24, 134, 196));
        backToReplayBtn.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                if (BugReportOverlay.this.onSwitchToReplay != null) BugReportOverlay.this.onSwitchToReplay.run();
            }
        });
        LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(LayoutParams.WRAP_CONTENT, dp(28));
        rlp.rightMargin = dp(8);
        topBar.addView(backToReplayBtn, rlp);

        infoLabel = new TextView(host);
        infoLabel.setTextColor(Color.rgb(244, 232, 236));
        infoLabel.setTextSize(11);
        infoLabel.setTypeface(Typeface.DEFAULT_BOLD);
        infoLabel.setSingleLine(true);
        topBar.addView(infoLabel, new LinearLayout.LayoutParams(0, LayoutParams.WRAP_CONTENT, 1));

        deepBtn = smallBtn("🔬 Deep 1f", Color.rgb(112, 64, 168));
        deepBtn.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                GameActivity.nativeArmDeepCapture();
                toast(t("Capturando 1 cuadro profundo (targets + traza completa)...",
                        "Capturing 1 deep live frame (render targets + full trace)..."));
                ui.postDelayed(new Runnable() {
                    @Override
                    public void run() {
                        if (!destroyed) refreshFrameInfo();
                    }
                }, 280);
            }
        });

        Button closeBtn = smallBtn("✕", Color.rgb(74, 80, 96));
        closeBtn.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                cleanup();
                if (BugReportOverlay.this.onExitAll != null) BugReportOverlay.this.onExitAll.run();
            }
        });

        for (Button b : new Button[] {deepBtn, closeBtn}) {
            LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(LayoutParams.WRAP_CONTENT, dp(28));
            blp.leftMargin = dp(5);
            topBar.addView(b, blp);
        }

        LayoutParams topLp = new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT, Gravity.TOP);
        topLp.leftMargin = dp(10);
        topLp.rightMargin = dp(10);
        topLp.topMargin = dp(8);
        addView(topBar, topLp);

        // 3. Bottom compact Bug Report action dock
        LinearLayout bottomDock = new LinearLayout(host);
        bottomDock.setOrientation(LinearLayout.HORIZONTAL);
        bottomDock.setGravity(Gravity.CENTER_VERTICAL);
        bottomDock.setPadding(dp(8), dp(5), dp(8), dp(5));
        bottomDock.setBackground(pillBg(Color.argb(202, 14, 14, 24), Color.argb(135, 242, 78, 94), dp(1), dp(14)));
        bottomDock.setClickable(true);

        HorizontalScrollView hscroll = new HorizontalScrollView(host);
        hscroll.setHorizontalScrollBarEnabled(false);
        LinearLayout btnRow = new LinearLayout(host);
        btnRow.setOrientation(LinearLayout.HORIZONTAL);
        btnRow.setGravity(Gravity.CENTER_VERTICAL);

        Button prevBtn = smallBtn("◀-1", Color.rgb(142, 86, 32));
        Button nextBtn = smallBtn("+1▶", Color.rgb(32, 114, 186));
        beforeMarkBtn = smallBtn(t("Antes", "Before"), Color.rgb(46, 98, 148));
        bugMarkBtn = smallBtn("Bug ★", Color.rgb(186, 56, 62));
        afterMarkBtn = smallBtn(t("Después", "After"), Color.rgb(46, 118, 96));
        Button clearBoxBtn = smallBtn(t("Limpiar caja", "Clear Box"), Color.rgb(66, 76, 94));
        Button exportBtn = smallBtn(t("📦 Exportar .zip", "📦 Export .zip"), Color.rgb(214, 48, 66));

        prevBtn.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                GameActivity.nativeReplayStep(-1);
                syncCurrentOffset();
                refreshFrameInfo();
            }
        });
        nextBtn.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                GameActivity.nativeReplayStep(1);
                syncCurrentOffset();
                refreshFrameInfo();
            }
        });
        beforeMarkBtn.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                syncCurrentOffset();
                markedBeforeOffset = (markedBeforeOffset == currentOffset) ? -1 : currentOffset;
                updateMarkButtons();
            }
        });
        bugMarkBtn.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                syncCurrentOffset();
                markedBugOffset = currentOffset;
                updateMarkButtons();
            }
        });
        afterMarkBtn.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                syncCurrentOffset();
                markedAfterOffset = (markedAfterOffset == currentOffset) ? -1 : currentOffset;
                updateMarkButtons();
            }
        });
        clearBoxBtn.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                hasRoi = false;
                roiCanvas.invalidate();
            }
        });
        exportBtn.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                syncCurrentOffset();
                showReportDialog();
            }
        });

        for (Button b : new Button[] {prevBtn, nextBtn, beforeMarkBtn, bugMarkBtn, afterMarkBtn, clearBoxBtn, exportBtn}) {
            LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(LayoutParams.WRAP_CONTENT, dp(30));
            blp.rightMargin = dp(5);
            btnRow.addView(b, blp);
        }
        hscroll.addView(btnRow);
        bottomDock.addView(hscroll, new LinearLayout.LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT));

        LayoutParams botLp = new LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT,
                Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
        botLp.leftMargin = dp(10);
        botLp.rightMargin = dp(10);
        botLp.bottomMargin = dp(10);
        addView(bottomDock, botLp);

        updateMarkButtons();
        refreshFrameInfo();
        ui.postDelayed(pollTask, 350);
    }

    public void cleanup() {
        destroyed = true;
        ui.removeCallbacks(pollTask);
    }

    private void refreshTransform() {
        try {
            float[] tr = GameActivity.nativeGetPresentTransform();
            if (tr != null && tr.length >= 10) transform = tr;
        } catch (Throwable ignored) {
        }
    }

    private void syncCurrentOffset() {
        try {
            GameActivity.nativeGetReplayStatus(stInts, stFloats);
            currentOffset = Math.max(0, GameActivity.nativeGetInstantReplayOffset());
        } catch (Throwable ignored) {
        }
    }

    private void updateMarkButtons() {
        beforeMarkBtn.setText(markedBeforeOffset >= 0
                ? String.format(Locale.US, t("Antes -%d", "Before -%d"), markedBeforeOffset)
                : t("Antes", "Before"));
        bugMarkBtn.setText(markedBugOffset >= 0
                ? String.format(Locale.US, "Bug -%d ★", markedBugOffset)
                : "Bug ★");
        afterMarkBtn.setText(markedAfterOffset >= 0
                ? String.format(Locale.US, t("Desp -%d", "After -%d"), markedAfterOffset)
                : t("Después", "After"));
    }

    private void refreshFrameInfo() {
        try {
            String raw = GameActivity.nativeGetReplayFrameInfo(currentOffset);
            if (raw == null || raw.isEmpty()) return;
            JSONObject obj = new JSONObject(raw);
            long frame = obj.optLong("frame", 0);
            int w = obj.optInt("w", 0);
            int h = obj.optInt("h", 0);
            int draws = obj.optInt("draws", 0);
            int anom = obj.optInt("anomalies", 0);
            double memMb = obj.optDouble("memMb", 0.0);
            boolean deepReady = obj.optBoolean("deepReady", false);

            String anomStr = anom > 0 ? String.format(Locale.US, " · ⚠%d", anom) : "";
            infoLabel.setText(String.format(Locale.US, "🐞 F#%d (-%d) · %dx%d · %d draws%s · %.1fMB",
                    frame, currentOffset, w, h, draws, anomStr, memMb));
            infoLabel.setTextColor(anom > 0 ? Color.rgb(255, 198, 96) : Color.rgb(244, 232, 236));

            if (deepReady) {
                deepBtn.setText("✓ Deep");
                deepBtn.setBackground(pillBg(Color.rgb(28, 148, 92), Color.WHITE, dp(1), dp(7)));
            } else {
                deepBtn.setText("🔬 Deep 1f");
                deepBtn.setBackground(pillBg(Color.rgb(112, 64, 168), Color.argb(65, 255, 255, 255), dp(1), dp(7)));
            }
        } catch (Throwable t) {
            Log.w(TAG, "refreshFrameInfo: " + t);
        }
    }

    // ---- Bug Report Composer & ZIP Export ----------------------------------------------------------------------

    private void showReportDialog() {
        final int bugOff = (markedBugOffset >= 0) ? markedBugOffset : currentOffset;
        final int beforeOff = markedBeforeOffset;
        final int afterOff = markedAfterOffset;

        ScrollView scroll = new ScrollView(host);
        LinearLayout root = new LinearLayout(host);
        root.setOrientation(LinearLayout.VERTICAL);
        int pad = dp(14);
        root.setPadding(pad, dp(10), pad, dp(8));

        TextView summary = new TextView(host);
        StringBuilder sb = new StringBuilder();
        sb.append(String.format(Locale.US, t("• Cuadro del bug: -%d", "• Bug frame: -%d"), bugOff));
        if (beforeOff >= 0) sb.append(String.format(Locale.US, t("  |  Antes: -%d", "  |  Before: -%d"), beforeOff));
        if (afterOff >= 0) sb.append(String.format(Locale.US, t("  |  Después: -%d", "  |  After: -%d"), afterOff));
        if (hasRoi) {
            int gw = Math.max(1, Math.round(transform[8] > 0 ? transform[8] : transform[4]));
            int gh = Math.max(1, Math.round(transform[9] > 0 ? transform[9] : transform[5]));
            int px0 = Math.round(roiU0 * gw), py0 = Math.round(roiV0 * gh);
            int pw = Math.max(1, Math.round((roiU1 - roiU0) * gw));
            int ph = Math.max(1, Math.round((roiV1 - roiV0) * gh));
            sb.append(String.format(Locale.US, t("\n• Área marcada: (%d,%d) %dx%d px", "\n• Marked area: (%d,%d) %dx%d px"),
                    px0, py0, pw, ph));
        } else {
            sb.append(t("\n• Área marcada: pantalla completa (arrastra sobre el cuadro para señalar una zona)",
                    "\n• Marked area: full screen (drag on the frame to box a specific spot)"));
        }
        if (GameActivity.nativeHasDeepCapture()) {
            sb.append(t("\n• Captura profunda: ✓ incluida (render targets + traza completa)",
                    "\n• Deep live capture: ✓ included (render targets + full trace)"));
        }
        summary.setText(sb.toString());
        summary.setTextSize(12);
        root.addView(summary);

        TextView tagTitle = new TextView(host);
        tagTitle.setText(t("\nTipo de bug (toca uno o varios):", "\nBug type (tap one or more):"));
        tagTitle.setTypeface(Typeface.DEFAULT_BOLD);
        tagTitle.setTextSize(12);
        root.addView(tagTitle);

        final Set<String> chosenTags = new LinkedHashSet<>();
        LinearLayout tagGrid = new LinearLayout(host);
        tagGrid.setOrientation(LinearLayout.VERTICAL);
        for (int i = 0; i < BUG_TAGS.length; i += 2) {
            LinearLayout row = new LinearLayout(host);
            row.setOrientation(LinearLayout.HORIZONTAL);
            for (int j = i; j < Math.min(i + 2, BUG_TAGS.length); j++) {
                final String tag = BUG_TAGS[j];
                final Button chip = new Button(host);
                chip.setText(tag);
                chip.setAllCaps(false);
                chip.setTextSize(11);
                chip.setTextColor(Color.WHITE);
                chip.setBackground(pillBg(Color.rgb(46, 58, 78), Color.argb(60, 255, 255, 255), dp(1), dp(7)));
                chip.setOnClickListener(new OnClickListener() {
                    @Override
                    public void onClick(View v) {
                        if (chosenTags.contains(tag)) {
                            chosenTags.remove(tag);
                            chip.setBackground(pillBg(Color.rgb(46, 58, 78), Color.argb(60, 255, 255, 255), dp(1), dp(7)));
                        } else {
                            chosenTags.add(tag);
                            chip.setBackground(pillBg(Color.rgb(204, 62, 74), Color.WHITE, dp(1), dp(7)));
                        }
                    }
                });
                LinearLayout.LayoutParams clp = new LinearLayout.LayoutParams(0, dp(34), 1);
                clp.rightMargin = dp(4);
                clp.topMargin = dp(4);
                row.addView(chip, clp);
            }
            tagGrid.addView(row);
        }
        root.addView(tagGrid);

        final CheckBox burstBox = new CheckBox(host);
        burstBox.setText(t("Incluir ráfaga de ~9 cuadros alrededor del bug (ideal para parpadeos)",
                "Include ~9-frame burst around bug frame (best for flickers/animation bugs)"));
        burstBox.setTextSize(12);
        LinearLayout.LayoutParams bblp = new LinearLayout.LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT);
        bblp.topMargin = dp(6);
        root.addView(burstBox, bblp);

        TextView noteTitle = new TextView(host);
        noteTitle.setText(t("Descripción breve (opcional):", "Short description (optional):"));
        noteTitle.setTypeface(Typeface.DEFAULT_BOLD);
        noteTitle.setTextSize(12);
        noteTitle.setPadding(0, dp(6), 0, dp(2));
        root.addView(noteTitle);

        final EditText notesInput = new EditText(host);
        notesInput.setHint(t("Ej: El efecto de fuego se vuelve negro durante el ataque...",
                "e.g. Fire aura turns into a black square during Volcanic Viper..."));
        notesInput.setMinLines(2);
        notesInput.setMaxLines(4);
        notesInput.setTextSize(13);
        root.addView(notesInput);

        scroll.addView(root);

        new AlertDialog.Builder(host)
                .setTitle(t("Crear reporte de bug visual", "Create Visual Bug Report"))
                .setView(scroll)
                .setPositiveButton(t("Exportar y compartir .zip", "Export & Share .zip"),
                        new DialogInterface.OnClickListener() {
                            @Override
                            public void onClick(DialogInterface dialog, int which) {
                                StringBuilder ts = new StringBuilder();
                                for (String s : chosenTags) {
                                    if (ts.length() > 0) ts.append(", ");
                                    ts.append(s);
                                }
                                exportReportAsync(bugOff, beforeOff, afterOff, burstBox.isChecked(),
                                        ts.toString(), notesInput.getText().toString().trim());
                            }
                        })
                .setNegativeButton(t("Cancelar", "Cancel"), null)
                .show();
    }

    private void exportReportAsync(final int bugOff, final int beforeOff, final int afterOff,
                                   final boolean includeBurst, final String tags, final String notes) {
        toast(t("Generando paquete de reporte .zip...", "Building bug report .zip..."));
        final boolean snapHasRoi = hasRoi;
        final float u0 = roiU0, v0 = roiV0, u1 = roiU1, v1 = roiV1;
        final String devInfo = Build.MANUFACTURER + " " + Build.MODEL
                + " · Android " + Build.VERSION.RELEASE + " (API " + Build.VERSION.SDK_INT + ")";

        new Thread(new Runnable() {
            @Override
            public void run() {
                String stamp = new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(new Date());
                File stage = new File(host.getCacheDir(), "bugreport_" + stamp);
                deleteRecursive(stage);
                stage.mkdirs();
                try {
                    String err = GameActivity.nativeExportBugReport(
                            stage.getAbsolutePath(),
                            bugOff, beforeOff, afterOff,
                            includeBurst,
                            snapHasRoi, u0, v0, u1, v1,
                            tags, notes, devInfo);
                    if (err != null && !err.isEmpty()) {
                        postToast(t("Error exportando: ", "Export failed: ") + err, true);
                        return;
                    }

                    File rawBug = new File(stage, "frames/frame_bug_raw.jpg");
                    if (rawBug.exists()) {
                        writeAnnotatedBugImage(rawBug, new File(stage, "frames/frame_bug_annotated.png"),
                                snapHasRoi, u0, v0, u1, v1, tags, notes);
                    }

                    File dl = Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOWNLOADS);
                    if (!dl.exists()) dl.mkdirs();
                    final File zipOut = new File(dl, "bbcf-bugreport-" + stamp + ".zip");
                    zipDirectory(stage, zipOut);

                    ui.post(new Runnable() {
                        @Override
                        public void run() {
                            if (destroyed) return;
                            long kb = Math.max(1, zipOut.length() / 1024);
                            toast(String.format(Locale.US,
                                    t("Reporte guardado: Download/%s (%d KB)", "Report saved: Download/%s (%d KB)"),
                                    zipOut.getName(), kb));
                            shareZipFile(zipOut);
                        }
                    });
                } catch (final Throwable t) {
                    Log.e(TAG, "Bug report export failed", t);
                    postToast(t("Error al crear .zip: ", "ZIP creation failed: ") + t.getMessage(), true);
                } finally {
                    deleteRecursive(stage);
                }
            }
        }, "bbcf-bugreport").start();
    }

    private void writeAnnotatedBugImage(File rawJpg, File outPng, boolean drawBox,
                                        float u0, float v0, float u1, float v1,
                                        String tags, String notes) {
        Bitmap src = BitmapFactory.decodeFile(rawJpg.getAbsolutePath());
        if (src == null) return;
        Bitmap bmp = src.copy(Bitmap.Config.ARGB_8888, true);
        src.recycle();
        if (bmp == null) return;

        Canvas c = new Canvas(bmp);
        int w = bmp.getWidth();
        int h = bmp.getHeight();
        float stroke = Math.max(3f, Math.min(w, h) * 0.005f);

        if (drawBox) {
            float x0 = u0 * w, y0 = v0 * h, x1 = u1 * w, y1 = v1 * h;
            Paint fill = new Paint();
            fill.setColor(Color.argb(42, 255, 48, 64));
            fill.setStyle(Paint.Style.FILL);
            c.drawRect(x0, y0, x1, y1, fill);

            Paint border = new Paint(Paint.ANTI_ALIAS_FLAG);
            border.setColor(Color.rgb(255, 58, 72));
            border.setStyle(Paint.Style.STROKE);
            border.setStrokeWidth(stroke);
            c.drawRect(x0, y0, x1, y1, border);

            Paint corner = new Paint(Paint.ANTI_ALIAS_FLAG);
            corner.setColor(Color.rgb(255, 224, 92));
            corner.setStyle(Paint.Style.STROKE);
            corner.setStrokeWidth(stroke * 1.4f);
            float cl = Math.min(26f, Math.min(x1 - x0, y1 - y0) * 0.35f);
            c.drawLine(x0, y0, x0 + cl, y0, corner);
            c.drawLine(x0, y0, x0, y0 + cl, corner);
            c.drawLine(x1, y0, x1 - cl, y0, corner);
            c.drawLine(x1, y0, x1, y0 + cl, corner);
            c.drawLine(x0, y1, x0 + cl, y1, corner);
            c.drawLine(x0, y1, x0, y1 - cl, corner);
            c.drawLine(x1, y1, x1 - cl, y1, corner);
            c.drawLine(x1, y1, x1, y1 - cl, corner);

            Paint lblBg = new Paint();
            lblBg.setColor(Color.argb(215, 200, 32, 48));
            Paint lblTxt = new Paint(Paint.ANTI_ALIAS_FLAG);
            lblTxt.setColor(Color.WHITE);
            lblTxt.setTextSize(Math.max(16f, h * 0.028f));
            lblTxt.setTypeface(Typeface.DEFAULT_BOLD);
            String label = String.format(Locale.US, "BUG ROI (%d,%d %dx%d)",
                    Math.round(x0), Math.round(y0), Math.round(x1 - x0), Math.round(y1 - y0));
            float tw = lblTxt.measureText(label);
            float th = lblTxt.getTextSize() + 10f;
            float ly = (y0 > th + 6f) ? (y0 - th - 4f) : (y0 + 4f);
            float lx = Math.max(4f, Math.min(w - tw - 16f, x0));
            c.drawRect(lx, ly, lx + tw + 12f, ly + th, lblBg);
            c.drawText(label, lx + 6f, ly + th - 6f, lblTxt);
        }

        if ((tags != null && !tags.isEmpty()) || (notes != null && !notes.isEmpty())) {
            String banner = (tags != null && !tags.isEmpty() ? "[" + tags + "] " : "")
                    + (notes != null ? notes : "");
            if (banner.length() > 110) banner = banner.substring(0, 107) + "...";
            Paint bg = new Paint();
            bg.setColor(Color.argb(190, 8, 12, 22));
            Paint txt = new Paint(Paint.ANTI_ALIAS_FLAG);
            txt.setColor(Color.WHITE);
            txt.setTextSize(Math.max(15f, h * 0.026f));
            float bh = txt.getTextSize() + 14f;
            c.drawRect(0, h - bh, w, h, bg);
            c.drawText(banner, 10f, h - 8f, txt);
        }

        try (FileOutputStream fos = new FileOutputStream(outPng)) {
            bmp.compress(Bitmap.CompressFormat.PNG, 100, fos);
        } catch (Exception e) {
            Log.w(TAG, "Failed writing annotated PNG: " + e);
        } finally {
            bmp.recycle();
        }
    }

    private void shareZipFile(File zipFile) {
        try {
            Uri uri = Uri.parse("content://" + host.getPackageName() + ".logprovider" + zipFile.getAbsolutePath());
            Intent share = new Intent(Intent.ACTION_SEND);
            share.setType("application/zip");
            share.putExtra(Intent.EXTRA_STREAM, uri);
            share.putExtra(Intent.EXTRA_SUBJECT, "BBCF Visual Bug Report (" + zipFile.getName() + ")");
            share.setClipData(ClipData.newRawUri("BugReport", uri));
            share.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            host.startActivity(Intent.createChooser(share, t("Compartir reporte de bug (.zip)", "Share Bug Report (.zip)")));
        } catch (Throwable t) {
            Log.w(TAG, "Share sheet failed: " + t);
        }
    }

    private static void zipDirectory(File rootDir, File zipOut) throws Exception {
        try (ZipOutputStream zos = new ZipOutputStream(new BufferedOutputStream(new FileOutputStream(zipOut)))) {
            zipWalk(rootDir, rootDir, zos);
        }
    }

    private static void zipWalk(File root, File cur, ZipOutputStream zos) throws Exception {
        File[] files = cur.listFiles();
        if (files == null) return;
        byte[] buf = new byte[16384];
        for (File f : files) {
            if (f.isDirectory()) {
                zipWalk(root, f, zos);
            } else {
                String rel = root.toURI().relativize(f.toURI()).getPath();
                zos.putNextEntry(new ZipEntry(rel));
                try (FileInputStream fis = new FileInputStream(f)) {
                    int n;
                    while ((n = fis.read(buf)) > 0) zos.write(buf, 0, n);
                }
                zos.closeEntry();
            }
        }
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

    // ---- Interactive ROI Drawing Surface -----------------------------------------------------------------------

    private final class RoiCanvasView extends View {
        private final Paint fillPaint = new Paint();
        private final Paint strokePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint cornerPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint labelBgPaint = new Paint();
        private final Paint labelTextPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint hintPaint = new Paint(Paint.ANTI_ALIAS_FLAG);

        private float downX, downY;
        private boolean dragging;

        RoiCanvasView(Context ctx) {
            super(ctx);
            fillPaint.setColor(Color.argb(46, 255, 52, 68));
            fillPaint.setStyle(Paint.Style.FILL);

            strokePaint.setColor(Color.rgb(255, 64, 78));
            strokePaint.setStyle(Paint.Style.STROKE);
            strokePaint.setStrokeWidth(dp(2));
            strokePaint.setPathEffect(new DashPathEffect(new float[] {dp(8), dp(4)}, 0));

            cornerPaint.setColor(Color.rgb(255, 224, 96));
            cornerPaint.setStyle(Paint.Style.STROKE);
            cornerPaint.setStrokeWidth(dp(3));

            labelBgPaint.setColor(Color.argb(215, 198, 34, 48));
            labelTextPaint.setColor(Color.WHITE);
            labelTextPaint.setTextSize(dp(11));
            labelTextPaint.setTypeface(Typeface.DEFAULT_BOLD);

            hintPaint.setColor(Color.argb(200, 255, 255, 255));
            hintPaint.setTextSize(dp(12));
            hintPaint.setTextAlign(Paint.Align.CENTER);
        }

        private float clamp01(float v) { return Math.max(0f, Math.min(1f, v)); }

        private float screenXToGameU(float sx) {
            float vw = Math.max(1f, getWidth());
            float nu = sx / vw;
            float bx = transform[0], bw = Math.max(0.001f, transform[2]);
            return clamp01((nu - bx) / bw);
        }

        private float screenYToGameV(float sy) {
            float vh = Math.max(1f, getHeight());
            float nv = sy / vh;
            float by = transform[1], bh = Math.max(0.001f, transform[3]);
            return clamp01((nv - by) / bh);
        }

        private float gameUToScreenX(float u) { return (transform[0] + u * transform[2]) * getWidth(); }
        private float gameVToScreenY(float v) { return (transform[1] + v * transform[3]) * getHeight(); }

        @Override
        public boolean onTouchEvent(MotionEvent e) {
            switch (e.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    refreshTransform();
                    downX = e.getX();
                    downY = e.getY();
                    dragging = true;
                    return true;
                case MotionEvent.ACTION_MOVE:
                    if (!dragging) return false;
                    updateRoiFromScreen(downX, downY, e.getX(), e.getY());
                    invalidate();
                    return true;
                case MotionEvent.ACTION_UP:
                case MotionEvent.ACTION_CANCEL:
                    if (!dragging) return false;
                    dragging = false;
                    float dx = Math.abs(e.getX() - downX);
                    float dy = Math.abs(e.getY() - downY);
                    if (dx < dp(12) && dy < dp(12)) {
                        float r = dp(34);
                        updateRoiFromScreen(downX - r, downY - r, downX + r, downY + r);
                    } else {
                        updateRoiFromScreen(downX, downY, e.getX(), e.getY());
                    }
                    invalidate();
                    return true;
                default:
                    return false;
            }
        }

        private void updateRoiFromScreen(float x0, float y0, float x1, float y1) {
            float uA = screenXToGameU(x0), uB = screenXToGameU(x1);
            float vA = screenYToGameV(y0), vB = screenYToGameV(y1);
            roiU0 = Math.min(uA, uB);
            roiU1 = Math.max(uA, uB);
            roiV0 = Math.min(vA, vB);
            roiV1 = Math.max(vA, vB);
            hasRoi = (roiU1 - roiU0) > 0.005f && (roiV1 - roiV0) > 0.005f;
        }

        @Override
        protected void onDraw(Canvas canvas) {
            super.onDraw(canvas);
            if (!hasRoi) {
                canvas.drawText(
                        t("Modo Reporte de Bug · Arrastra o toca sobre el fallo visual para marcarlo",
                                "Bug Report Mode · Drag or tap directly on the visual bug to highlight it"),
                        getWidth() * 0.5f, dp(58), hintPaint);
                return;
            }
            float x0 = gameUToScreenX(roiU0), y0 = gameVToScreenY(roiV0);
            float x1 = gameUToScreenX(roiU1), y1 = gameVToScreenY(roiV1);
            RectF r = new RectF(x0, y0, x1, y1);
            canvas.drawRect(r, fillPaint);
            canvas.drawRect(r, strokePaint);

            float cl = Math.min(dp(18), Math.min(r.width(), r.height()) * 0.35f);
            canvas.drawLine(x0, y0, x0 + cl, y0, cornerPaint);
            canvas.drawLine(x0, y0, x0, y0 + cl, cornerPaint);
            canvas.drawLine(x1, y0, x1 - cl, y0, cornerPaint);
            canvas.drawLine(x1, y0, x1, y0 + cl, cornerPaint);
            canvas.drawLine(x0, y1, x0 + cl, y1, cornerPaint);
            canvas.drawLine(x0, y1, x0, y1 - cl, cornerPaint);
            canvas.drawLine(x1, y1, x1 - cl, y1, cornerPaint);
            canvas.drawLine(x1, y1, x1, y1 - cl, cornerPaint);

            int gw = Math.max(1, Math.round(transform[8] > 0 ? transform[8] : transform[4]));
            int gh = Math.max(1, Math.round(transform[9] > 0 ? transform[9] : transform[5]));
            int px0 = Math.round(roiU0 * gw), py0 = Math.round(roiV0 * gh);
            int pw = Math.max(1, Math.round((roiU1 - roiU0) * gw));
            int ph = Math.max(1, Math.round((roiV1 - roiV0) * gh));
            String lbl = String.format(Locale.US, "BUG ROI (%d,%d) %dx%d px", px0, py0, pw, ph);
            float tw = labelTextPaint.measureText(lbl);
            float th = dp(18);
            float ly = (y0 > dp(62)) ? (y0 - th - dp(3)) : (y1 + dp(3));
            float lx = Math.max(dp(6), Math.min(getWidth() - tw - dp(16), x0));
            canvas.drawRoundRect(new RectF(lx, ly, lx + tw + dp(10), ly + th), dp(4), dp(4), labelBgPaint);
            canvas.drawText(lbl, lx + dp(5), ly + th - dp(5), labelTextPaint);
        }
    }

    private String t(String spanish, String english) { return es ? spanish : english; }
    private int dp(int v) { return Math.round(v * getResources().getDisplayMetrics().density); }
    private void toast(String msg) { Toast.makeText(host, msg, Toast.LENGTH_SHORT).show(); }

    private void postToast(final String msg, final boolean longDur) {
        ui.post(new Runnable() {
            @Override
            public void run() {
                if (!destroyed) Toast.makeText(host, msg, longDur ? Toast.LENGTH_LONG : Toast.LENGTH_SHORT).show();
            }
        });
    }

    private static GradientDrawable pillBg(int fillColor, int strokeColor, int strokePx, float radiusPx) {
        GradientDrawable gd = new GradientDrawable();
        gd.setColor(fillColor);
        gd.setCornerRadius(radiusPx);
        if (strokePx > 0) gd.setStroke(strokePx, strokeColor);
        return gd;
    }

    private Button smallBtn(String text, int bg) {
        Button b = new Button(host);
        b.setText(text);
        b.setAllCaps(false);
        b.setTextColor(Color.WHITE);
        b.setTextSize(11);
        b.setTypeface(Typeface.DEFAULT_BOLD);
        b.setBackground(pillBg(bg, Color.argb(65, 255, 255, 255), dp(1), dp(7)));
        b.setPadding(dp(8), 0, dp(8), 0);
        b.setMinWidth(0);
        b.setMinimumWidth(0);
        b.setMinHeight(0);
        b.setMinimumHeight(0);
        return b;
    }
}
