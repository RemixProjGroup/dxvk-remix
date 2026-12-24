package remixplus.mobile.app;
/** A key from a file, since a PC has no Android key store. */
final class Keys { static java.io.File file; final java.security.PrivateKey key; final java.security.cert.X509Certificate certificate;
  Keys() throws Exception { java.security.KeyStore k = java.security.KeyStore.getInstance("PKCS12"); k.load(new java.io.FileInputStream(file), "123456".toCharArray()); key = (java.security.PrivateKey) k.getKey("k", "123456".toCharArray()); certificate = (java.security.cert.X509Certificate) k.getCertificate("k"); } }
