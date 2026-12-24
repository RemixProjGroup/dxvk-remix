package android.content;
import java.io.File;
public class Context {
  public static final int MODE_PRIVATE = 0; public static final String ACTIVITY_SERVICE = "activity"; public static File files;
  private static final java.util.Map<String, SharedPreferences> prefs = new java.util.HashMap<>();
  public Context getApplicationContext() { return this; } public String getPackageName() { return "remixplus.mobile.app"; } public File getFilesDir() { return files; } public ContentResolver getContentResolver() { return new ContentResolver(); }
  public SharedPreferences getSharedPreferences(String n, int m) { return prefs.computeIfAbsent(n, k -> new SharedPreferences()); } public android.content.pm.PackageManager getPackageManager() { return android.content.pm.PackageManager.ONE; }
  public android.content.pm.ApplicationInfo getApplicationInfo() { android.content.pm.ApplicationInfo a = new android.content.pm.ApplicationInfo(); a.sourceDir = new File(files, "self.apk").getPath(); return a; }
  public int checkCallingOrSelfPermission(String p) { return android.provider.Settings.allowed ? 0 : -1; } public Object getSystemService(String n) { return new android.app.ActivityManager(); } public void startActivity(Intent i) { }
}
