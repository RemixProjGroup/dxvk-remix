package remixplus.mobile.app;

import java.io.File;
import java.io.IOException;
import java.util.Enumeration;
import java.util.List;
import java.util.Locale;
import java.util.Set;
import java.util.TreeSet;
import java.util.regex.Pattern;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/** What a game's APKs say about its engine and where the wrapper has to go. */
public final class GameFiles {
  public static final String LIBRARY = "libRemixPlusMobile.so";

  /** Empty when no known engine was found. */
  public String engine = "";
  /** The folder under lib/ that the wrapper joins. Null when the game has no ARM code. */
  public String abi;
  /** The index of the APK that holds that folder. */
  public int libraryApk;
  /** The build of the wrapper to use, arm64-v8a or armeabi-v7a. */
  public String wrapperAbi;
  public boolean hasWrapper;
  public boolean hasLibraries;
  /** Tells one build of the wrapper from another. */
  public long wrapperCrc;
  /** Runs games made for another system, and draws them with a Vulkan driver of its own. */
  public boolean emulator;

  /** CPU translators and graphics drivers that such apps carry. */
  private static final Pattern EMULATOR = Pattern.compile("(wow)?box(64|86)[^/]*(\\.(so|tzst|zst|txz|xz|wcp|dll|zip))?|libfexcore.*|fexcore[^/]*\\.(tzst|zst|txz|xz|wcp|zip)|libadrenotools\\.so");

  private static final String[][] ENGINES = {
    { "libunity.so", "Unity" }, { "libUE4.so", "Unreal" }, { "libUnreal.so", "Unreal" }, { "libgodot_android.so", "Godot" }, { "libcocos2dcpp.so", "Cocos" }, { "libcocos2djs.so", "Cocos" }, { "libcocos.so", "Cocos" },
    { "libyoyo.so", "GameMaker" }, { "libgdx.so", "libGDX" }, { "libSDL2.so", "SDL" }, { "libSDL3.so", "SDL" }, { "libdefold.so", "Defold" }, { "libdmengine.so", "Defold" }, { "libcorona.so", "Solar2D" }, { "libmonogame.so", "MonoGame" }
  };

  public static GameFiles read(List<File> apks) throws IOException {
    GameFiles g = new GameFiles();
    int[] first = { -1, -1, -1 };
    String[] names = { "arm64-v8a", "armeabi-v7a", "armeabi" };
    Set<String> others = new TreeSet<>();
    for (int i = 0; i < apks.size(); i++) {
      try (ZipFile zip = new ZipFile(apks.get(i))) {
        for (Enumeration<? extends ZipEntry> e = zip.entries(); e.hasMoreElements();) {
          ZipEntry entry = e.nextElement();
          String lower = entry.getName().toLowerCase(Locale.ROOT);
          g.emulator |= EMULATOR.matcher(lower.substring(lower.lastIndexOf('/') + 1)).matches() && !lower.startsWith("res/") && !lower.matches(".*\\.(png|jpe?g|webp|json|xml|txt|ogg|mp3|wav)");
          String[] parts = entry.getName().split("/");
          if (parts.length != 3 || !parts[0].equals("lib") || !parts[2].endsWith(".so")) {
            continue;
          }
          g.hasLibraries = true;
          boolean known = false;
          for (int k = 0; k < names.length; k++) {
            if (parts[1].equals(names[k])) {
              known = true;
              if (first[k] < 0) {
                first[k] = i;
              }
            }
          }
          if (!known) {
            others.add(parts[1]);
          }
          if (parts[2].equals(LIBRARY)) {
            g.hasWrapper = true;
            g.wrapperCrc = entry.getCrc();
          }
          for (String[] engine : ENGINES) {
            if (g.engine.isEmpty() && parts[2].equals(engine[0])) {
              g.engine = engine[1];
            }
          }
        }
      }
    }
    // Android runs the first ABI of the phone that the game has, so the wrapper goes there and must not add a new one.
    for (int k = 0; k < names.length; k++) {
      if (first[k] >= 0) {
        g.abi = names[k];
        g.libraryApk = first[k];
        g.wrapperAbi = k == 0 ? "arm64-v8a" : "armeabi-v7a";
        return g;
      }
    }
    if (others.isEmpty()) {
      g.abi = "arm64-v8a";
      g.wrapperAbi = "arm64-v8a";
    }
    return g;
  }
}
