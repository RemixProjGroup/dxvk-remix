package remixplus.mobile.app;
import android.content.Intent;
/** Stands in for the screen and records what it is asked to open. */
class MainActivity { final java.util.List<Intent> opened = new java.util.ArrayList<>(); void refresh() { } void startActivity(Intent i) { opened.add(i); } void startActivityForResult(Intent i, int code) { opened.add(i); } }
