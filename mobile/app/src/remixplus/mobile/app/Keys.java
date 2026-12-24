package remixplus.mobile.app;

import android.security.keystore.KeyGenParameterSpec;
import android.security.keystore.KeyProperties;

import java.math.BigInteger;
import java.security.KeyPairGenerator;
import java.security.KeyStore;
import java.security.PrivateKey;
import java.security.cert.X509Certificate;
import java.security.spec.ECGenParameterSpec;
import java.util.Date;
import javax.security.auth.x500.X500Principal;

/** The key that signs patched games. It is made on this phone, stays in the phone's key store and never leaves it. */
final class Keys {
  private static final String ALIAS = "patched-games";

  final PrivateKey key;
  final X509Certificate certificate;

  Keys() throws Exception {
    KeyStore store = KeyStore.getInstance("AndroidKeyStore");
    store.load(null);
    if (!store.containsAlias(ALIAS)) {
      KeyPairGenerator g = KeyPairGenerator.getInstance(KeyProperties.KEY_ALGORITHM_EC, "AndroidKeyStore");
      g.initialize(new KeyGenParameterSpec.Builder(ALIAS, KeyProperties.PURPOSE_SIGN).setAlgorithmParameterSpec(new ECGenParameterSpec("secp256r1")).setDigests(KeyProperties.DIGEST_SHA256, KeyProperties.DIGEST_SHA512)
          .setCertificateSubject(new X500Principal("CN=Remix Plus Mobile")).setCertificateSerialNumber(BigInteger.ONE).setCertificateNotBefore(new Date(0)).setCertificateNotAfter(new Date(4102444800000L)).build());
      g.generateKeyPair();
    }
    key = (PrivateKey) store.getKey(ALIAS, null);
    certificate = (X509Certificate) store.getCertificate(ALIAS);
  }
}
