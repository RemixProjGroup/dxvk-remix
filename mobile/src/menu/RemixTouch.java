package remixplus.mobile;

import android.app.Activity;
import android.app.PendingIntent;
import android.content.Context;
import android.content.ContextWrapper;
import android.content.Intent;
import android.graphics.PixelFormat;
import android.graphics.Rect;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.SurfaceView;
import android.view.TextureView;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.widget.Toast;
import java.util.Collections;
import java.util.List;

/**
 * An invisible window over the menu, or over its edge tab while it is closed. It takes the touches that land there and passes them to
 * the native menu, which draws itself into the game's picture. Every other touch goes to the game untouched.
 * It also tells the Remix Plus Mobile app what the wrapper sees, through the PendingIntent that the app put into the game's launch intent.
 * Loaded from memory by touch_android.cpp. After a change, run tools/build_menu_dex.sh.
 */
public final class RemixTouch implements Runnable, View.OnTouchListener {
  static native void nativeTouch(int action, float x, float y);
  static native boolean nativeRegion(float[] region);   // x0, y0, x1, y1 as fractions of the picture
  static native void nativeDisplay(float dp, float left, float top, float right, float bottom);

  static native String nativeReport();                   // the first line is the result in a word

  private final Handler handler = new Handler(Looper.getMainLooper());
  private final float[] region = new float[4];
  private final int[] at = new int[2];
  private final int[] origin = new int[2];
  private View game, catcher;
  private WindowManager manager;
  private WindowManager.LayoutParams params;
  private int pictureX, pictureY, pictureW, pictureH;   // on the screen
  private boolean failed;
  private PendingIntent report;
  private boolean told;
  private int rounds;

  public static void start() {
    RemixTouch t = new RemixTouch();
    t.handler.post(t);
  }

  @Override public void run() {
    try {
      update();
    } catch (Throwable e) {                             // a game window can go away at any moment; the next round finds the new one
      if (!failed) Log.w("RemixMobile", "menu touch window", e);
      failed = true;
      detach();
    }
    try {
      if (++rounds % 60 == 0) tell();                   // every 3 seconds
    } catch (Throwable e) {
      Log.w("RemixMobile", "report", e);
    }
    handler.postDelayed(this, 50);
  }

  private void tell() throws Exception {
    boolean send = report != null && (rounds < 1200 || rounds % 600 == 0);
    if (!send && told) return;
    String text = nativeReport();
    if (send && game != null) report.send(game.getContext(), 0, new Intent().putExtra("report", text));
    if (told || rounds < 400 || game == null) return;    // a loading screen may come first
    if (text.startsWith("no-opengl") && largestSurface(game) != null) {
      told = true;
      Toast.makeText(game.getContext(), "Remix Plus is loaded, but this game does not draw with OpenGL ES. It most likely uses Vulkan, which is not supported yet.", Toast.LENGTH_LONG).show();
    } else if (!text.startsWith("no-")) {
      told = true;
    }
  }

  /** The app's PendingIntent, from the first of the game's screens. A launcher screen can be gone soon after. */
  private static PendingIntent findReport(View v) {
    for (Context c = v.getContext(); c != null; c = c instanceof ContextWrapper ? ((ContextWrapper) c).getBaseContext() : null) {
      if (c instanceof Activity) {
        Intent i = ((Activity) c).getIntent();
        return i == null ? null : (PendingIntent) i.getParcelableExtra("remixplus.report");
      }
    }
    if (v instanceof ViewGroup) {
      ViewGroup g = (ViewGroup) v;
      for (int i = 0; i < g.getChildCount(); i++) {
        PendingIntent p = findReport(g.getChildAt(i));
        if (p != null) return p;
      }
    }
    return null;
  }

  private void update() throws Exception {
    View now = findGame();                              // a splash screen can give way to the game, and a rotation replaces the window
    if (now != game) {
      detach();
      game = now;
    }
    if (game == null) return;
    if (report == null && rounds < 1200 && rounds % 4 == 0) {
      try { report = findReport(game); } catch (RuntimeException ignored) { }   // extras this process cannot read
    }
    measure();
    if (pictureW <= 0 || pictureH <= 0 || !nativeRegion(region)) { detach(); return; }

    game.getLocationOnScreen(origin);
    int x = pictureX + Math.round(region[0] * pictureW) - origin[0], y = pictureY + Math.round(region[1] * pictureH) - origin[1];
    int w = Math.max(1, Math.round((region[2] - region[0]) * pictureW)), h = Math.max(1, Math.round((region[3] - region[1]) * pictureH));
    if (catcher == null) {
      Context context = game.getContext();
      manager = (WindowManager) context.getSystemService(Context.WINDOW_SERVICE);
      // Not focusable, so the game keeps focus and its full screen. Not touch modal, so touches outside go to the game.
      params = new WindowManager.LayoutParams(w, h, WindowManager.LayoutParams.TYPE_APPLICATION_PANEL,
          WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE | WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL
              | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN | WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS,
          PixelFormat.TRANSLUCENT);
      params.token = game.getWindowToken();
      params.gravity = Gravity.TOP | Gravity.LEFT;
      params.x = x;
      params.y = y;
      params.setTitle("Remix menu");
      if (Build.VERSION.SDK_INT >= 28) WindowManager.LayoutParams.class.getField("layoutInDisplayCutoutMode").setInt(params, Build.VERSION.SDK_INT >= 30 ? 3 : 1);
      View v = new View(context);
      v.setOnTouchListener(this);
      v.setContentDescription("Remix menu");
      manager.addView(v, params);
      catcher = v;
      excludeGestures(w, h);
      failed = false;
    } else if (x != params.x || y != params.y || w != params.width || h != params.height) {
      params.x = x;
      params.y = y;
      params.width = w;
      params.height = h;
      manager.updateViewLayout(catcher, params);
      excludeGestures(w, h);
    }
  }

  /** Keeps Android's back swipe off the edge tab. */
  private void excludeGestures(int w, int h) throws Exception {
    if (Build.VERSION.SDK_INT >= 29) View.class.getMethod("setSystemGestureExclusionRects", List.class).invoke(catcher, Collections.singletonList(new Rect(0, 0, w, h)));
  }

  private void detach() {
    if (catcher != null) {
      try { manager.removeViewImmediate(catcher); } catch (RuntimeException ignored) { }
      nativeTouch(MotionEvent.ACTION_CANCEL, 0, 0);
    }
    catcher = null;
  }

  /** The largest visible window of the game itself, not a dialog or popup. */
  private View findGame() throws Exception {
    List<?> windows = (List<?>) Class.forName("android.view.inspector.WindowInspector").getMethod("getGlobalWindowViews").invoke(null);
    View best = null;
    for (Object o : windows) {
      View v = (View) o;
      if (!(v.getLayoutParams() instanceof WindowManager.LayoutParams) || !v.isAttachedToWindow() || v.getWindowToken() == null || v.getVisibility() != View.VISIBLE) continue;
      if (((WindowManager.LayoutParams) v.getLayoutParams()).type > WindowManager.LayoutParams.LAST_APPLICATION_WINDOW) continue;
      if (best == null || (long) v.getWidth() * v.getHeight() >= (long) best.getWidth() * best.getHeight()) best = v;  // of equals, the newest
    }
    return best;
  }

  /** Where the game's picture is: its largest surface, or the whole window for games that draw straight into it. */
  private void measure() {
    View picture = largestSurface(game);
    if (picture == null) picture = game;
    picture.getLocationOnScreen(at);
    pictureX = at[0];
    pictureY = at[1];
    pictureW = picture.getWidth();
    pictureH = picture.getHeight();
    if (pictureW <= 0 || pictureH <= 0) return;
    float left = 0, top = 0, right = 0, bottom = 0;
    if (Build.VERSION.SDK_INT >= 28) {
      try {
        WindowInsets insets = game.getRootWindowInsets();
        Object cutout = insets == null ? null : WindowInsets.class.getMethod("getDisplayCutout").invoke(insets);
        if (cutout != null) {
          left = (Integer) cutout.getClass().getMethod("getSafeInsetLeft").invoke(cutout);
          top = (Integer) cutout.getClass().getMethod("getSafeInsetTop").invoke(cutout);
          right = (Integer) cutout.getClass().getMethod("getSafeInsetRight").invoke(cutout);
          bottom = (Integer) cutout.getClass().getMethod("getSafeInsetBottom").invoke(cutout);
        }
      } catch (Exception ignored) { }
    }
    float density = game.getResources().getDisplayMetrics().density;
    nativeDisplay(density / pictureH, left / pictureW, top / pictureH, right / pictureW, bottom / pictureH);
  }

  private static View largestSurface(View v) {
    if (v.getVisibility() != View.VISIBLE) return null;
    if (v instanceof SurfaceView || v instanceof TextureView) return v;
    if (!(v instanceof ViewGroup)) return null;
    View best = null;
    ViewGroup g = (ViewGroup) v;
    for (int i = 0; i < g.getChildCount(); i++) {
      View s = largestSurface(g.getChildAt(i));
      if (s != null && (best == null || (long) s.getWidth() * s.getHeight() > (long) best.getWidth() * best.getHeight())) best = s;
    }
    return best;
  }

  @Override public boolean onTouch(View v, MotionEvent e) {
    int action = e.getActionMasked();
    if (action == MotionEvent.ACTION_POINTER_UP && e.getActionIndex() == 0) action = MotionEvent.ACTION_CANCEL;  // the finger that began has left
    if (action > MotionEvent.ACTION_CANCEL || pictureW <= 0) return true;
    nativeTouch(action, (e.getRawX() - pictureX) / pictureW, (e.getRawY() - pictureY) / pictureH);
    return true;
  }
}
