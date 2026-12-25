package remixplus.mobile.app;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;

/**
 * Adds the flag that lets Android load a graphics layer into an app, com.android.graphics.injectLayers.enable, to a compiled AndroidManifest.xml.
 * Nothing else in the manifest changes.
 */
public final class ManifestEditor {
  static final String FLAG = "com.android.graphics.injectLayers.enable";
  private static final int STRINGS = 0x0001, RESOURCE_MAP = 0x0180, START = 0x0102, END = 0x0103, NAMESPACE_START = 0x0100, NAMESPACE_END = 0x0101, TEXT = 0x0104;
  private static final int ATTR_NAME = 0x01010003, ATTR_VALUE = 0x01010024, TYPE_STRING = 3, TYPE_BOOLEAN = 0x12;
  private static final String ANDROID = "http://schemas.android.com/apk/res/android";

  private final List<String> strings = new ArrayList<>();
  private final List<Integer> resources = new ArrayList<>();
  private final List<byte[]> nodes = new ArrayList<>();

  private ManifestEditor() { }

  public static byte[] allowLayers(byte[] manifest) throws IOException {
    ManifestEditor m = new ManifestEditor();
    m.read(manifest);
    m.addFlag();
    return m.write();
  }

  /** The package that the manifest names. */
  public static String packageName(byte[] manifest) throws IOException {
    return rootAttribute(manifest, "package");
  }

  /** The name of a split, or null for a base APK. */
  public static String splitName(byte[] manifest) throws IOException {
    return rootAttribute(manifest, "split");
  }

  private static String rootAttribute(byte[] manifest, String name) throws IOException {
    ManifestEditor m = new ManifestEditor();
    m.read(manifest);
    for (byte[] n : m.nodes) {
      ByteBuffer b = wrap(n);
      if (b.getShort(0) != START || !"manifest".equals(m.strings.get(b.getInt(20)))) {
        continue;
      }
      int first = 16 + (b.getShort(24) & 0xffff);
      for (int k = 0; k < (b.getShort(28) & 0xffff); k++) {
        int a = first + k * (b.getShort(26) & 0xffff);
        if (name.equals(m.strings.get(b.getInt(a + 4))) && b.getInt(a + 8) >= 0) {
          return m.strings.get(b.getInt(a + 8));
        }
      }
      return null;
    }
    throw new IOException("the manifest names no app");
  }

  private static ByteBuffer wrap(byte[] b) {
    return ByteBuffer.wrap(b).order(ByteOrder.LITTLE_ENDIAN);
  }

  private void read(byte[] data) throws IOException {
    ByteBuffer b = wrap(data);
    if (data.length < 8 || b.getShort(0) != 0x0003) {
      throw new IOException("not a compiled manifest");
    }
    for (int at = b.getShort(2); at + 8 <= data.length;) {
      int type = b.getShort(at) & 0xffff;
      int size = b.getInt(at + 4);
      if (size < 8 || at + size > data.length) {
        throw new IOException("damaged manifest");
      }
      if (type == STRINGS) {
        readStrings(b, at);
      } else if (type == RESOURCE_MAP) {
        for (int i = at + 8; i < at + size; i += 4) {
          resources.add(b.getInt(i));
        }
      } else {
        byte[] node = new byte[size];
        System.arraycopy(data, at, node, 0, size);
        nodes.add(node);
      }
      at += size;
    }
  }

  private void readStrings(ByteBuffer b, int at) {
    int header = b.getShort(at + 2) & 0xffff;
    int count = b.getInt(at + 8);
    boolean utf8 = (b.getInt(at + 16) & 0x100) != 0;
    int start = at + b.getInt(at + 20);
    for (int i = 0; i < count; i++) {
      int p = start + b.getInt(at + header + i * 4);
      if (utf8) {
        p += (b.get(p) & 0x80) != 0 ? 2 : 1;
        int n = b.get(p++) & 0xff;
        if ((n & 0x80) != 0) {
          n = (n & 0x7f) << 8 | (b.get(p++) & 0xff);
        }
        strings.add(new String(b.array(), p, n, StandardCharsets.UTF_8));
      } else {
        int n = b.getShort(p) & 0xffff;
        p += 2;
        if ((n & 0x8000) != 0) {
          n = (n & 0x7fff) << 16 | (b.getShort(p) & 0xffff);
          p += 2;
        }
        strings.add(new String(b.array(), p, n * 2, StandardCharsets.UTF_16LE));
      }
    }
  }

  private int text(String s) {
    int i = strings.indexOf(s);
    // The first strings are attribute names with a resource id. A plain string must not reuse one of those slots by accident.
    if (i >= 0) {
      return i;
    }
    strings.add(s);
    return strings.size() - 1;
  }

  /** Attribute names with a resource id have to stay in front of all other strings, so a missing one moves the rest up by one. */
  private int attribute(int resource, String name) {
    int i = resources.indexOf(resource);
    if (i >= 0) {
      return i;
    }
    int at = resources.size();
    resources.add(resource);
    strings.add(at, name);
    for (byte[] n : nodes) {
      shift(n, at);
    }
    return at;
  }

  private static void shift(byte[] node, int from) {
    ByteBuffer b = wrap(node);
    int type = b.getShort(0) & 0xffff;
    bump(b, 12, from);                                    // comment
    if (type == NAMESPACE_START || type == NAMESPACE_END || type == START || type == END) {
      bump(b, 16, from);
      bump(b, 20, from);
    } else if (type == TEXT) {
      bump(b, 16, from);
      if ((b.get(23) & 0xff) == TYPE_STRING) {
        bump(b, 24, from);
      }
    }
    if (type == START) {
      int first = 16 + (b.getShort(24) & 0xffff);
      int size = b.getShort(26) & 0xffff;
      int count = b.getShort(28) & 0xffff;
      for (int i = 0; i < count; i++) {
        int a = first + i * size;
        bump(b, a, from);
        bump(b, a + 4, from);
        bump(b, a + 8, from);
        if ((b.get(a + 15) & 0xff) == TYPE_STRING) {
          bump(b, a + 16, from);
        }
      }
    }
  }

  private static void bump(ByteBuffer b, int at, int from) {
    int v = b.getInt(at);
    if (v >= from) {                                      // -1 means none
      b.putInt(at, v + 1);
    }
  }

  private void addFlag() throws IOException {
    int name = attribute(ATTR_NAME, "name");
    int value = attribute(ATTR_VALUE, "value");
    int android = text(ANDROID);
    int element = text("meta-data");
    int flag = text(FLAG);
    int at = -1;
    for (int i = 0; i < nodes.size() && at < 0; i++) {
      ByteBuffer b = wrap(nodes.get(i));
      if (b.getShort(0) == START && "application".equals(strings.get(b.getInt(20)))) {
        at = i + 1;
      }
    }
    if (at < 0) {
      throw new IOException("the manifest has no application");
    }
    removeOld(name, flag);
    int line = wrap(nodes.get(at - 1)).getInt(8);

    ByteBuffer start = ByteBuffer.allocate(36 + 2 * 20).order(ByteOrder.LITTLE_ENDIAN);
    start.putShort((short) START).putShort((short) 16).putInt(start.capacity()).putInt(line).putInt(-1);
    start.putInt(-1).putInt(element).putShort((short) 20).putShort((short) 20).putShort((short) 2).putShort((short) 0).putShort((short) 0).putShort((short) 0);
    start.putInt(android).putInt(name).putInt(flag).putShort((short) 8).put((byte) 0).put((byte) TYPE_STRING).putInt(flag);
    start.putInt(android).putInt(value).putInt(-1).putShort((short) 8).put((byte) 0).put((byte) TYPE_BOOLEAN).putInt(-1);
    ByteBuffer end = ByteBuffer.allocate(24).order(ByteOrder.LITTLE_ENDIAN);
    end.putShort((short) END).putShort((short) 16).putInt(24).putInt(line).putInt(-1).putInt(-1).putInt(element);
    nodes.add(at, start.array());
    nodes.add(at + 1, end.array());
  }

  /** Drops an existing flag, which may say false. */
  private void removeOld(int name, int flag) {
    for (int i = 0; i < nodes.size(); i++) {
      ByteBuffer b = wrap(nodes.get(i));
      if (b.getShort(0) != START || !"meta-data".equals(strings.get(b.getInt(20)))) {
        continue;
      }
      int first = 16 + (b.getShort(24) & 0xffff);
      for (int k = 0; k < (b.getShort(28) & 0xffff); k++) {
        int a = first + k * (b.getShort(26) & 0xffff);
        if (b.getInt(a + 4) == name && b.getInt(a + 8) == flag) {
          nodes.remove(i);
          nodes.remove(i);
          i--;
          break;
        }
      }
    }
  }

  private byte[] write() throws IOException {
    ByteArrayOutputStream text = new ByteArrayOutputStream();
    ByteBuffer offsets = ByteBuffer.allocate(strings.size() * 4).order(ByteOrder.LITTLE_ENDIAN);
    for (String s : strings) {
      offsets.putInt(text.size());
      int n = s.length();
      ByteBuffer head = ByteBuffer.allocate(4).order(ByteOrder.LITTLE_ENDIAN);
      if (n > 0x7fff) {
        head.putShort((short) (0x8000 | n >> 16));
      }
      head.putShort((short) n);
      text.write(head.array(), 0, head.position());
      text.write(s.getBytes(StandardCharsets.UTF_16LE));
      text.write(new byte[2]);
    }
    while (text.size() % 4 != 0) {
      text.write(0);
    }
    int stringSize = 28 + offsets.capacity() + text.size();
    int mapSize = 8 + resources.size() * 4;
    int total = 8 + stringSize + mapSize;
    for (byte[] n : nodes) {
      total += n.length;
    }
    ByteBuffer out = ByteBuffer.allocate(total).order(ByteOrder.LITTLE_ENDIAN);
    out.putShort((short) 0x0003).putShort((short) 8).putInt(total);
    out.putShort((short) STRINGS).putShort((short) 28).putInt(stringSize).putInt(strings.size()).putInt(0).putInt(0).putInt(28 + offsets.capacity()).putInt(0);
    out.put(offsets.array()).put(text.toByteArray());
    out.putShort((short) RESOURCE_MAP).putShort((short) 8).putInt(mapSize);
    for (int r : resources) {
      out.putInt(r);
    }
    for (byte[] n : nodes) {
      out.put(n);
    }
    return out.array();
  }
}
