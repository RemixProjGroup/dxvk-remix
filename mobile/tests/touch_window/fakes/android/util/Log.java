package android.util; public final class Log { public static int w(String t, String m, Throwable e) { System.out.println("LOG " + t + ": " + m + ": " + e); return 0; } }
