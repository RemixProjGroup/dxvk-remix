package android.content.pm;
import java.io.*;
import java.util.*;
public class PackageInstaller {
  public static final String EXTRA_STATUS = "status", EXTRA_STATUS_MESSAGE = "text"; public static final int STATUS_PENDING_USER_ACTION = -1, STATUS_SUCCESS = 0, STATUS_FAILURE = 1; public String failWith; public int sessions; public Session last;
  public static class SessionParams { public static final int MODE_FULL_INSTALL = 1; String name; public SessionParams(int m) { } public void setAppPackageName(String n) { name = n; } }
  private SessionParams params; public int createSession(SessionParams p) { params = p; return ++sessions; } public Session openSession(int id) { return last = new Session(params.name); } public void abandonSession(int id) { }
  public class Session implements Closeable { public final String name; public final Map<String, ByteArrayOutputStream> files = new LinkedHashMap<>(); public android.app.PendingIntent answer; Session(String n) { name = n; } public OutputStream openWrite(String n, long o, long l) { ByteArrayOutputStream b = new ByteArrayOutputStream(); files.put(n, b); return b; } public void fsync(OutputStream o) { } public void commit(android.content.IntentSender s) { answer = s.p; } public void close() { }
    void send(int status, String text, android.content.Intent ask) { try { android.content.Intent i = answer.intent; i.extras.put(EXTRA_STATUS, status); i.extras.put(EXTRA_STATUS_MESSAGE, text); i.extras.put(android.content.Intent.EXTRA_INTENT, ask); ((android.content.BroadcastReceiver) i.target.getDeclaredConstructor().newInstance()).onReceive(new android.content.Context(), i); } catch (ReflectiveOperationException e) { throw new RuntimeException(e); } }
    public void ask() { send(STATUS_PENDING_USER_ACTION, null, new android.content.Intent("confirm")); }
    /** Whether this app signed it: the certificate is inside. */
    static boolean ours(byte[] apk) { try { return new String(apk, "ISO-8859-1").contains(new String(new remixplus.mobile.app.KeysPeek().certificate(), "ISO-8859-1")); } catch (Exception e) { throw new RuntimeException(e); } }
    /** The person said yes. Android refuses an app that is installed with another signature. */
    public void allow(File folder) throws IOException { if (failWith != null) { send(STATUS_FAILURE, failWith, null); return; } if (PackageManager.ONE.all.containsKey(name) && !(ours(java.nio.file.Files.readAllBytes(new File(PackageManager.ONE.all.get(name).applicationInfo.publicSourceDir).toPath())) && ours(files.get("base.apk").toByteArray()))) { send(STATUS_FAILURE, "INSTALL_FAILED_UPDATE_INCOMPATIBLE", null); return; }
      folder.mkdirs(); List<File> f = new ArrayList<>(); for (Map.Entry<String, ByteArrayOutputStream> e : files.entrySet()) { File o = new File(folder, e.getKey()); try (FileOutputStream s = new FileOutputStream(o)) { e.getValue().writeTo(s); } f.add(o); } PackageManager.ONE.put(name, "Maze", 0, 0, f.toArray(new File[0])); send(STATUS_SUCCESS, null, null); } }
}
