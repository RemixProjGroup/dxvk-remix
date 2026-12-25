package remixplus.mobile.app;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Enumeration;
import java.util.List;
import java.util.Locale;
import java.util.zip.ZipEntry;
import java.util.zip.ZipException;
import java.util.zip.ZipFile;

/** Turns files that somebody picked into the APKs of one game: the base first, then its splits. A bundle (.apks, .xapk, .apkm) is unpacked. */
public final class ApkFiles {
  private ApkFiles() { }

  public static List<File> collect(List<File> picked, File work) throws IOException {
    List<File> found = new ArrayList<>();
    for (File f : picked) {
      try (ZipFile zip = new ZipFile(f)) {
        if (zip.getEntry("AndroidManifest.xml") != null) {
          found.add(f);
          continue;
        }
        for (Enumeration<? extends ZipEntry> e = zip.entries(); e.hasMoreElements();) {
          ZipEntry entry = e.nextElement();
          if (!entry.getName().toLowerCase(Locale.ROOT).endsWith(".apk")) {
            continue;
          }
          File out = new File(work, "part_" + found.size() + ".apk");     // the entry's own name is not trusted as a path
          try (InputStream in = zip.getInputStream(entry); FileOutputStream to = new FileOutputStream(out)) {
            byte[] b = new byte[1 << 18];
            for (int n; (n = in.read(b)) > 0;) {
              to.write(b, 0, n);
            }
          }
          found.add(out);
        }
      } catch (ZipException e) {
        throw new IOException("This file is not an APK.");
      }
    }
    List<File> apks = new ArrayList<>();
    for (File f : found) {
      if (ManifestEditor.splitName(Patcher.readFile(f, "AndroidManifest.xml")) == null) {
        if (!apks.isEmpty()) {
          throw new IOException("These files belong to more than one app. Pick the files of one game.");
        }
        apks.add(f);
      }
    }
    if (apks.isEmpty()) {
      throw new IOException(found.isEmpty() ? "There is no APK in this file." : "The main APK is missing. Pick it together with its splits.");
    }
    // Splits for another processor would only get in the way: Android takes the first kind of library that it knows.
    boolean arm64 = false;
    List<File> splits = new ArrayList<>();
    for (File f : found) {
      if (f != apks.get(0)) {
        GameFiles g = GameFiles.read(Collections.singletonList(f));
        if (g.abi == null) {
          continue;                                                       // only x86 libraries
        }
        splits.add(f);
        arm64 |= g.hasLibraries && g.abi.equals("arm64-v8a");
      }
    }
    for (File f : splits) {
      GameFiles g = GameFiles.read(Collections.singletonList(f));
      if (!(arm64 && g.hasLibraries && !g.abi.equals("arm64-v8a"))) {
        apks.add(f);
      }
    }
    return apks;
  }
}
