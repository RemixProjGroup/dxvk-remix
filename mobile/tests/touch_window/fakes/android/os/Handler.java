package android.os;
public class Handler {
  public static final java.util.ArrayDeque<Runnable> queue = new java.util.ArrayDeque<>();
  public Handler(Looper l) { if (l != Looper.getMainLooper()) throw new IllegalStateException("not the main thread"); }
  public final boolean post(Runnable r) { queue.add(r); return true; }
  public final boolean postDelayed(Runnable r, long ms) { queue.add(r); return true; }
  public static void round() { for (int n = queue.size(); n > 0; n--) queue.poll().run(); }
}
