package remixplus.mobile.app;

import java.io.BufferedOutputStream;
import java.io.ByteArrayOutputStream;
import java.io.Closeable;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.zip.CRC32;
import java.util.zip.Deflater;

/** Copies an APK entry by entry without unpacking it, with some files replaced or added, the old signature left out and stored files aligned. */
final class ZipEditor implements Closeable {
  private static final int LOCAL = 0x04034b50, CENTRAL = 0x02014b50, END = 0x06054b50, ALIGNMENT_FIELD = 0xd935;

  private static final class Entry {
    byte[] name;
    int method, flags, time, crc, packed, size, external;
    long at;
  }

  private final RandomAccessFile in;
  private final List<Entry> entries = new ArrayList<>();

  ZipEditor(File apk) throws IOException {
    in = new RandomAccessFile(apk, "r");
    long length = in.length();
    int tail = (int) Math.min(length, 22 + 0xffff);
    byte[] b = read(length - tail, tail);
    ByteBuffer t = wrap(b);
    int end = tail - 22;
    while (end >= 0 && t.getInt(end) != END) {
      end--;
    }
    if (end < 0) {
      throw new IOException("not an APK: " + apk.getName());
    }
    int count = t.getShort(end + 10) & 0xffff;
    long start = t.getInt(end + 16) & 0xffffffffL;
    if (count == 0xffff || start == 0xffffffffL) {
      throw new IOException("APKs over 4 GB are not supported");
    }
    ByteBuffer c = wrap(read(start, t.getInt(end + 12)));
    for (int i = 0, p = 0; i < count; i++) {
      if (c.getInt(p) != CENTRAL) {
        throw new IOException("damaged APK: " + apk.getName());
      }
      Entry e = new Entry();
      e.flags = c.getShort(p + 8) & 0xffff;
      e.method = c.getShort(p + 10) & 0xffff;
      e.time = c.getInt(p + 12);
      e.crc = c.getInt(p + 16);
      e.packed = c.getInt(p + 20);
      e.size = c.getInt(p + 24);
      e.external = c.getInt(p + 38);
      e.name = new byte[c.getShort(p + 28) & 0xffff];
      System.arraycopy(c.array(), p + 46, e.name, 0, e.name.length);
      long header = c.getInt(p + 42) & 0xffffffffL;
      ByteBuffer l = wrap(read(header, 30));
      e.at = header + 30 + (l.getShort(26) & 0xffff) + (l.getShort(28) & 0xffff);
      entries.add(e);
      p += 46 + e.name.length + (c.getShort(p + 30) & 0xffff) + (c.getShort(p + 32) & 0xffff);
    }
  }

  private static ByteBuffer wrap(byte[] b) {
    return ByteBuffer.wrap(b).order(ByteOrder.LITTLE_ENDIAN);
  }

  private byte[] read(long at, int size) throws IOException {
    byte[] b = new byte[size];
    in.seek(at);
    in.readFully(b);
    return b;
  }

  private static String name(Entry e) {
    return new String(e.name, StandardCharsets.UTF_8);
  }

  private static boolean isSignature(String name) {
    if (!name.startsWith("META-INF/") || name.indexOf('/', 9) >= 0) {
      return false;
    }
    String n = name.toUpperCase(java.util.Locale.ROOT);
    return n.equals("META-INF/MANIFEST.MF") || n.endsWith(".SF") || n.endsWith(".RSA") || n.endsWith(".DSA") || n.endsWith(".EC");
  }

  /** A new or replaced file. Libraries are stored unpacked, which works whether or not the game has Android extract them. */
  void write(File target, Map<String, byte[]> files) throws IOException {
    try (OutputStream out = new BufferedOutputStream(new FileOutputStream(target), 1 << 18)) {
      ByteArrayOutputStream central = new ByteArrayOutputStream();
      long at = 0;
      int count = 0;
      byte[] copy = new byte[1 << 18];
      for (Entry e : entries) {
        String name = name(e);
        if (files.containsKey(name) || isSignature(name) || name.equals("stamp-cert-sha256")) {
          continue;
        }
        at += header(out, central, e, at, name);
        in.seek(e.at);
        for (long left = e.packed & 0xffffffffL; left > 0;) {
          int n = in.read(copy, 0, (int) Math.min(copy.length, left));
          if (n < 0) {
            throw new IOException("the APK ends early");
          }
          out.write(copy, 0, n);
          left -= n;
          at += n;
        }
        count++;
      }
      for (Map.Entry<String, byte[]> f : files.entrySet()) {
        Entry e = new Entry();
        byte[] data = f.getValue();
        CRC32 crc = new CRC32();
        crc.update(data);
        e.name = f.getKey().getBytes(StandardCharsets.UTF_8);
        e.crc = (int) crc.getValue();
        e.size = data.length;
        e.time = 0x00210000;                              // 1 January 1980, as Android's own tools write
        if (!f.getKey().endsWith(".so")) {
          e.method = 8;
          data = deflate(data);
        }
        e.packed = data.length;
        at += header(out, central, e, at, f.getKey());
        out.write(data);
        at += data.length;
        count++;
      }
      if (at + central.size() > 0xfffffffeL || count > 0xfffe) {
        throw new IOException("the patched APK would be too large");
      }
      central.writeTo(out);
      out.write(ByteBuffer.allocate(22).order(ByteOrder.LITTLE_ENDIAN).putInt(END).putInt(0).putShort((short) count).putShort((short) count).putInt(central.size()).putInt((int) at).putShort((short) 0).array());
    }
  }

  private static byte[] deflate(byte[] data) {
    Deflater d = new Deflater(9, true);
    d.setInput(data);
    d.finish();
    ByteArrayOutputStream o = new ByteArrayOutputStream();
    byte[] b = new byte[1 << 16];
    while (!d.finished()) {
      o.write(b, 0, d.deflate(b));
    }
    d.end();
    return o.toByteArray();
  }

  /** Writes the entry's two headers and returns the size of the local one. */
  private static int header(OutputStream out, ByteArrayOutputStream central, Entry e, long at, String name) throws IOException {
    int alignment = e.method != 0 ? 1 : name.endsWith(".so") ? 16384 : 4;
    int extra = 0;
    if (alignment > 1) {
      long data = at + 30 + e.name.length + 6;
      extra = 6 + (int) ((alignment - data % alignment) % alignment);
    }
    int flags = e.flags & ~8;                             // sizes are known, so no descriptor follows the data
    ByteBuffer l = ByteBuffer.allocate(30 + e.name.length + extra).order(ByteOrder.LITTLE_ENDIAN);
    l.putInt(LOCAL).putShort((short) 20).putShort((short) flags).putShort((short) e.method).putInt(e.time).putInt(e.crc).putInt(e.packed).putInt(e.size).putShort((short) e.name.length).putShort((short) extra).put(e.name);
    if (extra > 0) {
      l.putShort((short) ALIGNMENT_FIELD).putShort((short) (extra - 4)).putShort((short) alignment);
    }
    out.write(l.array());
    ByteBuffer c = ByteBuffer.allocate(46 + e.name.length).order(ByteOrder.LITTLE_ENDIAN);
    c.putInt(CENTRAL).putShort((short) 20).putShort((short) 20).putShort((short) flags).putShort((short) e.method).putInt(e.time).putInt(e.crc).putInt(e.packed).putInt(e.size).putShort((short) e.name.length).putShort((short) 0).putShort((short) 0).putShort((short) 0).putShort((short) 0).putInt(e.external).putInt((int) at).put(e.name);
    central.write(c.array());
    return l.capacity();
  }

  @Override public void close() throws IOException {
    in.close();
  }
}
