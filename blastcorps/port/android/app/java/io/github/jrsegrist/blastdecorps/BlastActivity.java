/* Blast Decorps for Android: SDL2's activity (org.libsdl.app.SDLActivity, from SDL2's source release)
 * with the port's libraries.  SDLActivity loads libSDL2.so and libmain.so (the loader,
 * port/android/loader/bc_loader.c) and runs its SDL_main on its own thread; the loader loads the game
 * (libbcgame.so) itself, at its link address.  The game's window is fullscreen and landscape (the
 * manifest); the device's built-in controls reach the game as an SDL game controller.  StartActivity (the
 * launcher's) starts it once the ROM is in the files folder.
 *
 * The display's refresh rate: Android leaves an app at 60 Hz on a faster panel unless it asks (and
 * Android 15 and later can hold apps marked as games there).  So this asks for the panel's fastest mode at its
 * present resolution, for the window (preferredDisplayModeId) and for the game's surface
 * (Surface.setFrameRate).  Android switches a little later, or not at all (a power-saving setting);
 * SDL asks for the rate only when the surface changes, so every change of the display is passed on to
 * it here, and the game reads the rate from SDL (live_rt64.cpp displayRatePoll).
 *
 * Back (the button or the gesture) opens and closes the game's settings menu, which has a button to quit,
 * instead of leaving the game: the game gets it as the key SDL calls AC Back.  Android 16 hands Back to apps
 * made for it only as a callback; before that it is a key, which SDL passes on itself.
 *
 * A second screen (SecondScreen) shows a live map of the level; the map* methods are the game's
 * (live_android.cpp registers them when the game's library starts). */
package io.github.jrsegrist.blastdecorps;

import android.content.Context;
import android.hardware.display.DisplayManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.system.Os;
import android.util.DisplayMetrics;
import android.util.Log;
import android.view.Display;
import android.view.KeyEvent;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.WindowManager;
import android.window.OnBackInvokedCallback;
import android.window.OnBackInvokedDispatcher;

import org.libsdl.app.SDLActivity;

import java.io.FileDescriptor;
import java.nio.charset.StandardCharsets;
import java.util.Locale;

public class BlastActivity extends SDLActivity implements DisplayManager.DisplayListener, SurfaceHolder.Callback {
    private static final String TAG = "BlastDecorps";
    private DisplayManager displays;
    private int width, height;      /* the surface's size; 0: no surface */
    private float told;             /* the rate SDL was last told */
    private SecondScreen second;

    static native boolean mapWanted();          /* the setting: on */
    static native void mapWatch(boolean on);    /* something shows the map */
    static native int[] mapState(int serial);   /* null: nothing new since */
    static native int[] mapShapes();
    static native int[] mapImage();
    static native String mapName(int level);

    @Override
    protected String[] getLibraries() {
        return new String[] { "SDL2", "main" };
    }

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        if (mSurface == null) return;   /* (SDL's libraries didn't load: it shows a message) */
        Display.Mode best = fastestMode();
        WindowManager.LayoutParams p = getWindow().getAttributes();
        p.preferredDisplayModeId = best.getModeId();
        getWindow().setAttributes(p);
        if (Build.VERSION.SDK_INT >= 33)
            getOnBackInvokedDispatcher().registerOnBackInvokedCallback(OnBackInvokedDispatcher.PRIORITY_DEFAULT,
                new OnBackInvokedCallback() {
                    public void onBackInvoked() {
                        onNativeKeyDown(KeyEvent.KEYCODE_BACK);
                        onNativeKeyUp(KeyEvent.KEYCODE_BACK);
                    }
                });
        mSurface.getHolder().addCallback(this);   /* (after SDL's own: SDL knows the surface first) */
        displays = (DisplayManager) getSystemService(Context.DISPLAY_SERVICE);
        Handler main = new Handler(Looper.getMainLooper());
        displays.registerDisplayListener(this, main);
        second = new SecondScreen(this, displays);
        /* what came of it, into bc.log (the loader sends the standard error there once it runs) */
        main.postDelayed(new Runnable() {
            public void run() {
                logDisplay();
            }
        }, 5000);
    }

    @Override
    protected void onStart() {
        super.onStart();
        if (second != null) second.start();
    }

    @Override
    protected void onStop() {
        if (second != null) second.stop();
        super.onStop();
    }

    @Override
    protected void onDestroy() {
        if (second != null) second.stop();
        if (displays != null) displays.unregisterDisplayListener(this);
        super.onDestroy();
    }

    private Display display() {
        return getWindowManager().getDefaultDisplay();
    }

    /* the mode with the present one's resolution and the highest refresh rate */
    private Display.Mode fastestMode() {
        Display.Mode now = display().getMode(), best = now;
        for (Display.Mode m : display().getSupportedModes())
            if (m.getPhysicalWidth() == now.getPhysicalWidth() && m.getPhysicalHeight() == now.getPhysicalHeight()
                && m.getRefreshRate() > best.getRefreshRate())
                best = m;
        return best;
    }

    @Override
    public void surfaceCreated(SurfaceHolder holder) {
    }

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int w, int h) {
        width = w;
        height = h;
        told = 0;
        Surface s = holder.getSurface();
        float rate = fastestMode().getRefreshRate();
        try {
            if (Build.VERSION.SDK_INT >= 31)
                s.setFrameRate(rate, Surface.FRAME_RATE_COMPATIBILITY_DEFAULT, Surface.CHANGE_FRAME_RATE_ALWAYS);
            else if (Build.VERSION.SDK_INT >= 30)
                s.setFrameRate(rate, Surface.FRAME_RATE_COMPATIBILITY_DEFAULT);
        } catch (RuntimeException e) {
            Log.w(TAG, "setFrameRate(" + rate + "): " + e);
        }
        tellRate();
    }

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        width = height = 0;
    }

    @Override
    public void onDisplayAdded(int id) {
    }

    @Override
    public void onDisplayRemoved(int id) {
    }

    @Override
    public void onDisplayChanged(int id) {
        if (id == display().getDisplayId()) tellRate();
    }

    /* the display's rate to SDL, as SDLSurface.surfaceChanged gives it (rounded: SDL cuts 119.99 to 119) */
    private void tellRate() {
        float rate = Math.round(display().getRefreshRate());
        if (width == 0 || rate == told) return;
        told = rate;
        DisplayMetrics m = new DisplayMetrics();
        display().getRealMetrics(m);
        nativeSetScreenResolution(width, height, m.widthPixels, m.heightPixels, rate);
        onNativeResize();
    }

    /* a line into bc.log (the standard error, once the game runs), else the system's log */
    static void log(String text) {
        byte[] line = (text + "\n").getBytes(StandardCharsets.UTF_8);
        try {
            Os.write(FileDescriptor.err, line, 0, line.length);
        } catch (Exception e) {
            Log.i(TAG, text);
        }
    }

    private void logDisplay() {
        StringBuilder b = new StringBuilder("android: display: ");
        Display.Mode now = display().getMode();
        b.append(String.format(Locale.ROOT, "mode %d, %dx%d at %.2f Hz; this app gets %.2f Hz; asked for mode %d; modes:",
            now.getModeId(), now.getPhysicalWidth(), now.getPhysicalHeight(), now.getRefreshRate(),
            display().getRefreshRate(), getWindow().getAttributes().preferredDisplayModeId));
        for (Display.Mode m : display().getSupportedModes())
            b.append(String.format(Locale.ROOT, " %d: %dx%d@%.2f", m.getModeId(), m.getPhysicalWidth(),
                m.getPhysicalHeight(), m.getRefreshRate()));
        for (Display d : displays.getDisplays()) {
            DisplayMetrics r = new DisplayMetrics();
            d.getRealMetrics(r);
            b.append(String.format(Locale.ROOT, "; display %d \"%s\" %dx%d at %.0f Hz, flags 0x%X%s", d.getDisplayId(),
                d.getName(), r.widthPixels, r.heightPixels, d.getRefreshRate(), d.getFlags(),
                d.getDisplayId() == display().getDisplayId() ? " (the game's)" : ""));
        }
        log(b.toString());
    }
}
