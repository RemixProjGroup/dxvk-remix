package android.content; public class Context { public static final String WINDOW_SERVICE = "window"; public Object getSystemService(String n) { return android.view.FakeWindows.get(); } }
