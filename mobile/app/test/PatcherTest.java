import java.io.*;
import java.nio.file.*;
import java.security.*;
import java.security.cert.X509Certificate;
import java.util.*;
import java.util.zip.*;
import remixplus.mobile.app.*;

/** Runs the detection and the patcher on a PC. run_tests.sh makes the sample games and checks the results with Google's own tools. */
public class PatcherTest {
  static int failures;

  static void check(boolean ok, String what) {
    System.out.println((ok ? "ok      " : "FAILED  ") + what);
    if (!ok) { failures++; }
  }

  static File zip(File dir, String name, String... entries) throws IOException {
    File f = new File(dir, name);
    try (ZipOutputStream z = new ZipOutputStream(new FileOutputStream(f))) {
      for (String e : entries) {
        String[] p = e.split("=", 2);
        z.putNextEntry(new ZipEntry(p[0]));
        z.write((p.length > 1 ? p[1] : "x").getBytes("UTF-8"));
      }
    }
    return f;
  }

  static String products(String pkg, File... apks) throws IOException {
    StringBuilder b = new StringBuilder();
    for (AntiCheat.Finding f : AntiCheat.scan(pkg, Arrays.asList(apks))) { b.append(f.product).append(';'); }
    return b.toString();
  }

  public static void main(String[] a) throws Exception {
    File dir = new File(a[0]);
    File clean = zip(dir, "c1.zip", "lib/arm64-v8a/libunity.so", "assets/bin/Data/level0", "classes.dex");
    check(products("com.sample.game", clean).isEmpty(), "a plain game has no finding");
    check(products("com.sample.game", clean, zip(dir, "c2.zip", "lib/arm64-v8a/libanogs.so")).equals("Tencent ACE;"), "anti-cheat in a split APK");
    check(products("com.sample.game", zip(dir, "c3.zip", "lib/armeabi-v7a/libNetHTProtect.so", "assets/AppGuard/x")).equals("NetEase Yidun;AppGuard;"), "two products, any letter case");
    check(products("com.sample.game", zip(dir, "c4.zip", "assets/EasyAntiCheat/settings.json")).equals("Anti-cheat;"), "named anti-cheat folder");
    char[] pad = new char[65530]; Arrays.fill(pad, 'q');
    check(products("com.sample.game", zip(dir, "c5.zip", "assets/bin/Data/Managed/Metadata/global-metadata.dat=" + new String(pad) + "CodeStage.AntiCheat.Detectors")).equals("Anti-Cheat Toolkit;"), "Unity toolkit in the metadata, across two reads");
    check(!products("com.activision.callofduty.shooter", clean).isEmpty() && products("com.eagames.solo", clean).isEmpty(), "known online games by package name");
    check(products("com.sample.game", new File(dir, "pairip.apk")).startsWith("Google Play") && products("com.sample.game", new File(dir, "plain.apk")).isEmpty(), "Play's installer check, which only shows in the manifest");
    check(products("com.sample.game", zip(dir, "c6.zip", "lib/arm64-v8a/libpairipcore.so")).startsWith("Google Play"), "Play's tamper protection");
    boolean threw = false;
    try { AntiCheat.scan("a.b", Collections.singletonList(new File(dir, "missing.apk"))); } catch (IOException e) { threw = true; }
    check(threw, "an unreadable game is an error, not a pass");

    KeyStore ks = KeyStore.getInstance("PKCS12");
    ks.load(new FileInputStream(new File(dir, "k.p12")), "123456".toCharArray());
    PrivateKey key = (PrivateKey) ks.getKey("k", "123456".toCharArray());
    X509Certificate cert = (X509Certificate) ks.getCertificate("k");
    byte[] library = Files.readAllBytes(new File(a[1]).toPath());
    int[] last = { 0 };
    List<File> one = Patcher.patch(Collections.singletonList(new File(dir, "plain.apk")), new File(dir, "out1"), library, key, cert, p -> { if (p < last[0]) { failures++; } last[0] = p; });
    List<File> two = Patcher.patch(Arrays.asList(new File(dir, "base.apk"), new File(dir, "split.apk")), new File(dir, "out2"), library, key, cert, p -> { });
    check(last[0] >= 99 && one.size() == 1 && two.size() == 2, "progress reaches the end, one file per APK");
    GameFiles g1 = GameFiles.read(one), g2 = GameFiles.read(two);
    check(g1.hasWrapper && g1.engine.equals("Unity") && g1.abi.equals("arm64-v8a"), "wrapper inside, Unity found");
    check(g2.hasWrapper && g2.libraryApk == 1, "in a split game the wrapper joins the split with the libraries");
    try (ZipFile z = new ZipFile(one.get(0)); ZipFile o = new ZipFile(new File(dir, "plain.apk"))) {
      check(z.getEntry("lib/armeabi-v7a/libRemixPlusMobile.so") == null, "only the ABI that Android will run");
      int same = 0, all = 0;
      for (Enumeration<? extends ZipEntry> e = o.entries(); e.hasMoreElements();) {
        ZipEntry x = e.nextElement();
        if (x.getName().startsWith("META-INF/") || x.getName().equals("AndroidManifest.xml")) { continue; }
        all++;
        ZipEntry y = z.getEntry(x.getName());
        if (y != null && y.getCrc() == x.getCrc() && y.getMethod() == x.getMethod() && Arrays.equals(o.getInputStream(x).readAllBytes(), z.getInputStream(y).readAllBytes())) { same++; }
      }
      check(all > 3 && same == all, "every other file is unchanged: " + same + " of " + all);
      check(Arrays.equals(z.getInputStream(z.getEntry("lib/arm64-v8a/libRemixPlusMobile.so")).readAllBytes(), library), "the library is intact");
    }
    threw = false;
    try { Patcher.patch(one, new File(dir, "out3"), library, key, cert, p -> { }); } catch (IOException e) { threw = true; }
    check(threw, "patching twice is refused");
    GameFiles old = GameFiles.read(Collections.singletonList(zip(dir, "c7.zip", "lib/armeabi-v7a/libgdx.so"))), x86 = GameFiles.read(Collections.singletonList(zip(dir, "c8.zip", "lib/x86_64/libgdx.so")));
    check(old.wrapperAbi.equals("armeabi-v7a") && x86.abi == null, "32-bit games get the 32-bit library, x86-only games none");
    System.exit(failures);
  }
}
