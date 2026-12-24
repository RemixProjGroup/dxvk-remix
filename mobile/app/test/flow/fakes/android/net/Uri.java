package android.net; public class Uri { public final String s; Uri(String s) { this.s = s; } public static Uri parse(String s) { return new Uri(s); } }
