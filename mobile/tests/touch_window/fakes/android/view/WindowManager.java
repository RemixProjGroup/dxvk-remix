package android.view;
public interface WindowManager extends ViewManager {
  void removeViewImmediate(View v);
  class LayoutParams extends ViewGroup.LayoutParams {
    public static final int LAST_APPLICATION_WINDOW = 99, TYPE_APPLICATION_PANEL = 1000, FLAG_NOT_FOCUSABLE = 8, FLAG_NOT_TOUCH_MODAL = 32, FLAG_LAYOUT_IN_SCREEN = 256, FLAG_LAYOUT_NO_LIMITS = 512;
    public int x, y, type, flags, format, gravity, layoutInDisplayCutoutMode; public android.os.IBinder token;
    public LayoutParams(int w, int h, int type, int flags, int format) { width = w; height = h; this.type = type; this.flags = flags; this.format = format; } public final void setTitle(CharSequence s) { }
  }
}
