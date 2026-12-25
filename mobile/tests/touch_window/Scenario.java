import android.content.Context;
import android.os.Handler;
import android.view.*;

public final class Scenario {
  static native void region(boolean visible, float x0, float y0, float x1, float y1);
  static native float[] lastTouch();      // action, x, y, count
  static native void report(String text);
  static native float[] lastDisplay();    // dp, left, top, right, bottom
  static final FakeWindows windows = FakeWindows.get();
  static int failures;
  static void check(boolean ok, String what) { System.out.println((ok ? "ok      " : "FAILED  ") + what); if (!ok) failures++; }
  static boolean near(float a, float b) { return Math.abs(a - b) < 1e-3f; }
  static View window(int type, int x, int y, int w, int h) {
    ViewGroup v = new ViewGroup(new Context()) { }; v.x = x; v.y = y; v.w = w; v.h = h; v.token = new android.os.IBinder() { }; v.params = new WindowManager.LayoutParams(w, h, type, 0, 0); windows.views.add(v); return v;
  }
  static View catcher() { for (View v : windows.views) if (((WindowManager.LayoutParams) v.params).type == 1000 && v.listener != null) return v; return null; }

  static int run() {
    region(true, 0.95f, 0.4f, 1, 0.6f);
    Handler.round(); check(catcher() == null, "waits while the game has no window");
    ViewGroup game = (ViewGroup) window(2, 0, 0, 2400, 1080); window(2, 700, 300, 800, 400); View popup = window(1002, 0, 0, 3000, 3000); View surface = new SurfaceView(new Context()); surface.x = 80; surface.w = 2240; surface.h = 1080; game.children.add(surface);
    Handler.round(); View c = catcher(); check(c != null, "adds the touch window"); if (c == null) return 1;
    WindowManager.LayoutParams p = (WindowManager.LayoutParams) c.params;
    check(p.token == game.token, "belongs to the largest game window, not the dialog or the popup"); check((p.flags & 8) != 0 && (p.flags & 32) != 0, "not focusable, not touch modal"); check(p.layoutInDisplayCutoutMode == 3, "may cover the cutout");
    check(c.x == 80 + 2128 && c.y == 432 && c.w == 112 && c.h == 216, "covers the tab on the game's surface: " + c.x + "," + c.y + " " + c.w + "x" + c.h); check(c.exclusion != null && c.exclusion.get(0).right == 112, "keeps the back swipe away");
    float[] d = lastDisplay(); check(near(d[0], 2.5f / 1080) && near(d[1], 80f / 2240), "reports density and cutout");
    c.listener.onTouch(c, new MotionEvent(0, 0, 80 + 1120, 540)); float[] t = lastTouch(); check(t[0] == 0 && near(t[1], 0.5f) && near(t[2], 0.5f), "touch down in picture coordinates");
    c.listener.onTouch(c, new MotionEvent(5, 1, 0, 0)); check(lastTouch()[3] == t[3], "a second finger is not a new touch"); c.listener.onTouch(c, new MotionEvent(6, 0, 0, 0)); check(lastTouch()[0] == 3, "first finger lifted under a second: cancel");
    region(true, 0.6f, 0, 1, 1); Handler.round(); check(catcher() == c && c.w == 896 && c.h == 1080 && c.x == 80 + 1344, "grows to the open menu");
    windows.views.remove(popup); region(false, 0, 0, 0, 0); Handler.round(); check(catcher() == null, "goes away when the menu is switched off");
    region(true, 0, 0.4f, 0.05f, 0.6f); Handler.round(); check(catcher() != null && catcher().x == 80, "tab on the left");
    View old = catcher(); game.token = null; windows.views.remove(game); Handler.round(); check(!windows.views.contains(old), "leaves with the game's window");
    for (View v : windows.views) v.token = null; windows.views.clear(); View splash = window(1, 0, 0, 1080, 2400); Handler.round(); View first = catcher(); View next = window(1, 0, 0, 1080, 2400); Handler.round(); check(first != null && catcher() != null && ((WindowManager.LayoutParams) catcher().params).token == next.token, "moves to the new window after a splash screen or a rotation");
    check(Handler.queue.size() == 1, "one timer");

    // The app's PendingIntent arrives with the first screen, whose window is gone by the time the game draws.
    windows.views.clear(); android.app.Activity launcher = new android.app.Activity(); android.app.PendingIntent toApp = new android.app.PendingIntent(); launcher.intent = new android.content.Intent(); launcher.intent.extras.put("remixplus.report", toApp);
    android.content.ContextWrapper decor = new android.content.ContextWrapper(); decor.base = new Context(); ViewGroup intro = new ViewGroup(decor) { }; intro.w = 2400; intro.h = 1080; intro.token = new android.os.IBinder() { }; intro.params = new WindowManager.LayoutParams(2400, 1080, 1, 0, 0); View content = new View(launcher); intro.children.add(content); windows.views.add(intro);
    report("no-opengl\nx"); for (int i = 0; i < 4; i++) Handler.round(); windows.views.clear(); ViewGroup late = (ViewGroup) window(1, 0, 0, 2400, 1080); View picture = new SurfaceView(new Context()); picture.w = 2400; picture.h = 1080; late.children.add(picture);
    for (int i = 0; i < 60; i++) Handler.round(); check(toApp.sent.size() == 1 && toApp.sent.get(0).startsWith("no-opengl"), "the report reaches the app after the launcher screen is gone"); check(android.widget.Toast.shown.isEmpty(), "gives a loading screen time");
    for (int i = 0; i < 700; i++) Handler.round(); check(android.widget.Toast.shown.size() == 1 && android.widget.Toast.shown.get(0).contains("Vulkan"), "says once in the game that it does not draw with OpenGL"); check(toApp.sent.size() > 5, "keeps reporting");
    return failures;
  }
}
