package com.ast.infinityblade;

import android.os.Handler;
import android.os.HandlerThread;
import android.os.Process;
import android.view.Choreographer;

/** Tells the native side about every refresh of the display, so that the pictures come evenly (pace.h). */
final class Refresh implements Choreographer.FrameCallback {
    private static Handler handler;
    private static boolean on;

    static void set(final boolean run) {
        if (handler == null) {
            HandlerThread t = new HandlerThread("Refresh", Process.THREAD_PRIORITY_URGENT_DISPLAY);
            t.start();
            handler = new Handler(t.getLooper());
        }
        handler.post(new Runnable() { @Override public void run() {
            if (run && !on) Choreographer.getInstance().postFrameCallback(new Refresh());
            on = run;
        } });
    }

    private final int mine = ++count;
    private static int count;
    @Override public void doFrame(long nanos) {
        if (!on || mine != count) return;
        MainActivity.nRefresh(nanos);
        Choreographer.getInstance().postFrameCallback(this);
    }
}
