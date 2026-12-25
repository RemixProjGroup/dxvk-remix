package remixplus.mobile.app;

import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageInfo;
import android.content.pm.PackageInstaller;

import org.json.JSONException;
import org.json.JSONObject;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.List;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/**
 * Replaces a game with its patched copy, or puts the original back.
 * Android does not update an app to one with another signature, so the installed one has to go first. The task is written down before that,
 * so that it can be finished or undone after this app was closed in between.
 */
final class Installer {
  static final String ACTION_STATUS = "remixplus.mobile.app.INSTALL_STATUS";
  static final int MUTABLE = 0x02000000;

  private final Context context;
  private final Games games;
  private final SharedPreferences store;

  Installer(Context context, Games games) {
    this.context = context;
    this.games = games;
    store = context.getSharedPreferences("task", Context.MODE_PRIVATE);
  }

  /** Null, or package, name, restore (true puts the original back) and step (uninstall or install). With update, the game stays installed. */
  JSONObject task() {
    try {
      String s = store.getString("task", null);
      return s == null ? null : new JSONObject(s);
    } catch (JSONException e) {
      return null;
    }
  }

  void setTask(JSONObject task) {
    store.edit().putString("task", task == null ? null : task.toString()).commit();
  }

  File originals(String packageName) {
    return new File(context.getFilesDir(), "originals/" + packageName);
  }

  File patched(String packageName) {
    return new File(context.getFilesDir(), "patched/" + packageName);
  }

  boolean hasOriginal(String packageName) {
    return new File(originals(packageName), "base.apk").isFile();
  }

  /** Copies the original, makes the patched copy and leaves a task that waits for the original to be uninstalled. */
  void prepare(String packageName, Patcher.Progress progress) throws Exception {
    PackageInfo p = games.info(packageName);
    if (p == null) {
      throw new IOException("The game is no longer installed.");
    }
    make(games.inspect(p), Games.apks(p.applicationInfo), progress);   // read again, whatever the list showed
  }

  /** The same for picked files. When the game is installed, the installed one has to go first, unless this app made it. */
  void prepareFiles(List<File> files, Patcher.Progress progress) throws Exception {
    JSONObject g = games.inspectFiles(files);
    PackageInfo installed = games.info(g.getString("package"));
    boolean ours = installed != null && GameFiles.read(Games.apks(installed.applicationInfo)).hasWrapper;
    make(g, files, progress);
    setTask(task().put("file", true).put("update", ours).put("step", installed == null || ours ? "install" : "uninstall"));
  }

  private void make(JSONObject g, List<File> source, final Patcher.Progress progress) throws Exception {
    String packageName = g.getString("package");
    if (!g.getString("status").equals("ready")) {
      throw new IOException(g.getJSONArray("findings").length() > 0 ? "This game has anti-cheat or tamper protection." : g.getString("reason"));
    }
    long bytes = 0;
    for (File f : source) {
      bytes += f.length();
    }
    long needed = bytes * 3 + (200L << 20);               // the original, the patched copy and the installation
    if (context.getFilesDir().getUsableSpace() < needed) {
      throw new IOException("Not enough free space. This needs about " + (needed >> 20) + " MB for a moment.");
    }
    File originals = originals(packageName);
    File patched = patched(packageName);
    delete(originals);
    delete(patched);
    try {
      copyAll(source, originals, bytes, progress);
      byte[] library = library(GameFiles.read(source).wrapperAbi);
      Keys keys = new Keys();
      List<File> made = Patcher.patch(source, patched, library, keys.key, keys.certificate, new Patcher.Progress() {
        @Override public void at(int percent) {
          progress.at(20 + percent * 80 / 100);
        }
      });
      PackageInfo check = context.getPackageManager().getPackageArchiveInfo(made.get(0).getPath(), 0);
      if (check == null || !check.packageName.equals(packageName)) {
        throw new IOException("Android cannot read the patched copy, so nothing was changed.");
      }
    } catch (Exception e) {
      delete(originals);
      delete(patched);
      throw e;
    }
    setTask(new JSONObject().put("package", packageName).put("name", g.getString("name")).put("restore", false).put("step", "uninstall"));
  }

  /** Makes the patched copy again from the stored original. Its signature is the same, so Android updates the game and keeps its data. */
  void prepareUpdate(String packageName, String name, Patcher.Progress progress) throws Exception {
    if (!hasOriginal(packageName)) {
      throw new IOException("The original is not stored in this app, so this copy cannot be updated.");
    }
    List<File> source = files(originals(packageName));
    File patched = patched(packageName);
    delete(patched);
    Keys keys = new Keys();
    try {
      Patcher.patch(source, patched, library(GameFiles.read(source).wrapperAbi), keys.key, keys.certificate, progress);
    } catch (Exception e) {
      delete(patched);
      throw e;
    }
    setTask(new JSONObject().put("package", packageName).put("name", name).put("restore", false).put("update", true).put("step", "install"));
  }

  /** Whether this build of the wrapper is the one in this app. */
  boolean isCurrent(long wrapperCrc) {
    try (ZipFile zip = new ZipFile(context.getApplicationInfo().sourceDir)) {
      for (String abi : new String[] { "arm64-v8a", "armeabi-v7a" }) {
        ZipEntry e = zip.getEntry("lib/" + abi + "/" + GameFiles.LIBRARY);
        if (e != null && e.getCrc() == wrapperCrc) {
          return true;
        }
      }
    } catch (IOException e) {
      return true;                                        // nothing to offer
    }
    return false;
  }

  private static List<File> files(File folder) {
    List<File> files = new ArrayList<>();
    files.add(new File(folder, "base.apk"));
    for (int i = 1; new File(folder, "split_" + i + ".apk").isFile(); i++) {
      files.add(new File(folder, "split_" + i + ".apk"));
    }
    return files;
  }

  void prepareRestore(String packageName, String name) throws JSONException, IOException {
    if (!hasOriginal(packageName)) {
      throw new IOException("The original is not stored in this app.");
    }
    setTask(new JSONObject().put("package", packageName).put("name", name).put("restore", true).put("step", games.info(packageName) == null ? "install" : "uninstall"));
  }

  /** The game is still installed, so stopping here changes nothing. */
  void cancel() {
    JSONObject t = task();
    if (t != null && (t.optBoolean("update") || t.optBoolean("file"))) {
      String p = t.optString("package");
      delete(patched(p));
      if (t.optBoolean("file") && !t.optBoolean("update")) {
        delete(originals(p));
      }
      setTask(null);
      return;
    }
    if (t != null && t.optString("step").equals("uninstall")) {
      String p = t.optString("package");
      delete(patched(p));
      if (!t.optBoolean("restore")) {
        delete(originals(p));
      }
      setTask(null);
    }
  }

  void install(JSONObject task) throws IOException, JSONException {
    String packageName = task.getString("package");
    List<File> files = files(task.getBoolean("restore") ? originals(packageName) : patched(packageName));
    PackageInstaller installer = context.getPackageManager().getPackageInstaller();
    PackageInstaller.SessionParams params = new PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL);
    params.setAppPackageName(packageName);
    int id = installer.createSession(params);
    try (PackageInstaller.Session session = installer.openSession(id)) {
      for (File f : files) {
        try (InputStream in = new FileInputStream(f); OutputStream out = session.openWrite(f.getName(), 0, f.length())) {
          copy(in, out);
          session.fsync(out);
        }
      }
      Intent status = new Intent(ACTION_STATUS).setClass(context, InstallReceiver.class).putExtra("package", packageName);
      session.commit(PendingIntent.getBroadcast(context, id, status, PendingIntent.FLAG_UPDATE_CURRENT | MUTABLE).getIntentSender());
    } catch (IOException | RuntimeException e) {
      installer.abandonSession(id);
      throw e;
    }
  }

  void finished(JSONObject task) {
    String p = task.optString("package");
    delete(patched(p));
    if (task.optBoolean("restore")) {
      delete(originals(p));
    }
    setTask(null);
  }

  private byte[] library(String abi) throws IOException {
    return Patcher.readFile(new File(context.getApplicationInfo().sourceDir), "lib/" + abi + "/" + GameFiles.LIBRARY);
  }

  private static void copyAll(List<File> from, File folder, long bytes, Patcher.Progress progress) throws IOException {
    if (!folder.mkdirs()) {
      throw new IOException("Could not create a folder for the original.");
    }
    long done = 0;
    for (int i = 0; i < from.size(); i++) {
      File to = new File(folder, i == 0 ? "base.apk" : "split_" + i + ".apk");
      try (InputStream in = new FileInputStream(from.get(i)); FileOutputStream out = new FileOutputStream(to)) {
        copy(in, out);
        out.getFD().sync();
      }
      if (to.length() != from.get(i).length()) {
        throw new IOException("The original could not be copied completely.");
      }
      done += to.length();
      progress.at((int) (20 * done / Math.max(bytes, 1)));
    }
  }

  static void copy(InputStream in, OutputStream out) throws IOException {
    byte[] b = new byte[1 << 18];
    for (int n; (n = in.read(b)) > 0;) {
      out.write(b, 0, n);
    }
  }

  static void delete(File f) {
    File[] inside = f.listFiles();
    if (inside != null) {
      for (File i : inside) {
        delete(i);
      }
    }
    f.delete();
  }
}
