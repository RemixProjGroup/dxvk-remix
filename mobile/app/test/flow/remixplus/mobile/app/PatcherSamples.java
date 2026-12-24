package remixplus.mobile.app;
import java.io.*;
import java.util.zip.*;
class PatcherSamples { static File zip(File f, String... entries) throws IOException { try (ZipOutputStream z = new ZipOutputStream(new FileOutputStream(f))) { for (String e : entries) { String[] p = e.split("=", 2); z.putNextEntry(new ZipEntry(p[0])); z.write((p.length > 1 ? p[1] : "x").getBytes("UTF-8")); } } return f; } }
