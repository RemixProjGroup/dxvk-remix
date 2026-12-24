package dalvik.system;
/** Checks the bytes are a dex file, then uses the same class from the class path, since a desktop JVM cannot run dex. */
public final class InMemoryDexClassLoader extends ClassLoader { public InMemoryDexClassLoader(java.nio.ByteBuffer b, ClassLoader parent) { super(parent); byte[] m = new byte[4]; b.get(m); if (!new String(m).equals("dex\n")) throw new IllegalArgumentException("not dex"); } }
