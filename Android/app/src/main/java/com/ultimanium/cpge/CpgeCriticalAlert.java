// The Android drawing of the Guru Meditation alert (CriticalAlert.cpp): a black full-screen dialog with the flashing red box at the top (red = fatal, yellow = warning).
package com.ultimanium.cpge;

import android.app.Activity;
import android.app.Dialog;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.TextView;
import java.util.concurrent.CountDownLatch;

public final class CpgeCriticalAlert {
    private CpgeCriticalAlert() {}

    // Called from native code.  Blocks the calling thread until the user taps (never the UI thread itself).
    public static void show(final Activity activity, final String text, final boolean warning) {
        final CountDownLatch confirmed = new CountDownLatch(1);
        activity.runOnUiThread(new Runnable() {
            @Override public void run() {
                try {
                    build(activity, text, warning ? Color.rgb(255, 210, 0) : Color.RED, confirmed);
                } catch (RuntimeException e) {          // activity already going away: do not leave the caller waiting
                    confirmed.countDown();
                }
            }
        });
        if (Looper.myLooper() == Looper.getMainLooper()) return;
        try {
            confirmed.await();
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        }
    }

    private static void build(Activity activity, String text, final int ink, final CountDownLatch confirmed) {
        final Dialog dialog = new Dialog(activity, android.R.style.Theme_Black_NoTitleBar_Fullscreen);
        dialog.setCancelable(false);
        final float dp = activity.getResources().getDisplayMetrics().density;

        final GradientDrawable border = new GradientDrawable();
        border.setColor(Color.BLACK);
        border.setStroke((int) (5 * dp), ink);

        final TextView box = new TextView(activity);
        box.setText(text);
        box.setTextColor(ink);
        box.setTextSize(13);
        box.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        box.setGravity(Gravity.CENTER_HORIZONTAL);
        box.setBackground(border);
        final int pad = (int) (14 * dp);
        box.setPadding(pad, pad, pad, pad);

        final FrameLayout root = new FrameLayout(activity);
        root.setBackgroundColor(Color.BLACK);
        FrameLayout.LayoutParams at = new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.TOP);
        at.setMargins(pad / 2, pad / 2, pad / 2, 0);
        root.addView(box, at);

        final long shownAt = SystemClock.uptimeMillis();
        View.OnClickListener tap = new View.OnClickListener() {
            @Override public void onClick(View v) {
                if (SystemClock.uptimeMillis() - shownAt < 600) return;     // a tap already in flight does not count
                dialog.dismiss();
                confirmed.countDown();
            }
        };
        root.setOnClickListener(tap);
        box.setOnClickListener(tap);

        final Handler handler = new Handler(Looper.getMainLooper());
        handler.postDelayed(new Runnable() {
            private boolean lit = true;
            @Override public void run() {
                if (!dialog.isShowing()) return;
                lit = !lit;
                border.setStroke((int) (5 * dp), lit ? ink : Color.BLACK);
                handler.postDelayed(this, 700);
            }
        }, 700);

        dialog.setContentView(root);
        dialog.show();
    }
}
