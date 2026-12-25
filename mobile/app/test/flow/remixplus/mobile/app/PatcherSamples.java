package remixplus.mobile.app;
import java.io.*;
import java.util.zip.*;
class PatcherSamples { static File zip(File f, String... entries) throws IOException { try (ZipOutputStream z = new ZipOutputStream(new FileOutputStream(f))) { for (String e : entries) { String[] p = e.split("=", 2); z.putNextEntry(new ZipEntry(p[0])); z.write((p.length > 1 ? p[1] : "x").getBytes("UTF-8")); } } return f; }   /** Pairs of a name and a file, or null for an empty entry. */
  static void bundle(File out, Object... pairs) throws IOException {
    try (java.util.zip.ZipOutputStream z = new java.util.zip.ZipOutputStream(new FileOutputStream(out))) {
      for (int i = 0; i < pairs.length; i += 2) { z.putNextEntry(new java.util.zip.ZipEntry((String) pairs[i])); if (pairs[i + 1] != null) { z.write(java.nio.file.Files.readAllBytes(((File) pairs[i + 1]).toPath())); } }
    }
  }
}
