package remixplus.mobile.app;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.security.PrivateKey;
import java.security.Signature;
import java.security.cert.X509Certificate;

/**
 * Signs an APK in place with APK Signature Scheme v2, which every Android version from 7 on accepts.
 * The format is described at source.android.com/docs/security/features/apksigning/v2.
 */
final class ApkSignature {
  private static final int SCHEME_V2 = 0x7109871a, ECDSA_SHA256 = 0x0201, CHUNK = 1 << 20;

  private ApkSignature() { }

  /** The key must be an EC key. The APK must come from ZipEditor, which writes no comment and no older signature. */
  static void sign(File apk, PrivateKey key, X509Certificate certificate) throws Exception {
    try (RandomAccessFile f = new RandomAccessFile(apk, "rw")) {
      byte[] end = new byte[22];
      f.seek(f.length() - end.length);
      f.readFully(end);
      ByteBuffer e = ByteBuffer.wrap(end).order(ByteOrder.LITTLE_ENDIAN);
      long directoryAt = e.getInt(16) & 0xffffffffL;
      byte[] directory = new byte[e.getInt(12)];
      f.seek(directoryAt);
      f.readFully(directory);

      // The digest covers the end record as if the signature were not there, which is how it reads now.
      byte[] digest = digest(f, directoryAt, directory, end);
      byte[] signed = join(packed(packed(number(ECDSA_SHA256), packed(digest))), packed(packed(certificate.getEncoded())), packed());
      Signature s = Signature.getInstance("SHA256withECDSA");
      s.initSign(key);
      s.update(signed);
      byte[] signer = join(packed(signed), packed(packed(number(ECDSA_SHA256), packed(s.sign()))), packed(certificate.getPublicKey().getEncoded()));
      byte[] value = packed(packed(signer));

      long pair = 4 + value.length;
      long size = 8 + pair + 8 + 16;
      ByteBuffer block = ByteBuffer.allocate((int) size + 8).order(ByteOrder.LITTLE_ENDIAN);
      block.putLong(size).putLong(pair).putInt(SCHEME_V2).put(value).putLong(size).put("APK Sig Block 42".getBytes(StandardCharsets.US_ASCII));
      if (directoryAt + block.capacity() + directory.length > 0xfffffffeL) {
        throw new IOException("the patched APK would be too large");
      }
      e.putInt(16, (int) (directoryAt + block.capacity()));
      f.seek(directoryAt);
      f.write(block.array());
      f.write(directory);
      f.write(end);
      f.setLength(f.getFilePointer());
      f.getFD().sync();
    }
  }

  private static byte[] digest(RandomAccessFile f, long length, byte[] directory, byte[] end) throws Exception {
    ByteArrayOutputStream chunks = new ByteArrayOutputStream();
    MessageDigest sha = MessageDigest.getInstance("SHA-256");
    byte[] b = new byte[CHUNK];
    int count = 0;
    f.seek(0);
    for (long left = length; left > 0;) {
      int n = (int) Math.min(CHUNK, left);
      f.readFully(b, 0, n);
      chunk(sha, b, 0, n, chunks);
      left -= n;
      count++;
    }
    for (byte[] part : new byte[][] { directory, end }) {
      for (int at = 0; at < part.length; at += CHUNK) {
        chunk(sha, part, at, Math.min(CHUNK, part.length - at), chunks);
        count++;
      }
    }
    sha.update((byte) 0x5a);
    sha.update(number(count));
    return sha.digest(chunks.toByteArray());
  }

  private static void chunk(MessageDigest sha, byte[] b, int at, int n, ByteArrayOutputStream out) {
    sha.update((byte) 0xa5);
    sha.update(number(n));
    sha.update(b, at, n);
    byte[] d = sha.digest();
    out.write(d, 0, d.length);
  }

  private static byte[] number(int v) {
    return ByteBuffer.allocate(4).order(ByteOrder.LITTLE_ENDIAN).putInt(v).array();
  }

  private static byte[] join(byte[]... parts) {
    ByteArrayOutputStream o = new ByteArrayOutputStream();
    for (byte[] p : parts) {
      o.write(p, 0, p.length);
    }
    return o.toByteArray();
  }

  /** The parts after their total length. */
  private static byte[] packed(byte[]... parts) {
    byte[] all = join(parts);
    return join(number(all.length), all);
  }
}
