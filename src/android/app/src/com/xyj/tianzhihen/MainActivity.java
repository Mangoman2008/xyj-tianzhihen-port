package com.xyj.tianzhihen;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Color;
import android.os.Build;
import android.os.Bundle;
import android.util.Log;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;
import android.webkit.JavascriptInterface;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.widget.Toast;

/**
 * 启动器：一个全屏 WebView 包着 assets/launcher/index.html。
 * 页面上的「开始游戏 / 下载资源 / 删除资源 / 查看日志」通过 App.* 这个
 * JavascriptInterface 调到这里，再转到 ResourceManager / GameActivity。
 */
public class MainActivity extends Activity {

    private static final String TAG = "XYJ/MAIN";
    private WebView web;
    private ResourceManager resources;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        setTheme(android.R.style.Theme_NoTitleBar_Fullscreen);
        super.onCreate(savedInstanceState);
        requestWindowFeature(Window.FEATURE_NO_TITLE);
        getWindow().setFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN,
                WindowManager.LayoutParams.FLAG_FULLSCREEN);
        hideSystemUi();

        resources = ResourceManager.get(this);
        resources.refresh();

        // font.bin（2.85 MB）和 asset/launcher 很小，主线程拷一下就完；放线程里避免拖慢首帧。
        new Thread(new Runnable() {
            @Override
            public void run() {
                resources.installAssets();
            }
        }, "xyj-assets").start();

        web = new WebView(this);
        web.setBackgroundColor(Color.parseColor("#1a1410"));
        WebSettings settings = web.getSettings();
        settings.setJavaScriptEnabled(true);
        settings.setDomStorageEnabled(true);
        settings.setAllowFileAccess(true);
        settings.setAllowContentAccess(false);
        settings.setMediaPlaybackRequiresUserGesture(false);
        web.addJavascriptInterface(new Bridge(), "App");
        web.loadUrl("file:///android_asset/launcher/index.html");
        setContentView(web);
    }

    @Override
    protected void onResume() {
        super.onResume();
        hideSystemUi();
        if (resources != null) {
            resources.refresh();
        }
    }

    private void hideSystemUi() {
        View decor = getWindow().getDecorView();
        decor.setSystemUiVisibility(
                View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                        | View.SYSTEM_UI_FLAG_FULLSCREEN
                        | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                        | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                        | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                        | View.SYSTEM_UI_FLAG_LAYOUT_STABLE);
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) {
            hideSystemUi();
        }
    }

    @Override
    public void onBackPressed() {
        // 启动器页不需要返回栈，直接退到桌面。
        finish();
    }

    private void toast(final String text) {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                Toast.makeText(MainActivity.this, text, Toast.LENGTH_SHORT).show();
            }
        });
    }

    private final class Bridge {

        @JavascriptInterface
        public String state() {
            return resources.stateJson();
        }

        @JavascriptInterface
        public void download() {
            runOnUiThread(new Runnable() {
                @Override
                public void run() {
                    if (ResourceManager.hasGameData(MainActivity.this)) {
                        resources.refresh();
                        return;
                    }
                    resources.start(MainActivity.this);
                }
            });
        }

        @JavascriptInterface
        public void startGame() {
            runOnUiThread(new Runnable() {
                @Override
                public void run() {
                    if (!ResourceManager.hasGameData(MainActivity.this)) {
                        toast("游戏资源还没下载");
                        return;
                    }
                    try {
                        Intent intent = new Intent(MainActivity.this, GameActivity.class);
                        startActivity(intent);
                    } catch (Throwable t) {
                        Log.e(TAG, "start game failed", t);
                        toast("启动游戏失败：" + t);
                    }
                }
            });
        }

        @JavascriptInterface
        public void deleteAll() {
            runOnUiThread(new Runnable() {
                @Override
                public void run() {
                    resources.deleteAll();
                }
            });
        }

        @JavascriptInterface
        public String logTail() {
            return ResourceManager.logTail(MainActivity.this, 12000);
        }

        @JavascriptInterface
        public String version() {
            return "1.0.2 (Android, API " + Build.VERSION.SDK_INT + ")";
        }
    }
}
