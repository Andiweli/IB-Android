package com.ast.infinityblade;

import android.annotation.TargetApi;
import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.os.ParcelFileDescriptor;
import android.util.Log;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;
import java.io.File;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashSet;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Locale;
import java.util.Set;

/** First start: finds or asks for the IPA (iOS version 1.4.3) and lets the native importer store the game files. */
public class ImportActivity extends Activity {
    static native void nStart(int fd, String dir, boolean more);
    static native int nResult();
    static native int nPermille();
    private static final int RUNNING = 1;
    private static boolean started;

    private final Handler handler = new Handler();
    private LinearLayout box;
    private ProgressBar bar;
    private TextView status;
    private View first;
    private boolean more; // an update: the data are there, only the program for this kind of process is missing

    private static final int FORMAT = 2; // the same number as in import.cpp
    private static final long NEED = 1130L << 20, SPARE = 400L << 20;

    /** Places for the game data, the first one with enough room is used: the app's own folder, memory cards, on the OUYA the internal storage and the USB drive. The path is the same everywhere: Android/data/<package>/files. */
    private static synchronized List<File> places(Context c) {
        List<File> r = new ArrayList<File>();
        File system = c.getExternalFilesDir(null);
        if (Build.VERSION.SDK_INT >= 19) { add(r, system); for (File f : c.getExternalFilesDirs(null)) add(r, f); return r; }
        // Before Android 4.4 the system names only one folder. On the OUYA that is the internal storage or the USB drive, and it can be another one at the next start: both are looked at, always in the same order.
        String own = "Android/data/" + c.getPackageName() + "/files";
        List<String> usb = Arrays.asList("/mnt/usbdrive", "/mnt/usbdrive1", "/mnt/usbdrive2"), all = new ArrayList<String>(Arrays.asList("/storage/sdcard0", "/mnt/sdcard"));
        for (String v : new String[] {"EXTERNAL_STORAGE", "SECONDARY_STORAGE"}) if (System.getenv(v) != null) all.addAll(Arrays.asList(System.getenv(v).split(":")));
        all.addAll(usb);
        for (String m : all) if (m.length() > 0 && new File(m).canWrite()) add(r, new File(m, own));
        add(r, system);
        for (String m : usb) if (new File(m).canWrite()) {
            File old = new File(m, c.getPackageName().endsWith("test") ? "InfinityBladeTest" : "InfinityBlade"); // a test app keeps to itself
            if (hasGame(old) && !(tried.add(old) && move(old, new File(m, own)))) add(r, old);
        }
        return r;
    }
    /** No place twice, also not by way of a link like /sdcard. */
    private static void add(List<File> r, File f) {
        if (f == null) return;
        for (File x : r) if (real(x).equals(real(f))) return;
        r.add(f);
    }
    private static String real(File f) {
        try { return f.getCanonicalPath().replace("/mnt/shell/emulated/", "/storage/emulated/"); } // Android 4.2 and 4.3 show the internal storage under both names
        catch (java.io.IOException e) { return f.getAbsolutePath(); }
    }
    private static final Set<File> tried = new HashSet<File>(); // only one try for each start of the app: later the game or an import may be using the folder
    private static boolean hasGame(File dir) { return new File(dir, "SwordGame.app").isDirectory() || new File(dir, "import.ok").exists(); }
    /** Version 1.0 kept the game data in a folder of its own on the USB drive. The whole folder moves, with the saved games; nothing is copied or deleted. If that fails, it is used where it is. */
    private static boolean move(File old, File to) {
        String[] l = to.list();
        if (l != null && l.length > 0) { Log.i("IBL", old + " stays, " + to + " is in use"); return false; }
        to.delete(); // only an empty folder, the system makes it when the app asks for its place, and it would be in the way
        to.getParentFile().mkdirs();
        boolean ok = old.renameTo(to);
        if (!ok) to.mkdirs();
        Log.i("IBL", old + (ok ? " moved to " : " could not be moved to ") + to);
        return ok;
    }
    /** The file is written last. Its number is the storage format: raised when the importer changes, then the game files are read in again. */
    private static boolean done(File dir) {
        byte[] b = new byte[32];
        try {
            java.io.FileInputStream in = new java.io.FileInputStream(new File(dir, "import.ok"));
            try { int n = in.read(b); return n > 0 && new String(b, 0, n, "US-ASCII").trim().endsWith(" " + FORMAT); } finally { in.close(); }
        } catch (java.io.IOException e) { return false; }
    }
    private static File data; // found once, it stays the same until the app is started again
    /** Where complete game data are, null: nowhere yet. If they are in several places, the one with the newest saved game counts, without a saved game the first one. */
    private static synchronized File dataDir(Context c) {
        if (data != null && done(data)) return data;
        data = null;
        long newest = -1;
        // version 0.1 left the shader file out, without it the game does not start
        for (File f : places(c)) if (done(f) && new File(f, "SwordGame.app/CookedIPhone/GlobalShaderCache-PC-D3D-SM3.bin").exists()) {
            long t = new File(f, "Documents/SwordSave.bin").lastModified(); // 0: there is none
            Log.i("IBL", "game data in " + f + ", saved game " + t);
            if (t > newest) { newest = t; data = f; }
        }
        return data;
    }
    private static boolean wide() {
        return Build.VERSION.SDK_INT >= 23 ? android.os.Process.is64Bit() : String.valueOf(System.getProperty("os.arch")).contains("64");
    }
    /** Where the imported game is, null: nowhere yet. The IPA holds a 32 bit and a 64 bit program, the import keeps only the one it needs. */
    static File gameDir(Context c) {
        File f = dataDir(c);
        return f != null && new File(f, wide() ? "SwordGame.app/SwordGame64" : "SwordGame.app/SwordGame").exists() ? f : null;
    }
    private static long size(File f) {
        File[] l = f.listFiles();
        if (l == null) return f.length();
        long n = 0;
        for (File x : l) n += size(x);
        return n;
    }
    /** The first place where some room is left for other apps, otherwise the one with the most. What an interrupted import already stored counts as free. */
    private static File target(Context c) {
        File best = null;
        long most = -1;
        for (File f : places(c)) {
            f.mkdirs();
            long n = f.getUsableSpace() + size(new File(f, "SwordGame.app")) + new File(f, "textures.bin").length();
            Log.i("IBL", f + ": " + (n >> 20) + " MB free");
            if (n >= NEED + SPARE) return f;
            if (n > most) { most = n; best = f; }
        }
        return best == null ? c.getFilesDir() : best;
    }

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON | WindowManager.LayoutParams.FLAG_FULLSCREEN);
        System.loadLibrary("ibl");
        MainActivity.nReserve(); // the game follows in the same process and needs its fixed addresses
        box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setGravity(Gravity.CENTER);
        int p = dp(32);
        box.setPadding(p, p, p, p);
        ScrollView s = new ScrollView(this);
        s.setFillViewport(true);
        s.setFocusable(false); // no focus frame around the page while the bar runs
        s.setBackgroundColor(Color.rgb(12, 14, 16));
        s.addView(box, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        setContentView(s);
        if (started && nResult() == RUNNING) showProgress(); else search(0);
    }

    private int dp(int v) { return Math.round(v * getResources().getDisplayMetrics().density); }
    private TextView text(String t, int size, int colour) {
        TextView v = new TextView(this);
        v.setText(t);
        v.setTextColor(colour);
        v.setTextSize(TypedValue.COMPLEX_UNIT_SP, size);
        v.setGravity(Gravity.CENTER);
        v.setPadding(0, dp(6), 0, dp(6));
        box.addView(v, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        return v;
    }
    private static GradientDrawable plate(int fill, int line) {
        GradientDrawable d = new GradientDrawable();
        d.setColor(fill);
        d.setStroke(3, line);
        return d;
    }
    @SuppressWarnings("deprecation")
    private Button button(String t, final Runnable r) {
        Button v = new Button(this);
        v.setText(t);
        v.setTextColor(Color.BLACK);
        v.setTextSize(TypedValue.COMPLEX_UNIT_SP, 18);
        StateListDrawable d = new StateListDrawable();
        GradientDrawable on = plate(Color.rgb(255, 208, 96), Color.rgb(210, 150, 30));
        d.addState(new int[] {android.R.attr.state_pressed}, on);
        d.addState(new int[] {android.R.attr.state_focused}, on);
        d.addState(new int[] {}, plate(Color.rgb(196, 170, 110), Color.rgb(120, 95, 45)));
        v.setBackgroundDrawable(d);
        v.setPadding(dp(16), dp(10), dp(16), dp(10));
        v.setOnClickListener(new View.OnClickListener() { @Override public void onClick(View x) { r.run(); } });
        LinearLayout.LayoutParams l = new LinearLayout.LayoutParams(dp(460), ViewGroup.LayoutParams.WRAP_CONTENT);
        l.topMargin = dp(10);
        box.addView(v, l);
        return v;
    }

    /** Folders an IPA is usually put in, without asking for a permission: the places for the game data, shared storage and USB drives where they are readable. */
    private static List<File> find(Context c, String name) {
        LinkedHashSet<File> roots = new LinkedHashSet<File>();
        roots.addAll(places(c));
        roots.add(Environment.getExternalStorageDirectory());
        roots.add(Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOWNLOADS));
        for (String m : new String[] {"/mnt/usbdrive", "/mnt/usb_storage", "/storage"}) {
            roots.add(new File(m));
            File[] sub = new File(m).listFiles();
            if (sub != null) for (File f : sub) if (f.isDirectory()) { roots.add(f); roots.add(new File(f, "Download")); }
        }
        List<File> r = new ArrayList<File>();
        LinkedHashSet<String> seen = new LinkedHashSet<String>();
        for (File d : roots) {
            File[] l = d == null ? null : d.listFiles();
            if (l != null) for (File f : l) if (f.getName().toLowerCase(Locale.ROOT).matches(name) && f.isFile() && seen.add(f.getName() + f.length())) r.add(f); // the name first: asking a slow drive about every file took so long that Android closed the app
        }
        return r;
    }
    /** Other games may lie next to it: files that are called like this one come first. */
    private List<File> find() {
        List<File> r = new ArrayList<File>();
        for (File f : find(this, ".*\\.ipa")) {
            if (f.getName().toLowerCase(Locale.ROOT).matches("(?s).*(infinity|blade).*")) r.add(0, f);
            else r.add(f);
        }
        return r;
    }
    private void play() {
        startActivity(new Intent(this, MainActivity.class).putExtras(getIntent()));
        finish();
    }
    private void search(final int error) {
        box.removeAllViews();
        text(getString(R.string.import_searching), 18, Color.WHITE);
        new Thread() { @Override public void run() {
            more = dataDir(ImportActivity.this) != null;
            final List<File> l = find();
            handler.post(new Runnable() { @Override public void run() { choose(l, error); } });
        } }.start();
    }
    private void choose(List<File> found, int error) {
        if (isFinishing()) return;
        box.removeAllViews();
        text(getString(more ? R.string.import_title_more : R.string.import_title), 26, Color.rgb(230, 190, 90));
        if (error != 0) {
            int id = getResources().getIdentifier("import_error_" + error, "string", getPackageName());
            text(getString(id != 0 ? id : R.string.import_error_6), 18, Color.rgb(255, 140, 110));
        }
        if (more) text(getString(R.string.import_more), 18, Color.WHITE);
        boolean picker = Build.VERSION.SDK_INT >= 19 && pickIntent().resolveActivity(getPackageManager()) != null;
        if (found.isEmpty()) text(getString(picker ? R.string.import_pick : R.string.import_copy), 18, Color.WHITE);
        else text(getString(R.string.import_found), 18, Color.WHITE);
        first = null;
        for (final File f : found) {
            Button x = button(f.getName(), new Runnable() { @Override public void run() { start(f); } });
            if (first == null) first = x;
        }
        if (picker) {
            Button x = button(getString(R.string.import_choose), new Runnable() { @Override public void run() { startActivityForResult(pickIntent(), 1); } });
            if (first == null) first = x;
        }
        Button again = button(getString(R.string.import_again), new Runnable() { @Override public void run() { search(0); } });
        if (first == null) first = again;
        first.setFocusableInTouchMode(true); // so that it is marked from the beginning and A works at once
        first.requestFocus();
    }
    @TargetApi(19) private static Intent pickIntent() { return new Intent("android.intent.action.OPEN_DOCUMENT").addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"); }
    @Override protected void onActivityResult(int q, int r, Intent i) {
        if (q != 1 || r != RESULT_OK || i == null || i.getData() == null) return;
        try {
            Uri u = i.getData();
            start(getContentResolver().openFileDescriptor(u, "r"));
        } catch (Exception e) { Log.w("IBL", "file not opened", e); search(9); }
    }
    private void start(File f) {
        try { start(ParcelFileDescriptor.open(f, ParcelFileDescriptor.MODE_READ_ONLY)); }
        catch (Exception e) { Log.w("IBL", "file not opened", e); search(6); }
    }
    private void start(ParcelFileDescriptor f) {
        started = true;
        final int fd = f.detachFd();
        box.removeAllViews();
        text(getString(more ? R.string.import_title_more : R.string.import_title), 26, Color.rgb(230, 190, 90));
        text(getString(more ? R.string.import_running_more : R.string.import_running), 18, Color.WHITE);
        new Thread() { @Override public void run() {
            File data = dataDir(ImportActivity.this);
            nStart(fd, (data != null ? data : target(ImportActivity.this)).getAbsolutePath(), data != null);
            handler.post(new Runnable() { @Override public void run() { if (!isFinishing()) showProgress(); } });
        } }.start();
    }
    private void showProgress() {
        box.removeAllViews();
        first = null;
        text(getString(more ? R.string.import_title_more : R.string.import_title), 26, Color.rgb(230, 190, 90));
        text(getString(more ? R.string.import_running_more : R.string.import_running), 18, Color.WHITE);
        bar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        bar.setMax(1000);
        bar.setIndeterminate(more); // only seconds
        box.addView(bar, new LinearLayout.LayoutParams(dp(460), dp(28)));
        status = text("", 20, Color.rgb(255, 208, 96));
        handler.post(tick);
    }
    private final Runnable tick = new Runnable() { @Override public void run() {
        int r = nResult();
        if (r == RUNNING) {
            bar.setProgress(nPermille());
            if (!more) status.setText(nPermille() / 10 + " %");
            handler.postDelayed(this, 400);
        } else if (isFinishing()) return;
        else if (r == 0 && gameDir(ImportActivity.this) != null) play();
        else search(r == 0 ? 6 : r);
    } };

    /** The buttons of a controller work like the enter key, B goes back. */
    @Override public boolean dispatchKeyEvent(KeyEvent e) {
        int k = e.getKeyCode();
        if (k == KeyEvent.KEYCODE_BUTTON_A || k == KeyEvent.KEYCODE_BUTTON_START) {
            View f = getCurrentFocus();
            if (e.getAction() == KeyEvent.ACTION_UP) {
                if (f instanceof Button) f.performClick();
                else if (first != null) first.requestFocus(); // after a touch nothing is selected yet
            }
            return true;
        }
        if (k == KeyEvent.KEYCODE_BUTTON_B) { if (e.getAction() == KeyEvent.ACTION_UP) onBackPressed(); return true; }
        return super.dispatchKeyEvent(e);
    }
    /** An import keeps running in the background. */
    @Override public void onBackPressed() { if (nResult() == RUNNING) moveTaskToBack(true); else super.onBackPressed(); }
    @Override protected void onDestroy() { super.onDestroy(); handler.removeCallbacks(tick); }
}
