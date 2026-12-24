package remixplus.mobile.app;

import android.content.ContentResolver;
import android.content.Context;
import android.content.pm.PackageManager;
import android.os.Build;
import android.provider.Settings;

import java.io.File;

/** What this phone can do, and the system settings that make Android load the wrapper. */
final class Phone {
  static final String PERMISSION = "android.permission.WRITE_SECURE_SETTINGS";

  /** The GPU's name, and what it lacks for ray tracing. The second is empty when it can. */
  private static native String[] gpu();

  private static String[] gpu;

  private Phone() { }

  static synchronized String[] graphics() {
    if (gpu == null) {
      try {
        System.loadLibrary("RemixPlusMobile");
        gpu = gpu();
      } catch (Throwable e) {
        gpu = new String[] { "", "a working copy of the Remix library (" + e.getMessage() + ")" };
      }
      if (gpu == null) {
        gpu = new String[] { "", "Vulkan" };
      }
    }
    return gpu;
  }

  static boolean canTurnOn(Context c) {
    return c.checkCallingOrSelfPermission(PERMISSION) == PackageManager.PERMISSION_GRANTED;
  }

  static boolean canInstall(Context c) {
    try {
      return Build.VERSION.SDK_INT < 26 || (Boolean) PackageManager.class.getMethod("canRequestPackageInstalls").invoke(c.getPackageManager());
    } catch (ReflectiveOperationException e) {
      return true;
    }
  }

  static boolean hasRoot() {
    for (String p : new String[] { "/system/bin/su", "/system/xbin/su", "/sbin/su", "/product/bin/su", "/debug_ramdisk/su" }) {
      if (new File(p).exists()) {
        return true;
      }
    }
    return false;
  }

  static boolean grantWithRoot(Context c) throws Exception {
    Process p = new ProcessBuilder("su", "-c", "pm grant " + c.getPackageName() + " " + PERMISSION).redirectErrorStream(true).start();
    p.waitFor();
    return canTurnOn(c);
  }

  /** Android loads layers for one app at a time, so this is set each time a game starts. */
  static void turnOnFor(Context c, String packageName) {
    ContentResolver r = c.getContentResolver();
    Settings.Global.putString(r, "gpu_debug_app", packageName);
    Settings.Global.putString(r, "gpu_debug_layers_gles", GameFiles.LIBRARY);
    Settings.Global.putString(r, "gpu_debug_layer_app", "");
    Settings.Global.putInt(r, "enable_gpu_debug_layers", 1);
  }
}
