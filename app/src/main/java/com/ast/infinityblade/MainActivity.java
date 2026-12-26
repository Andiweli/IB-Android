package com.ast.infinityblade;

import android.app.Activity;
import android.app.ActivityManager;
import android.content.Context;
import android.content.Intent;
import android.os.Build;
import android.os.Bundle;
import android.util.Log;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.WindowManager;
import android.widget.FrameLayout;
import java.io.File;
import java.util.Locale;

/** One surface, the game's own code draws into it. Above it are its start pictures and films, see Ui. */
public class MainActivity extends Activity implements SurfaceHolder.Callback {
    static native boolean nReserve();
    static native void nInit(String dir, String lang, String country, boolean tablet, int memMb, boolean test);
    static native void nSurface(Object surface, int w, int h);
    static native void nTouch(int id, int phase, float x, float y);
    static native void nAxes(float lx, float ly, float rx, float ry, float lt, float rt);
    static native void nButton(int button, boolean down);
    static native void nPad(boolean connected);
    static native void nQuiet(boolean quiet);
    static native void nConsole(String command);
    static native void nActive(boolean active);
    static native void nRefresh(long nanos);

    private int width, height;
    private boolean tablet;
    private float scaleX = 1, scaleY = 1;
    private boolean padSeen, hatUp, hatDown, hatLeft, hatRight;

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        // beside the main thread: a busy USB drive can take longer to answer than Android waits for an app (5 seconds)
        new Thread() { @Override public void run() {
            final File dir = ImportActivity.gameDir(MainActivity.this);
            runOnUiThread(new Runnable() { @Override public void run() {
                if (isFinishing()) return;
                if (dir == null) { startActivity(new Intent(MainActivity.this, ImportActivity.class).putExtras(getIntent())); finish(); return; }
                game = dir;
                if (resumed) begin();
            } });
        } }.start();
    }
    private File game; // found, but not started yet
    private boolean ready, resumed; // ready: the native side is loaded
    private void begin() {
        File dir = game;
        game = null;
        ready = true;
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON | WindowManager.LayoutParams.FLAG_FULLSCREEN);
        if (Build.VERSION.SDK_INT >= 21) clearBars();
        System.loadLibrary("c++_shared");
        System.loadLibrary("ibl");
        if (!nReserve()) Log.w("IBL", "the address range of the game is not free");
        boolean tests = (getApplicationInfo().flags & android.content.pm.ApplicationInfo.FLAG_DEBUGGABLE) != 0;
        if (!tests) setIntent(new Intent()); // the switches below are for test builds
        tablet = getIntent().getBooleanExtra("tablet", false);
        // 720 lines everywhere; the OUYA (OpenGL ES 2.0) keeps full speed with them. A chip that is too slow gets a smaller scene picture, see scene.h.
        int gl = ((ActivityManager) getSystemService(Context.ACTIVITY_SERVICE)).getDeviceConfigurationInfo().reqGlEsVersion;
        height = getIntent().getIntExtra("height", 720);
        Log.i("IBL", "OpenGL ES " + Integer.toHexString(gl) + ", picture height " + height);
        ActivityManager.MemoryInfo mi = new ActivityManager.MemoryInfo();
        ((ActivityManager) getSystemService(Context.ACTIVITY_SERVICE)).getMemoryInfo(mi);
        int mem = (int) Math.min(mi.totalMem >> 20, 2048);
        String lang = getIntent().getStringExtra("lang");
        if (lang == null) lang = Locale.getDefault().getLanguage();
        if (!lang.matches("en|ja|de|fr|es|it|ko|zh|ru|pt|sv|nl")) lang = "en";
        boolean quiet = getIntent().getBooleanExtra("quiet", false);
        nQuiet(quiet);
        Ui.quiet(quiet);
        nInit(dir.getAbsolutePath(), lang, Locale.getDefault().getCountry(), tablet, mem, getIntent().getBooleanExtra("testsaves", false));
        FrameLayout f = new FrameLayout(this);
        SurfaceView v = new SurfaceView(this);
        v.getHolder().addCallback(this);
        f.addView(v, new FrameLayout.LayoutParams(-1, -1));
        FrameLayout over = new FrameLayout(this);
        f.addView(over, new FrameLayout.LayoutParams(-1, -1));
        Ui.start(this, over);
        Refresh.set(true);
        setContentView(f);
        for (int id : InputDevice.getDeviceIds()) {
            InputDevice d = InputDevice.getDevice(id);
            if (d == null) continue;
            if (InputDevices.isController(d) && getIntent().getBooleanExtra("pad", true)) pad();
            Log.i("IBL", "input device " + d.getName() + " sources " + Integer.toHexString(d.getSources()));
        }
    }

    /** With this old theme Android paints a black strip where the navigation bar was, even while the bar is hidden. */
    @android.annotation.TargetApi(21) private void clearBars() {
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_DRAWS_SYSTEM_BAR_BACKGROUNDS);
        getWindow().setNavigationBarColor(0);
        getWindow().setStatusBarColor(0);
    }
    private void immersive() {
        if (Build.VERSION.SDK_INT >= 19) getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
            | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
            | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN);
    }
    @Override public void onWindowFocusChanged(boolean f) { super.onWindowFocusChanged(f); if (f) immersive(); }

    @Override public void surfaceCreated(SurfaceHolder h) { }
    @Override public void surfaceChanged(SurfaceHolder h, int f, int w, int hh) {
        if (hh <= 0 || w < hh) return;
        if (width == 0) { // the first size still lacks the area of the system bars: take the whole display
            android.graphics.Point p = new android.graphics.Point(w, hh);
            if (Build.VERSION.SDK_INT >= 19) getWindowManager().getDefaultDisplay().getRealSize(p);
            width = Math.round((float) Math.max(p.x, p.y) * height / Math.min(p.x, p.y) / 2) * 2;
        }
        scaleX = (float) width / w; scaleY = (float) height / hh;
        Ui.size(height / 2f, hh); // a point of the game is two pixels
        nSurface(h.getSurface(), width, height);
    }
    @Override public void surfaceDestroyed(SurfaceHolder h) { nSurface(null, 0, 0); }
    private boolean wasPaused, walking;
    private String lastTest;
    private long lastTestAt;
    /** Test builds only: am start … --es console "command" hands a line to the console of the engine. */
    @Override protected void onNewIntent(Intent i) {
        super.onNewIntent(i);
        if ((getApplicationInfo().flags & android.content.pm.ApplicationInfo.FLAG_DEBUGGABLE) == 0) return;
        String c = i.getStringExtra("console");
        if (c != null && c.equals(lastTest) && android.os.SystemClock.uptimeMillis() - lastTestAt < 400) return; // Android 4.1 hands the same line over twice now and then
        if (c != null) { lastTest = c; lastTestAt = android.os.SystemClock.uptimeMillis(); }
        if (!ready) { if (c == null) setIntent(i); return; }
        if (c != null) Log.i("IBL", "test command " + c);
        if (c == null) { // the icon was tapped while a silent test run is still open: from now on it is heard
            boolean q = i.getBooleanExtra("quiet", false);
            nQuiet(q);
            Ui.quiet(q);
        }
        if (c != null) {
            if (c.startsWith("#walk ")) { // "#walk lx ly rx ry milliseconds": holds the sticks for a while
                pad();
                walking = true;
                String[] a = c.split(" +");
                nAxes(Float.parseFloat(a[1]), Float.parseFloat(a[2]), Float.parseFloat(a[3]), Float.parseFloat(a[4]), 0, 0);
                getWindow().getDecorView().postDelayed(new Runnable() { @Override public void run() { walking = false; nAxes(0, 0, 0, 0, 0, 0); } }, Integer.parseInt(a[5]));
            } else nConsole(c);
        }
    }
    @Override protected void onPause() { super.onPause(); resumed = false; if (!ready) return; wasPaused = true; Ui.background(true); nActive(false); Refresh.set(false); }
    @Override protected void onResume() { super.onResume(); resumed = true; if (game != null) begin(); else if (wasPaused) { wasPaused = false; Ui.background(false); nActive(true); Refresh.set(true); } }

    @Override public boolean onTouchEvent(MotionEvent e) {
        if (!ready) return true;
        int a = e.getActionMasked(), i = e.getActionIndex();
        if (a == MotionEvent.ACTION_DOWN || a == MotionEvent.ACTION_POINTER_DOWN) touch(e, i, 0);
        else if (a == MotionEvent.ACTION_MOVE) for (int k = 0; k < e.getPointerCount(); k++) touch(e, k, 1);
        else if (a == MotionEvent.ACTION_UP || a == MotionEvent.ACTION_POINTER_UP) touch(e, i, 3);
        else if (a == MotionEvent.ACTION_CANCEL) for (int k = 0; k < e.getPointerCount(); k++) touch(e, k, 4);
        return true;
    }
    private void touch(MotionEvent e, int i, int phase) { nTouch(e.getPointerId(i), phase, e.getX(i) * scaleX, e.getY(i) * scaleY); }

    private static int map(int k) {
        switch (k) {
            case KeyEvent.KEYCODE_BUTTON_A: case KeyEvent.KEYCODE_DPAD_CENTER: case KeyEvent.KEYCODE_ENTER: return 0;
            case KeyEvent.KEYCODE_BUTTON_B: case KeyEvent.KEYCODE_BACK: return 1;
            case KeyEvent.KEYCODE_BUTTON_X: return 2;
            case KeyEvent.KEYCODE_BUTTON_Y: return 3;
            case KeyEvent.KEYCODE_BUTTON_L1: return 4;
            case KeyEvent.KEYCODE_BUTTON_R1: return 5;
            case KeyEvent.KEYCODE_DPAD_UP: return 6;
            case KeyEvent.KEYCODE_DPAD_DOWN: return 7;
            case KeyEvent.KEYCODE_DPAD_LEFT: return 8;
            case KeyEvent.KEYCODE_DPAD_RIGHT: return 9;
            case KeyEvent.KEYCODE_BUTTON_L2: return 10;
            case KeyEvent.KEYCODE_BUTTON_R2: return 11;
            case KeyEvent.KEYCODE_BUTTON_SELECT: return 13;
            case KeyEvent.KEYCODE_BUTTON_START: case KeyEvent.KEYCODE_MENU: return 12;
            default: return -1;
        }
    }
    private void pad() { if (!padSeen) { padSeen = true; nPad(true); } }
    @Override public boolean dispatchKeyEvent(KeyEvent e) {
        int b = map(e.getKeyCode());
        if (b < 0 || !ready) return super.dispatchKeyEvent(e);
        pad();
        if (e.getRepeatCount() == 0) nButton(b, e.getAction() == KeyEvent.ACTION_DOWN);
        return true;
    }
    private static float dead(float v) { return Math.abs(v) < 0.15f ? 0 : v; }
    private boolean hat(boolean old, boolean now, int b) { if (old != now) nButton(b, now); return now; }
    @Override public boolean onGenericMotionEvent(MotionEvent e) {
        if ((e.getSource() & InputDevice.SOURCE_JOYSTICK) != InputDevice.SOURCE_JOYSTICK) return super.onGenericMotionEvent(e);
        if (walking || !ready) return true; // a real controller at rest would end the test command
        pad();
        float lt = Math.max(e.getAxisValue(MotionEvent.AXIS_LTRIGGER), e.getAxisValue(MotionEvent.AXIS_BRAKE));
        float rt = Math.max(e.getAxisValue(MotionEvent.AXIS_RTRIGGER), e.getAxisValue(MotionEvent.AXIS_GAS));
        float lx = dead(e.getAxisValue(MotionEvent.AXIS_X)), ly = -dead(e.getAxisValue(MotionEvent.AXIS_Y)), rx = dead(e.getAxisValue(MotionEvent.AXIS_Z)), ry = -dead(e.getAxisValue(MotionEvent.AXIS_RZ));
        nAxes(lx, ly, rx, ry, lt, rt);
        float hx = e.getAxisValue(MotionEvent.AXIS_HAT_X), hy = e.getAxisValue(MotionEvent.AXIS_HAT_Y);
        hatLeft = hat(hatLeft, hx < -0.5f, 8); hatRight = hat(hatRight, hx > 0.5f, 9);
        hatUp = hat(hatUp, hy < -0.5f, 6); hatDown = hat(hatDown, hy > 0.5f, 7);
        return true;
    }
}
