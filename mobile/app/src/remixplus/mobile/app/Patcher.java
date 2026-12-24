package remixplus.mobile.app;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.security.PrivateKey;
import java.security.cert.X509Certificate;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/** Makes a copy of a game with the wrapper inside. The first APK is the base. Every APK of a game must carry the same signature, so all of them are signed again. */
public final class Patcher {
  public interface Progress {
    void at(int percent);
  }

  private Patcher() { }

  public static List<File> patch(List<File> apks, File folder, byte[] library, PrivateKey key, X509Certificate certificate, Progress progress) throws Exception {
    GameFiles game = GameFiles.read(apks);
    if (game.abi == null) {
      throw new IOException("This game has no ARM version.");
    }
    if (game.hasWrapper) {
      throw new IOException("This game already has Remix Plus.");
    }
    if (!folder.isDirectory() && !folder.mkdirs()) {
      throw new IOException("Could not create " + folder);
    }
    long total = 1;
    long done = 0;
    for (File apk : apks) {
      total += apk.length();
    }
    List<File> out = new ArrayList<>();
    for (int i = 0; i < apks.size(); i++) {
      File apk = apks.get(i);
      Map<String, byte[]> files = new HashMap<>();
      if (i == 0) {
        files.put("AndroidManifest.xml", ManifestEditor.allowLayers(readFile(apk, "AndroidManifest.xml")));
      }
      if (i == game.libraryApk) {
        files.put("lib/" + game.abi + "/" + GameFiles.LIBRARY, library);
      }
      File target = new File(folder, i == 0 ? "base.apk" : "split_" + i + ".apk");
      try (ZipEditor zip = new ZipEditor(apk)) {
        zip.write(target, files);
      }
      progress.at((int) (100 * (done + apk.length() / 2) / total));
      ApkSignature.sign(target, key, certificate);
      done += apk.length();
      progress.at((int) (100 * done / total));
      out.add(target);
    }
    return out;
  }

  static byte[] readFile(File apk, String name) throws IOException {
    try (ZipFile zip = new ZipFile(apk)) {
      ZipEntry e = zip.getEntry(name);
      if (e == null) {
        throw new IOException(apk.getName() + " has no " + name);
      }
      return readAll(zip.getInputStream(e));
    }
  }

  static byte[] readAll(InputStream in) throws IOException {
    try (InputStream i = in) {
      ByteArrayOutputStream o = new ByteArrayOutputStream();
      byte[] b = new byte[1 << 16];
      for (int n; (n = i.read(b)) > 0;) {
        o.write(b, 0, n);
      }
      return o.toByteArray();
    }
  }
}
