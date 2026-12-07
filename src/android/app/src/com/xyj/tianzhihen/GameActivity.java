package com.xyj.tianzhihen;

import android.app.AlertDialog;
import android.content.Context;
import android.content.DialogInterface;
import android.os.Build;
import android.os.Bundle;
import android.util.Log;
import android.view.Gravity;
import android.view.SurfaceView;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.widget.FrameLayout;

import org.libsdl.app.SDLActivity;
import org.libsdl.app.SDLSurface;

/**
 * 游戏 Activity：SDLActivity 负责 Surface / 音频 / 输入 / 加载 libSDL3.so + libmain.so。
 *
 * 这一版（1.0.2）在真机上验证过的关键点：
 *   · full-bleed：FLAG_LAYOUT_NO_LIMITS + 全树 fitsSystemWindows=false + SDLSurface MATCH_PARENT，
 *     否则 HarmonyOS 4 会把 SurfaceView 放到 y=138，顶部一条黑带盖住 4:3 画面；
 *   · 内置键盘：SDLSurface 的输入连接返回 null，C++ 侧不调 SDL_StartTextInput，
 *     系统 IME 不会弹，画面不会被键盘顶下去；
 *   · 修改器：TrainerPanel 写 files/.cheat_cmd，引擎每 250ms 轮询。
 */
public class GameActivity extends SDLActivity {

    private static final String TAG = "XYJ/GAME";

    private ControlPad pad;
    private SoftKeyboard keyboard;
    private TrainerPanel trainer;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        setTheme(android.R.style.Theme_NoTitleBar_Fullscreen);
        getWindow().setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_NOTHING
                | WindowManager.LayoutParams.SOFT_INPUT_STATE_UNCHANGED
                | WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_HIDDEN);
        try {
            ResourceManager.get(this).installAssets();
        } catch (Throwable t) {
            Log.w(TAG, "installAssets failed", t);
        }
        super.onCreate(savedInstanceState);
        Log.e("XYJ-START", "GameActivity.onCreate api=" + Build.VERSION.SDK_INT
                + " pkg=" + getPackageName());

        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN);
        fullBleed();
        hideSystemUi();

        try {
            pad = new ControlPad(this);
            addContentView(pad, new ViewGroup.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        } catch (Throwable t) {
            Log.e(TAG, "control pad failed", t);
        }

        try {
            keyboard = new SoftKeyboard(this);
            FrameLayout.LayoutParams kp = new FrameLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            kp.gravity = Gravity.BOTTOM;
            addContentView(keyboard, kp);
        } catch (Throwable t) {
            Log.e(TAG, "soft keyboard failed", t);
        }

        try {
            trainer = new TrainerPanel(this);
            addContentView(trainer, new ViewGroup.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        } catch (Throwable t) {
            Log.e(TAG, "trainer panel failed", t);
        }
    }

    /** 把 138px 的窗口/内容偏移一次处理掉（真机验证有效）。 */
    private void fullBleed() {
        try {
            getWindow().addFlags(WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS
                    | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN);
        } catch (Throwable ignored) {
        }
        try {
            if (Build.VERSION.SDK_INT >= 30) {
                getWindow().setDecorFitsSystemWindows(false);
            }
        } catch (Throwable ignored) {
        }
        try {
            View decor = getWindow().getDecorView();
            clearFits(decor);
            SurfaceView surface = findSurface(decor);
            if (surface != null) {
                ViewGroup.LayoutParams lp = surface.getLayoutParams();
                if (lp != null) {
                    lp.width = ViewGroup.LayoutParams.MATCH_PARENT;
                    lp.height = ViewGroup.LayoutParams.MATCH_PARENT;
                    surface.setLayoutParams(lp);
                }
                surface.setTranslationX(0);
                surface.setTranslationY(0);
                surface.setY(0);
                surface.setPadding(0, 0, 0, 0);
                if (surface.getParent() instanceof View) {
                    View parent = (View) surface.getParent();
                    parent.setPadding(0, 0, 0, 0);
                    if (parent instanceof ViewGroup) {
                        ((ViewGroup) parent).setClipToPadding(false);
                        ((ViewGroup) parent).setClipChildren(false);
                    }
                }
            }
        } catch (Throwable ignored) {
        }
    }

    private static void clearFits(View view) {
        try {
            view.setFitsSystemWindows(false);
            view.setPadding(0, 0, 0, 0);
            if (view instanceof ViewGroup) {
                ViewGroup group = (ViewGroup) view;
                group.setClipToPadding(false);
                group.setClipChildren(false);
                for (int i = 0; i < group.getChildCount(); i++) {
                    clearFits(group.getChildAt(i));
                }
            }
        } catch (Throwable ignored) {
        }
    }

    private static SurfaceView findSurface(View root) {
        if (root instanceof SurfaceView) {
            return (SurfaceView) root;
        }
        if (root instanceof ViewGroup) {
            ViewGroup group = (ViewGroup) root;
            for (int i = 0; i < group.getChildCount(); i++) {
                SurfaceView found = findSurface(group.getChildAt(i));
                if (found != null) {
                    return found;
                }
            }
        }
        return null;
    }

    /** SDLSurface 的输入连接返回 null：系统 IME 永远不会弹（文字由 SoftKeyboard 注入）。 */
    @Override
    protected SDLSurface createSDLSurface(Context context) {
        return new SDLSurface(context) {
            @Override
            public InputConnection onCreateInputConnection(EditorInfo outAttrs) {
                return null;
            }
        };
    }

    public void toggleKeyboard() {
        if (keyboard != null) {
            keyboard.toggle();
        }
    }

    public void toggleTrainer() {
        if (trainer != null) {
            trainer.toggle();
        }
    }

    /** 旧版全屏 flag；full-bleed 之后主要靠 FLAG_LAYOUT_NO_LIMITS。 */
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
    protected void onResume() {
        super.onResume();
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN);
        fullBleed();
        hideSystemUi();
    }

    @Override
    public void onBackPressed() {
        if (trainer != null && trainer.getVisibility() == View.VISIBLE) {
            trainer.hide();
            return;
        }
        if (keyboard != null && keyboard.getVisibility() == View.VISIBLE) {
            keyboard.hide();
            return;
        }
        // 不要直接退出：A3 里 Esc 是取消/菜单，返回键也走 Esc。
        nativeKey(ControlPad.SC_ESCAPE, true);
        nativeKey(ControlPad.SC_ESCAPE, false);
    }

    public void confirmQuit() {
        new AlertDialog.Builder(this)
                .setTitle("退出游戏")
                .setMessage("回到启动器？游戏里的进度需要在游戏内保存。")
                .setPositiveButton("退出", new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface dialog, int which) {
                        finish();
                    }
                })
                .setNegativeButton("继续玩", null)
                .show();
    }

    /** 由 ControlPad 调用；实现见 jni/android_input.cpp。 */
    public static native void nativeKey(int scancode, boolean down);

    /** 内置键盘的字符 → C++ 侧 SDL_EVENT_TEXT_INPUT。 */
    public static native void nativeSendText(String text);
}
