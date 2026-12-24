package android.view;
public final class MotionEvent {
  public static final int ACTION_CANCEL = 3, ACTION_POINTER_UP = 6; private final int action, index; private final float x, y;
  public MotionEvent(int action, int index, float x, float y) { this.action = action; this.index = index; this.x = x; this.y = y; }
  public int getActionMasked() { return action; } public int getActionIndex() { return index; } public float getRawX() { return x; } public float getRawY() { return y; }
}
