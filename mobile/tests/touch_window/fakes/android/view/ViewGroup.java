package android.view;
public abstract class ViewGroup extends View { public static class LayoutParams { public int width, height; } public final java.util.ArrayList<View> children = new java.util.ArrayList<>(); public ViewGroup(android.content.Context c) { super(c); } public int getChildCount() { return children.size(); } public View getChildAt(int i) { return children.get(i); } }
