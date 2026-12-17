/* The map on a second screen (the Retroid Pocket Duo's lower one): a window (Presentation) on the display the
 * game isn't on, shown while the game is and the setting "Level map on the second screen" is on.  It polls the
 * game's state (BlastActivity.map*, live_map.cpp) and MapDraw draws it.
 *
 * The window never takes the focus: the controller's keys go to the focused window, and they must keep going to
 * the game after a touch down here. */
package io.github.jrsegrist.blastdecorps;

import android.app.Activity;
import android.app.Presentation;
import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.hardware.display.DisplayManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.Display;
import android.view.MotionEvent;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;

final class SecondScreen implements Runnable {
    private static final int POLL_MS = 16;
    private final Activity activity;
    private final DisplayManager displays;
    private final Handler main = new Handler(Looper.getMainLooper());
    private boolean running;
    private MapWindow window;
    private int refused = -1;   /* a display Android won't show the window on */

    SecondScreen(Activity activity, DisplayManager displays) {
        this.activity = activity;
        this.displays = displays;
    }

    void start() {
        if (running) return;
        running = true;
        main.post(this);
    }

    void stop() {
        running = false;
        main.removeCallbacks(this);
        close();
    }

    @Override
    public void run() {
        if (!running) return;
        main.postDelayed(this, POLL_MS);
        boolean wanted;
        try {
            wanted = BlastActivity.mapWanted();
        } catch (UnsatisfiedLinkError e) {
            return;   /* the game's library isn't up yet */
        }
        Display d = wanted ? other() : null;
        if (window != null && (d == null || window.getDisplay().getDisplayId() != d.getDisplayId() || !window.isShowing()))
            close();
        if (window == null && d != null) open(d);
        if (window != null) window.view.poll();
    }

    /* the display the game isn't on: one made for such windows if there is one */
    private Display other() {
        int own = activity.getWindowManager().getDefaultDisplay().getDisplayId();
        for (Display d : displays.getDisplays(DisplayManager.DISPLAY_CATEGORY_PRESENTATION))
            if (usable(d, own)) return d;
        for (Display d : displays.getDisplays())
            if (usable(d, own)) return d;
        return null;
    }

    private boolean usable(Display d, int own) {
        return d.getDisplayId() != own && d.getDisplayId() != refused && d.getState() != Display.STATE_OFF;
    }

    private void open(Display d) {
        MapWindow w = new MapWindow(activity, d);
        try {
            w.show();
        } catch (RuntimeException e) {   /* (InvalidDisplayException: a display not open to apps' windows) */
            refused = d.getDisplayId();
            BlastActivity.log("android: second screen: display " + d.getDisplayId() + " \"" + d.getName()
                + "\" doesn't take the map: " + e);
            return;
        }
        window = w;
        BlastActivity.mapWatch(true);
        BlastActivity.log("android: second screen: the map is on display " + d.getDisplayId() + " \"" + d.getName() + "\"");
    }

    private void close() {
        if (window == null) return;
        BlastActivity.mapWatch(false);
        try {
            window.dismiss();
        } catch (RuntimeException e) {
            BlastActivity.log("android: second screen: closing: " + e);
        }
        window = null;
    }

    private static final class MapWindow extends Presentation {
        final MapView view;

        MapWindow(Context c, Display d) {
            super(c, d);
            view = new MapView(getContext());
            setCancelable(false);
        }

        @Override
        protected void onCreate(Bundle saved) {
            super.onCreate(saved);
            Window w = getWindow();
            w.requestFeature(Window.FEATURE_NO_TITLE);
            w.addFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE | WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON
                | WindowManager.LayoutParams.FLAG_FULLSCREEN | WindowManager.LayoutParams.FLAG_HARDWARE_ACCELERATED);
            setContentView(view);
            w.setLayout(WindowManager.LayoutParams.MATCH_PARENT, WindowManager.LayoutParams.MATCH_PARENT);
            if (Build.VERSION.SDK_INT >= 30) {
                w.setDecorFitsSystemWindows(false);
                WindowInsetsController ic = w.getInsetsController();
                if (ic != null) {
                    ic.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                    ic.hide(WindowInsets.Type.systemBars());
                }
            }
        }
    }

    private static final class MapView extends View {
        private final MapDraw map = new MapDraw();
        private final SharedPreferences prefs;
        private int serial, shapes, image, loading;
        /* the touch: the fingers' middle and spread when they last moved */
        private float lastX, lastY, lastSpread, downX, downY;
        private boolean moved;

        MapView(Context c) {
            super(c);
            prefs = c.getSharedPreferences("map", Context.MODE_PRIVATE);
            map.turn = prefs.getBoolean("turn", false);
            map.showRdus = prefs.getBoolean("rdus", true);
        }

        void poll() {
            int[] s = BlastActivity.mapState(serial);
            if (s == null) {
                if (map.animating()) invalidate();
                return;
            }
            serial = s[MapDraw.SERIAL];
            if (s[MapDraw.SHAPES] != shapes && s[MapDraw.IN_LEVEL] != 0) {
                shapes = s[MapDraw.SHAPES];
                map.setShapes(BlastActivity.mapShapes());
            }
            if (s[MapDraw.LEVEL] != map.level()) map.setName(BlastActivity.mapName(s[MapDraw.LEVEL]));
            final int want = s[MapDraw.IMAGE];
            if (want != image && s[MapDraw.IN_LEVEL] != 0) {
                image = want;
                map.setImage(null, null);
                if (want != 0) loadImage(want);
            }
            map.setState(s);
            invalidate();
        }

        /* (a few million pixels: off the main thread, which SDL's events also use) */
        private void loadImage(final int want) {
            loading = want;
            new Thread("map picture") {
                @Override
                public void run() {
                    final int[] p = BlastActivity.mapImage();
                    if (p == null) return;
                    final Bitmap b = Bitmap.createBitmap(p, 5, p[0], p[0], p[1], Bitmap.Config.ARGB_8888);
                    final int[] head = { p[0], p[1], p[2], p[3], p[4] };
                    post(new Runnable() {
                        public void run() {
                            if (loading != want || image != want) return;   /* another level meanwhile */
                            map.setImage(b, head);
                            invalidate();
                        }
                    });
                }
            }.start();
        }

        @Override
        protected void onDraw(Canvas c) {
            map.draw(c, getWidth(), getHeight());
        }

        @Override
        public boolean onTouchEvent(MotionEvent e) {
            int n = e.getPointerCount(), skip = e.getActionMasked() == MotionEvent.ACTION_POINTER_UP ? e.getActionIndex() : -1;
            float x = 0, y = 0, spread = 0;
            int k = 0;
            for (int i = 0; i < n; i++)
                if (i != skip) {
                    x += e.getX(i);
                    y += e.getY(i);
                    k++;
                }
            x /= k;
            y /= k;
            for (int i = 0; i < n; i++)
                if (i != skip) spread += (float) Math.hypot(e.getX(i) - x, e.getY(i) - y) / k;
            switch (e.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
                downX = x;
                downY = y;
                moved = false;
                break;
            case MotionEvent.ACTION_MOVE:
                if (!moved && k == 1 && Math.hypot(x - downX, y - downY) < getHeight() * 0.02f) return true;
                if (moved) map.drag(x - lastX, y - lastY, k > 1 && lastSpread > 20 ? spread / lastSpread : 1, x, y);
                moved = true;
                invalidate();
                break;
            case MotionEvent.ACTION_POINTER_DOWN:
                moved = true;
                break;
            case MotionEvent.ACTION_UP:
                if (!moved && map.tap(x, y)) {
                    prefs.edit().putBoolean("turn", map.turn).putBoolean("rdus", map.showRdus).apply();
                    invalidate();
                }
                break;
            default:
                break;
            }
            lastX = x;
            lastY = y;
            lastSpread = spread;
            return true;
        }
    }
}
