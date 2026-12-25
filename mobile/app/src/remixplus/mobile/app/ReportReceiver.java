package remixplus.mobile.app;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;

/** Hears from the wrapper inside a running game. Only a game started from this app has the PendingIntent that leads here. */
public final class ReportReceiver extends BroadcastReceiver {
  @Override public void onReceive(Context context, Intent intent) {
    App.get(context).reported(intent.getStringExtra("package"), intent.getStringExtra("report"));
  }
}
