package remixplus.mobile.app;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageInstaller;

/** Hears from Android how an installation goes. */
public final class InstallReceiver extends BroadcastReceiver {
  @Override public void onReceive(Context context, Intent intent) {
    int status = intent.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE);
    App app = App.get(context);
    if (status == PackageInstaller.STATUS_PENDING_USER_ACTION) {
      app.confirm((Intent) intent.getParcelableExtra(Intent.EXTRA_INTENT));
    } else {
      app.installed(status == PackageInstaller.STATUS_SUCCESS, intent.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE));
    }
  }
}
