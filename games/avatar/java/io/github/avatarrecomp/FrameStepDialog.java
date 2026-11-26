package io.github.avatarrecomp;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.DialogInterface;
import android.text.InputFilter;
import android.text.InputType;
import android.view.View;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.util.Locale;
import java.util.Map;

/**
 * Shared picker for how many frames F- / F+ steps per button press (NX_FRAME_STEP, 1..120).
 * Offers quick presets (1, 2, 3, 4, 5, 10, 15, 23, 30, 60) plus a custom numeric input field.
 */
public final class FrameStepDialog {
    public interface Listener {
        void onStepSelected(int frames);
    }

    private static final int[] PRESETS = {1, 2, 3, 4, 5, 10, 15, 23, 30, 60};

    private FrameStepDialog() {}

    public static int readStep(Map<String, String> config) {
        if (config == null) return 1;
        try {
            String raw = config.get("NX_FRAME_STEP");
            if (raw != null && !raw.isEmpty()) {
                return Math.max(1, Math.min(120, Integer.parseInt(raw.trim())));
            }
        } catch (Exception ignored) {
        }
        return 1;
    }

    public static void writeStep(int frames) {
        int clamped = Math.max(1, Math.min(120, frames));
        if (!Launcher.dataDir().exists()) Launcher.dataDir().mkdirs();
        File f = new File(Launcher.dataDir(), "config.txt");
        Map<String, String> cfg = Launcher.readConfig(f);
        cfg.put("NX_FRAME_STEP", String.valueOf(clamped));
        Launcher.writeConfig(f, cfg);
    }

    public static void show(final Activity host, int current, final Listener listener) {
        final boolean es = Locale.getDefault().getLanguage().equals("es");
        final float d = host.getResources().getDisplayMetrics().density;
        final int pad = Math.round(14 * d);

        LinearLayout root = new LinearLayout(host);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(pad, Math.round(10 * d), pad, Math.round(6 * d));

        TextView hint = new TextView(host);
        hint.setText(es
                ? "Elige cuántos cuadros avanza/rebobina cada toque en F+ o F− (1–120):"
                : "Choose how many frames each tap of F+ or F− steps (1–120):");
        hint.setTextSize(13);
        root.addView(hint);

        final EditText input = new EditText(host);
        input.setInputType(InputType.TYPE_CLASS_NUMBER);
        input.setSingleLine(true);
        input.setFilters(new InputFilter[] {new InputFilter.LengthFilter(3)});
        input.setText(String.valueOf(Math.max(1, Math.min(120, current))));
        input.setSelection(input.getText().length());
        input.setHint("1 - 120");
        LinearLayout.LayoutParams ilp = new LinearLayout.LayoutParams(-1, -2);
        ilp.topMargin = Math.round(6 * d);
        ilp.bottomMargin = Math.round(8 * d);
        root.addView(input, ilp);

        TextView presetLabel = new TextView(host);
        presetLabel.setText(es ? "Valores rápidos:" : "Quick presets:");
        presetLabel.setTextSize(12);
        root.addView(presetLabel);

        final AlertDialog[] dlgRef = {null};
        for (int rowStart = 0; rowStart < PRESETS.length; rowStart += 5) {
            LinearLayout row = new LinearLayout(host);
            row.setOrientation(LinearLayout.HORIZONTAL);
            for (int k = rowStart; k < Math.min(rowStart + 5, PRESETS.length); k++) {
                final int val = PRESETS[k];
                Button b = new Button(host);
                b.setText(String.valueOf(val));
                b.setAllCaps(false);
                b.setTextSize(12);
                b.setPadding(0, 0, 0, 0);
                b.setMinWidth(0);
                b.setMinimumWidth(0);
                b.setOnClickListener(new View.OnClickListener() {
                    @Override
                    public void onClick(View v) {
                        if (dlgRef[0] != null) dlgRef[0].dismiss();
                        if (listener != null) listener.onStepSelected(val);
                    }
                });
                LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(0, Math.round(38 * d), 1);
                blp.rightMargin = Math.round(3 * d);
                blp.topMargin = Math.round(4 * d);
                row.addView(b, blp);
            }
            root.addView(row);
        }

        AlertDialog dlg = new AlertDialog.Builder(host)
                .setTitle(es ? "Cuadros por toque (F− / F+)" : "Frames per Tap (F− / F+)")
                .setView(root)
                .setPositiveButton("OK", new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface dialog, int which) {
                        try {
                            int val = Integer.parseInt(input.getText().toString().trim());
                            val = Math.max(1, Math.min(120, val));
                            if (listener != null) listener.onStepSelected(val);
                        } catch (Exception e) {
                            Toast.makeText(host,
                                    es ? "Escribe un número entre 1 y 120" : "Enter a number between 1 and 120",
                                    Toast.LENGTH_SHORT).show();
                        }
                    }
                })
                .setNegativeButton(es ? "Cancelar" : "Cancel", null)
                .create();
        dlgRef[0] = dlg;
        dlg.show();
    }
}
