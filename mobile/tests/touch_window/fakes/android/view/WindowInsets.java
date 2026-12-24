package android.view;
public final class WindowInsets { public DisplayCutout getDisplayCutout() { return new DisplayCutout(); }
  public static final class DisplayCutout { public int getSafeInsetLeft() { return 80; } public int getSafeInsetTop() { return 0; } public int getSafeInsetRight() { return 0; } public int getSafeInsetBottom() { return 0; } } }
