package android.content.pm;
import java.io.File;
import java.util.*;
public class PackageManager {
  public static final int PERMISSION_GRANTED = 0; public static final PackageManager ONE = new PackageManager(); public final Map<String, PackageInfo> all = new LinkedHashMap<>(); public final PackageInstaller installer = new PackageInstaller();
  public static class NameNotFoundException extends Exception { }
  public List<PackageInfo> getInstalledPackages(int f) { return new ArrayList<>(all.values()); } public PackageInfo getPackageInfo(String p, int f) throws NameNotFoundException { PackageInfo i = all.get(p); if (i == null) throw new NameNotFoundException(); return i; }
  public CharSequence getApplicationLabel(ApplicationInfo a) { return a.label; } public android.graphics.drawable.Drawable getApplicationIcon(String p) throws NameNotFoundException { throw new NameNotFoundException(); } public boolean canRequestPackageInstalls() { return true; }
  public PackageInfo getPackageArchiveInfo(String path, int f) { PackageInfo i = new PackageInfo(); i.packageName = new File(path).getParentFile().getName(); return i; } public PackageInstaller getPackageInstaller() { return installer; }
  public android.content.Intent getLaunchIntentForPackage(String p) { return all.containsKey(p) ? new android.content.Intent("launch " + p) : null; }
  static long clock = 1;
  public void put(String pkg, String label, int flags, int category, File... apks) { PackageInfo i = new PackageInfo(); i.packageName = pkg; i.versionName = "1"; i.lastUpdateTime = clock++; ApplicationInfo a = i.applicationInfo = new ApplicationInfo(); a.packageName = pkg; a.label = label; a.flags = flags; a.category = category; a.publicSourceDir = apks[0].getPath(); if (apks.length > 1) { a.splitPublicSourceDirs = new String[apks.length - 1]; for (int k = 1; k < apks.length; k++) a.splitPublicSourceDirs[k - 1] = apks[k].getPath(); } all.put(pkg, i); }
}
