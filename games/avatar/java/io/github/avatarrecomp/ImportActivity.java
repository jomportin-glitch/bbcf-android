package io.github.avatarrecomp;

import android.app.Activity;
import android.graphics.Color;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.view.View;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;

import java.io.File;
import java.util.ArrayList;
import java.util.List;

/**
 * Prepares Avatar Legends: The Fighting Game once on device: checks the base NSP/XCI (and optional update/DLC NSPs) with
 * prod.keys, extracts RomFS shaders, and translates them into Internal storage/Avatar Legends/spirv
 * (Importer, games/avatar/import).
 */
public class ImportActivity extends Activity {
    static final String EXTRA_URI = "uri", EXTRA_NAME = "name";
    static final String EXTRA_UPDATE_URI = "update_uri", EXTRA_UPDATE_NAME = "update_name";
    static final String EXTRA_DLC_URIS = "dlc_uris", EXTRA_DLC_NAMES = "dlc_names";
    static final String EXTRA_DLC_DIRS = "dlc_dirs", EXTRA_IMPORT_KEY = "import_key";

    TextView status;
    ProgressBar bar;
    Button back;
    final Handler ui = new Handler(Looper.getMainLooper());
    volatile boolean running;

    String t(String es, String en) { return Launcher.isSpanish() ? es : en; }

    int dp(int v) { return Math.round(v * getResources().getDisplayMetrics().density); }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN | WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(Color.rgb(8, 16, 30));
        int pad = dp(32);
        root.setPadding(pad, pad, pad, pad);

        TextView title = new TextView(this);
        title.setText(t("Preparando Avatar Legends: The Fighting Game", "Preparing Avatar Legends: The Fighting Game"));
        title.setTextColor(Color.rgb(56, 182, 255));
        title.setTextSize(26);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        root.addView(title);

        TextView note = new TextView(this);
        note.setText(t("Verificando los archivos del juego. Los shaders se compilan automáticamente al jugar.",
                "Verifying game files. Shaders compile automatically on demand while playing."));
        note.setTextColor(Color.rgb(200, 212, 228));
        note.setTextSize(15);
        note.setPadding(0, dp(8), 0, dp(20));
        root.addView(note);

        bar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        bar.setMax(1000);
        root.addView(bar, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(24)));

        status = new TextView(this);
        status.setTextColor(Color.WHITE);
        status.setTextSize(17);
        status.setPadding(0, dp(12), 0, dp(12));
        root.addView(status);

        back = new Button(this);
        back.setAllCaps(false);
        back.setTextSize(18);
        back.setText(t("Volver", "Back"));
        back.setVisibility(View.GONE);
        back.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                finish();
            }
        });
        root.addView(back);

        setContentView(root);
        start();
    }

    @Override
    public void onBackPressed() {
        if (!running) super.onBackPressed();
    }

    void start() {
        final Uri uri = Uri.parse(getIntent().getStringExtra(EXTRA_URI));
        final String name = getIntent().getStringExtra(EXTRA_NAME);
        final String updateUriStr = getIntent().getStringExtra(EXTRA_UPDATE_URI);
        final String updateName = getIntent().getStringExtra(EXTRA_UPDATE_NAME);
        final ArrayList<String> dlcUris = getIntent().getStringArrayListExtra(EXTRA_DLC_URIS);
        final ArrayList<String> dlcNames = getIntent().getStringArrayListExtra(EXTRA_DLC_NAMES);
        final String[] dlcDirs = getIntent().getStringArrayExtra(EXTRA_DLC_DIRS);
        final String importKey = getIntent().getStringExtra(EXTRA_IMPORT_KEY);
        final File keys = Launcher.keysFile(this, "prod.keys"), titleKeys = Launcher.keysFile(this, "title.keys");
        final File data = Launcher.dataDir(), work = new File(getCacheDir(), "import");
        if (!data.exists()) data.mkdirs();
        running = true;
        status.setText(t("Abriendo el juego…", "Opening the game…"));
        new Thread(new Runnable() {
            @Override
            public void run() {
                int rc;
                String error = "";
                List<ParcelFileDescriptor> opened = new ArrayList<>();
                try {
                    ParcelFileDescriptor pfd = getContentResolver().openFileDescriptor(uri, "r");
                    if (pfd == null) throw new IllegalStateException("cannot open game file");
                    opened.add(pfd);

                    int updateFd = -1;
                    if (updateUriStr != null && !updateUriStr.isEmpty()) {
                        ParcelFileDescriptor upfd = getContentResolver().openFileDescriptor(Uri.parse(updateUriStr), "r");
                        if (upfd == null) throw new IllegalStateException("cannot open update file");
                        opened.add(upfd);
                        updateFd = upfd.getFd();
                    }

                    int dlcCount = dlcUris != null ? dlcUris.size() : 0;
                    int[] dlcFds = new int[dlcCount];
                    String[] dlcNameArr = new String[dlcCount];
                    for (int i = 0; i < dlcCount; i++) {
                        dlcFds[i] = -1;
                        dlcNameArr[i] = (dlcNames != null && i < dlcNames.size()) ? dlcNames.get(i) : ("dlc_" + i + ".nsp");
                        try {
                            ParcelFileDescriptor dpfd = getContentResolver().openFileDescriptor(Uri.parse(dlcUris.get(i)), "r");
                            if (dpfd != null) {
                                opened.add(dpfd);
                                dlcFds[i] = dpfd.getFd();
                            }
                        } catch (Exception ignored) {
                        }
                    }

                    int jobs = Math.max(2, Runtime.getRuntime().availableProcessors());
                    rc = Importer.run(pfd.getFd(), name, updateFd, updateName != null ? updateName : "",
                            dlcFds, dlcNameArr, dlcDirs != null ? dlcDirs : new String[0],
                            importKey != null ? importKey : name,
                            keys.getPath(), titleKeys.exists() ? titleKeys.getPath() : "",
                            data.getPath(), work.getPath(), jobs);
                    if (rc != 0) error = Importer.error();
                } catch (Exception e) {
                    rc = 1;
                    error = String.valueOf(e.getMessage());
                } finally {
                    for (ParcelFileDescriptor f : opened) {
                        try {
                            f.close();
                        } catch (Exception ignored) {
                        }
                    }
                }
                final int result = rc;
                final String message = error;
                ui.post(new Runnable() {
                    @Override
                    public void run() {
                        running = false;
                        back.setVisibility(View.VISIBLE);
                        if (result == 0) {
                            bar.setProgress(1000);
                            status.setText(t("Listo. Ya puedes jugar.", "Done. You can play now."));
                            setResult(RESULT_OK);
                        } else {
                            status.setText(t("No se pudo preparar el juego: ", "The game could not be prepared: ") + message);
                        }
                    }
                });
            }
        }).start();

        ui.postDelayed(new Runnable() {
            @Override
            public void run() {
                if (!running) return;
                int[] p = Importer.progress();
                int phase = p[0], done = p[1], total = Math.max(1, p[2]);
                double share = (double) Math.min(done, total) / total;
                int value = phase <= 1 ? 20 : phase == 2 ? 50 + (int) (200 * share) : phase == 3 ? 250 + (int) (730 * share) : 990;
                bar.setProgress(value);
                if (phase == 2)
                    status.setText(String.format(t("Extrayendo los shaders del juego (%d de %d)…",
                            "Extracting the game's shaders (%d of %d)…"), done, total));
                else if (phase == 3)
                    status.setText(String.format(t("Traduciendo los shaders a Vulkan (%d de %d)…",
                            "Translating shaders to Vulkan (%d of %d)…"), done, total));
                else if (phase == 4)
                    status.setText(t("Terminando…", "Finishing…"));
                ui.postDelayed(this, 500);
            }
        }, 500);
    }
}
