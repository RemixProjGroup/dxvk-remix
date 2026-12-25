package remixplus.mobile.app;

import android.app.Activity;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.webkit.JavascriptInterface;
import android.webkit.ValueCallback;
import android.webkit.WebView;
import android.webkit.WebViewClient;

import java.util.ArrayList;
import java.util.List;

/** Shows assets/index.html, which holds the whole interface. The page has no network access. */
public final class MainActivity extends Activity {
  private static final String PAGE = "file:///android_asset/index.html";

  private App app;
  private WebView web;
  private boolean ready;

  @Override protected void onCreate(Bundle state) {
    super.onCreate(state);
    app = App.get(this);
    app.show(this);
    web = new WebView(this);
    web.setBackgroundColor(0xff13151a);
    web.getSettings().setJavaScriptEnabled(true);
    web.getSettings().setAllowContentAccess(false);
    web.setWebViewClient(new WebViewClient() {
      @SuppressWarnings("deprecation") @Override public boolean shouldOverrideUrlLoading(WebView v, String url) {
        return !url.equals(PAGE);
      }

      @Override public void onPageFinished(WebView v, String url) {
        ready = true;
        refresh();
      }
    });
    web.addJavascriptInterface(new Bridge(), "phone");
    web.loadUrl(PAGE);
    setContentView(web);
  }

  @Override protected void onResume() {
    super.onResume();
    app.show(this);
    app.resumed();
  }

  @Override protected void onDestroy() {
    app.hide(this);
    web.destroy();
    super.onDestroy();
  }

  @Override protected void onActivityResult(int request, int result, Intent data) {
    if (request == App.UNINSTALL) {
      app.uninstallAnswered();
    } else if (request == App.PICK && result == RESULT_OK && data != null) {
      List<Uri> files = new ArrayList<>();
      ClipData many = data.getClipData();
      for (int i = 0; many != null && i < many.getItemCount(); i++) {
        files.add(many.getItemAt(i).getUri());
      }
      if (many == null && data.getData() != null) {
        files.add(data.getData());
      }
      app.picked(files);
    }
  }

  @SuppressWarnings("deprecation") @Override public void onBackPressed() {
    web.evaluateJavascript("back()", new ValueCallback<String>() {
      @Override public void onReceiveValue(String closed) {
        if (!"true".equals(closed)) {
          finish();
        }
      }
    });
  }

  void refresh() {
    if (ready) {
      web.evaluateJavascript("refresh()", null);
    }
  }

  /** What the page may ask for. */
  private final class Bridge {
    @JavascriptInterface public String state() {
      return app.state();
    }

    @JavascriptInterface public String icon(String packageName) {
      return app.icon(packageName);
    }

    @JavascriptInterface public void act(final String what, final String a, final String b) {
      runOnUiThread(new Runnable() {
        @Override public void run() {
          MainActivity.this.act(what, a, b);
        }
      });
    }
  }

  private void copy(String text) {
    ((ClipboardManager) getSystemService(CLIPBOARD_SERVICE)).setPrimaryClip(ClipData.newPlainText("Remix Plus Mobile", text));
  }

  private void act(String what, String a, String b) {
    switch (what) {
      case "scan": app.scan(); break;
      case "install": app.install(a); break;
      case "restore": app.restore(a, b); break;
      case "pick": app.pick(); break;
      case "installPicked": app.installPicked(); break;
      case "forgetPicked": app.forgetPicked(); break;
      case "update": app.update(a, b); break;
      case "copyReport": copy(app.reportFor(a)); break;
      case "next": app.next(); break;
      case "original": app.original(); break;
      case "cancel": app.cancel(); break;
      case "forget": app.forget(a); break;
      case "play": app.play(a, b.equals("Unity")); break;
      case "devices": app.devices(); break;
      case "root": app.grantWithRoot(); break;
      case "copy": copy(a); break;
      case "allowInstalls": startActivity(new Intent("android.settings.MANAGE_UNKNOWN_APP_SOURCES", Uri.parse("package:" + getPackageName()))); break;
      default: break;
    }
  }
}
