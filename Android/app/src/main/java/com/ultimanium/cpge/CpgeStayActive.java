package com.ultimanium.cpge;

import android.app.Activity;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;

// Keeps the game active on phones and tablets: the screen never dims or locks
// while the game is in front, and the status/navigation bars stay hidden.
// main.cpp calls apply() over JNI each time the window gains focus.
public final class CpgeStayActive {
    private CpgeStayActive() {
    }

    public static void apply(final Activity activity) {
        // Window and view state may only be changed on the UI thread; the
        // caller is the native engine thread.
        activity.runOnUiThread(new Runnable() {
            @Override
            @SuppressWarnings("deprecation")    // the replacement needs API 30; minSdk is 26
            public void run() {
                Window window = activity.getWindow();
                window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
                // Sticky immersive: a swipe shows the bars briefly, then they hide again.
                window.getDecorView().setSystemUiVisibility(
                        View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                        | View.SYSTEM_UI_FLAG_FULLSCREEN
                        | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                        | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                        | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                        | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
            }
        });
    }
}
