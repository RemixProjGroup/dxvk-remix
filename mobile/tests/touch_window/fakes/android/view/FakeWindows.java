package android.view;
import java.util.ArrayList;
/** Window list of one app, with the checks a real WindowManager makes. */
public final class FakeWindows implements WindowManager {
  private static final FakeWindows ONE = new FakeWindows(); public static FakeWindows get() { return ONE; } public final ArrayList<View> views = new ArrayList<>();
  private void place(View v, ViewGroup.LayoutParams g) { LayoutParams p = (LayoutParams) g; View parent = null; for (View o : views) if (o.token == p.token && o != v) parent = o; if (parent == null) throw new IllegalStateException("BadTokenException"); v.params = p; v.x = parent.x + p.x; v.y = parent.y + p.y; v.w = p.width; v.h = p.height; }
  public void addView(View v, ViewGroup.LayoutParams p) { if (views.contains(v)) throw new IllegalStateException("already added"); place(v, p); v.token = new android.os.IBinder() { }; views.add(v); }
  public void updateViewLayout(View v, ViewGroup.LayoutParams p) { if (!views.contains(v)) throw new IllegalArgumentException("not attached"); android.os.IBinder own = v.token; v.token = null; place(v, p); v.token = own; }
  public void removeView(View v) { removeViewImmediate(v); } public void removeViewImmediate(View v) { if (!views.remove(v)) throw new IllegalArgumentException("not attached"); v.token = null; }
}
