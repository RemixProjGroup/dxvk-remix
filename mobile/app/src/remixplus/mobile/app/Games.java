package remixplus.mobile.app;

import android.content.Context;
import android.content.SharedPreferences;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.drawable.Drawable;
import android.os.Build;
import android.util.Base64;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/** Finds the installed games and decides what can be done with each. */
final class Games {
  /** Raise this when the detection changes, so that stored results are made again. */
  private static final int RULES = 3;

  /** These show games that run on another device. */
  private static final List<String> STREAMING = Arrays.asList("com.valvesoftware.steamlink", "com.limelight", "com.nvidia.geforcenow", "com.playstation.remoteplay");
  /** These run Windows games, but download the parts that would show it. */
  private static final List<String> EMULATORS = Arrays.asList("com.winlator", "com.xiaoji.egggame", "gamehub.lite");

  private final Context context;
  private final PackageManager packages;
  private final SharedPreferences cache;

  Games(Context context) {
    this.context = context;
    packages = context.getPackageManager();
    cache = context.getSharedPreferences("games", Context.MODE_PRIVATE);
  }

  interface Found {
    void game(JSONObject game);
  }

  static List<File> apks(ApplicationInfo app) {
    List<File> files = new ArrayList<>();
    files.add(new File(app.publicSourceDir));
    if (app.splitPublicSourceDirs != null) {
      for (String s : app.splitPublicSourceDirs) {
        files.add(new File(s));
      }
    }
    return files;
  }

  void scan(Found found) throws JSONException {
    for (PackageInfo p : packages.getInstalledPackages(0)) {
      ApplicationInfo app = p.applicationInfo;
      if (app == null || app.packageName.equals(context.getPackageName()) || (app.flags & (ApplicationInfo.FLAG_SYSTEM | ApplicationInfo.FLAG_UPDATED_SYSTEM_APP)) != 0) {
        continue;
      }
      JSONObject g = read(p);
      if (g.getBoolean("game")) {
        found.game(g);
      }
    }
  }

  /** The stored result, as long as the game has not changed since. */
  JSONObject read(PackageInfo p) throws JSONException {
    String stamp = RULES + ":" + p.lastUpdateTime + ":" + p.versionName;
    String stored = cache.getString(p.packageName, null);
    if (stored != null) {
      JSONObject g = new JSONObject(stored);
      if (stamp.equals(g.optString("stamp"))) {
        return g;
      }
    }
    JSONObject g = inspect(p);
    g.put("stamp", stamp);
    cache.edit().putString(p.packageName, g.toString()).apply();
    return g;
  }

  /** Reads the game's files. A game that cannot be read is never offered for installing. */
  JSONObject inspect(PackageInfo p) throws JSONException {
    return inspect(p, apks(p.applicationInfo), false);
  }

  /** The same for files that are not installed. Whoever picked them says it is a game. */
  JSONObject inspectFiles(List<File> files) throws JSONException, IOException {
    PackageInfo p = packages.getPackageArchiveInfo(files.get(0).getPath(), 0);
    if (p == null || p.applicationInfo == null) {
      throw new IOException("Android cannot read this APK.");
    }
    p.applicationInfo.sourceDir = p.applicationInfo.publicSourceDir = files.get(0).getPath();   // for its label
    JSONObject g = inspect(p, files, true);
    if (g.getString("status").equals("installed")) {
      g.put("status", "unsupported").put("reason", "This file already has Remix Plus inside. Pick the original.");
    }
    return g;
  }

  private JSONObject inspect(PackageInfo p, List<File> files, boolean picked) throws JSONException {
    ApplicationInfo app = p.applicationInfo;
    JSONObject g = new JSONObject();
    JSONArray findings = new JSONArray();
    long bytes = 0;
    for (File f : files) {
      bytes += f.length();
    }
    g.put("package", p.packageName).put("name", packages.getApplicationLabel(app).toString()).put("version", p.versionName == null ? "" : p.versionName).put("bytes", bytes).put("findings", findings).put("reason", "").put("engine", "");
    boolean game = declaresGame(app);
    try {
      GameFiles own = GameFiles.read(files);
      g.put("engine", own.engine);
      game |= picked || !own.engine.isEmpty();
      g.put("game", game);
      if (!game) {
        return g.put("status", "other");
      }
      if (STREAMING.contains(p.packageName) && !own.hasWrapper) {
        return g.put("status", "unsupported").put("reason", "It streams games from another device.");
      }
      if ((own.emulator || EMULATORS.contains(p.packageName)) && !own.hasWrapper) {
        return g.put("status", "unsupported").put("reason", "It runs games from another system and draws them with Vulkan.");
      }
      for (AntiCheat.Finding f : AntiCheat.scan(p.packageName, files)) {
        findings.put(new JSONObject().put("product", f.product).put("evidence", f.evidence));
      }
      if (own.hasWrapper) {
        return g.put("status", "installed").put("wrapper", own.wrapperCrc);
      }
      if (findings.length() > 0) {
        return g.put("status", "blocked");
      }
      if (own.abi == null) {
        return g.put("status", "unsupported").put("reason", "It has no ARM version.");
      }
      return g.put("status", "ready");
    } catch (Exception e) {
      return g.put("game", game).put("status", "unsupported").put("reason", "Its files could not be checked for anti-cheat, so it stays untouched. (" + e.getMessage() + ")");
    }
  }

  private static boolean declaresGame(ApplicationInfo app) {
    if ((app.flags & 0x02000000) != 0) {                  // FLAG_IS_GAME
      return true;
    }
    try {
      return Build.VERSION.SDK_INT >= 26 && ApplicationInfo.class.getField("category").getInt(app) == 0;   // CATEGORY_GAME
    } catch (ReflectiveOperationException e) {
      return false;
    }
  }

  PackageInfo info(String packageName) {
    try {
      return packages.getPackageInfo(packageName, 0);
    } catch (PackageManager.NameNotFoundException e) {
      return null;
    }
  }

  String icon(String packageName) {
    try {
      Drawable d = packages.getApplicationIcon(packageName);
      Bitmap b = Bitmap.createBitmap(96, 96, Bitmap.Config.ARGB_8888);
      d.setBounds(0, 0, 96, 96);
      d.draw(new Canvas(b));
      ByteArrayOutputStream o = new ByteArrayOutputStream();
      b.compress(Bitmap.CompressFormat.PNG, 100, o);
      b.recycle();
      return "data:image/png;base64," + Base64.encodeToString(o.toByteArray(), Base64.NO_WRAP);
    } catch (PackageManager.NameNotFoundException | RuntimeException e) {
      return "";
    }
  }
}
