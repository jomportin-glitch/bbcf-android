package io.github.avatarrecomp;

import android.app.Activity;
import android.os.Bundle;
import android.view.View;

/**
 * Standalone layout editor activity launched from Launcher.java.
 * Delegates all editing UI and serialization to ControlsEditorPanel so the launcher and in-game live editor share
 * the exact same layout, macros, slow-motion, and frame-control behavior.
 */
public class ControlsEditor extends Activity {
    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        Runnable done = new Runnable() {
            @Override
            public void run() {
                finish();
            }
        };
        setContentView(new ControlsEditorPanel(this, false, done, done));
        hideSystemBars();
    }

    @Override
    public void onWindowFocusChanged(boolean focus) {
        super.onWindowFocusChanged(focus);
        if (focus) hideSystemBars();
    }

    void hideSystemBars() {
        getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                | View.SYSTEM_UI_FLAG_LAYOUT_STABLE | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_FULLSCREEN);
    }
}
