package android.content;
public class SharedPreferences { private final java.util.Map<String, String> m = new java.util.concurrent.ConcurrentHashMap<>(); public String getString(String k, String d) { return m.getOrDefault(k, d); } public Editor edit() { return new Editor(); }
  public class Editor { public Editor putString(String k, String v) { if (v == null) m.remove(k); else m.put(k, v); return this; } public void apply() { } public boolean commit() { return true; } } }
