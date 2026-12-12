package com.ultimanium.cpge;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.DialogInterface;

// Java side of the single-instance check (SingleInstance.cpp calls show() over
// JNI): a native activity cannot build an Android dialog from C++, so the
// engine asks for one here.
public final class CpgeSingleInstance {
    private CpgeSingleInstance() {
    }

    public static void show(final Activity activity, final String message) {
        // Dialogs must be created on the UI thread; the caller is the native
        // engine thread.
        activity.runOnUiThread(new Runnable() {
            @Override
            public void run() {
                new AlertDialog.Builder(activity)
                        .setTitle("CPGE Gaming System")
                        .setMessage(message)
                        .setCancelable(false)
                        .setPositiveButton("OK", new DialogInterface.OnClickListener() {
                            @Override
                            public void onClick(DialogInterface dialog, int which) {
                                activity.finish();
                            }
                        })
                        .show();
            }
        });
    }
}
