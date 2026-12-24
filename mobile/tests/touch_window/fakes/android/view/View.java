package android.view;
import android.os.IBinder;
public class View {
  public static final int VISIBLE = 0; public interface OnTouchListener { boolean onTouch(View v, MotionEvent e); }
  public int x, y, w, h, visibility; public IBinder token; public ViewGroup.LayoutParams params; public OnTouchListener listener; public java.util.List<android.graphics.Rect> exclusion; private final android.content.Context context;
  public View(android.content.Context c) { context = c; }
  public android.content.Context getContext() { return context; } public android.content.res.Resources getResources() { return new android.content.res.Resources(); } public WindowInsets getRootWindowInsets() { return new WindowInsets(); }
  public boolean isAttachedToWindow() { return token != null; } public IBinder getWindowToken() { return token; } public int getVisibility() { return visibility; } public ViewGroup.LayoutParams getLayoutParams() { return params; }
  public final int getWidth() { return w; } public final int getHeight() { return h; } public void getLocationOnScreen(int[] o) { o[0] = x; o[1] = y; }
  public void setOnTouchListener(OnTouchListener l) { listener = l; } public void setContentDescription(CharSequence s) { } public final void setSystemGestureExclusionRects(java.util.List<android.graphics.Rect> r) { exclusion = r; }
}
