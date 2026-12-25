package remixplus.mobile.app;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.Enumeration;
import java.util.List;
import java.util.Locale;
import java.util.regex.Pattern;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/**
 * Looks for anti-cheat and tamper protection in a game's APKs.
 * It knows products by the files they ship, so it can miss a new or renamed one. Any finding blocks the game.
 */
public final class AntiCheat {
  public static final class Finding {
    public final String product;
    public final String evidence;

    Finding(String product, String evidence) {
      this.product = product;
      this.evidence = evidence;
    }
  }

  /** Lower-case file names, without their folder, and the product that ships them. */
  private static final String[][] FILES = {
    { "libtersafe.so", "Tencent ACE" }, { "libtersafe2.so", "Tencent ACE" }, { "libtprt.so", "Tencent ACE" }, { "libanogs.so", "Tencent ACE" }, { "libanort.so", "Tencent ACE" },
    { "libnethtprotect.so", "NetEase Yidun" }, { "libnesec.so", "NetEase Yidun" },
    { "libxigncode.so", "XIGNCODE3" },
    { "libappguard.so", "AppGuard" }, { "libappguard-x86.so", "AppGuard" }, { "libdiresu.so", "NHN AppGuard" },
    { "libliapp.so", "LIAPP" },
    { "libcovault-appsec.so", "AppSealing" }, { "libcovault.so", "AppSealing" },
    { "libdexprotector.so", "DexProtector" },
    { "guardit4j.fin", "Arxan GuardIT" },
    { "libdexhelper.so", "SecNeo" }, { "libsecexe.so", "Bangcle" }, { "libsecshell.so", "Bangcle" },
    { "libjiagu.so", "Qihoo Jiagu" }, { "libjiagu_64.so", "Qihoo Jiagu" }, { "libjiagu_art.so", "Qihoo Jiagu" },
    { "libmsaoaidsec.so", "MSA security SDK" },
    { "libpairipcore.so", "Google Play automatic protection" },
    { "actk.runtime.dll", "Anti-Cheat Toolkit" }
  };

  /** Parts of a lower-case path. */
  private static final String[][] PATHS = { { "assets/appguard/", "AppGuard" }, { "assets/dp.arm", "DexProtector" }, { "battleye", "BattlEye" }, { "beclient", "BattlEye" }, { "gameguard", "nProtect GameGuard" }, { "xigncode", "XIGNCODE3" } };

  private static final Pattern NAMED = Pattern.compile("(anti[-_ ]?cheat|easyanticheat)");

  /** Competitive online games that check for modified apps on their servers, whatever their files show. A trailing dot matches a whole publisher. */
  private static final String[] PACKAGES = {
    "com.tencent.", "com.pubg.", "com.vng.pubgmobile", "com.rekoo.pubgm", "com.activision.", "com.garena.", "com.dts.freefire", "com.epicgames.", "com.roblox.",
    "com.mihoyo.", "com.hoyoverse.", "com.supercell.", "com.riotgames.", "com.mobile.legends", "com.netease.", "com.levelinfinite.", "com.proximabeta.",
    "com.blizzard.", "com.nianticlabs.", "com.farlightgames.", "com.kurogame.", "com.pearlabyss.", "com.krafton.", "com.nexon.", "com.ea.gp."
  };

  private AntiCheat() { }

  public static List<Finding> scan(String packageName, List<File> apks) throws IOException {
    List<Finding> found = new ArrayList<>();
    String name = packageName.toLowerCase(Locale.ROOT);
    for (String p : PACKAGES) {
      if (name.startsWith(p)) {
        add(found, "Online game that checks for modified apps", packageName);
        break;
      }
    }
    for (File apk : apks) {
      try (ZipFile zip = new ZipFile(apk)) {
        for (Enumeration<? extends ZipEntry> e = zip.entries(); e.hasMoreElements();) {
          ZipEntry entry = e.nextElement();
          check(entry.getName(), found);
          // The installer check of Play's protection has no library of its own, but Play adds its screen to the manifest.
          if (entry.getName().equals("AndroidManifest.xml") && (contains(zip, entry, "com.pairip.".getBytes("UTF-16LE")) || contains(zip, entry, "com.pairip.".getBytes("UTF-8")))) {
            add(found, "Google Play automatic protection", "com.pairip in the manifest");
          }
          if (entry.getName().endsWith("/global-metadata.dat") && contains(zip, entry, "CodeStage.AntiCheat".getBytes("UTF-8"))) {
            add(found, "Anti-Cheat Toolkit", "CodeStage.AntiCheat");
          }
        }
      }
    }
    return found;
  }

  static void check(String path, List<Finding> found) {
    String lower = path.toLowerCase(Locale.ROOT);
    String file = lower.substring(lower.lastIndexOf('/') + 1);
    for (String[] f : FILES) {
      if (file.equals(f[0])) {
        add(found, f[1], path);
        return;
      }
    }
    for (String[] p : PATHS) {
      if (lower.contains(p[0])) {
        add(found, p[1], path);
        return;
      }
    }
    if (NAMED.matcher(lower).find()) {
      add(found, "Anti-cheat", path);
    }
  }

  private static void add(List<Finding> found, String product, String evidence) {
    for (Finding f : found) {
      if (f.product.equals(product)) {
        return;
      }
    }
    found.add(new Finding(product, evidence));
  }

  private static boolean contains(ZipFile zip, ZipEntry entry, byte[] want) throws IOException {
    byte[] buffer = new byte[1 << 16];
    int kept = 0;
    try (InputStream in = zip.getInputStream(entry)) {
      for (int n; (n = in.read(buffer, kept, buffer.length - kept)) > 0;) {
        int end = kept + n;
        for (int i = 0; i + want.length <= end; i++) {
          int k = 0;
          while (k < want.length && buffer[i + k] == want[k]) {
            k++;
          }
          if (k == want.length) {
            return true;
          }
        }
        // A match can continue in the next read.
        kept = Math.min(want.length - 1, end);
        System.arraycopy(buffer, end - kept, buffer, 0, kept);
      }
    }
    return false;
  }
}
