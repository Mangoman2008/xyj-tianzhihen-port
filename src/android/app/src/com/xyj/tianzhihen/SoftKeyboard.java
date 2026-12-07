package com.xyj.tianzhihen;

import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.view.Gravity;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.TextView;

/**
 * 游戏内自带键盘：A-Z 0-9 + 退格/清除/确定/取消。
 * 只往 SDL 事件队列里塞 SDL_EVENT_TEXT_INPUT / 键事件，**不碰系统输入法**，
 * 所以窗口不会被键盘顶起来。
 */
public class SoftKeyboard extends LinearLayout {

    private static final int SC_BACKSPACE = 42;
    private static final int SC_RETURN = 40;
    private static final int SC_ESCAPE = 41;

    private final GameActivity activity;
    private final float density;

    public SoftKeyboard(GameActivity activity) {
        super(activity);
        this.activity = activity;
        this.density = activity.getResources().getDisplayMetrics().density;
        setOrientation(VERTICAL);
        setBackgroundColor(0xF0100C08);
        setPadding(dp(8), dp(4), dp(8), dp(6));
        setClickable(true);
        setFocusable(false);

        TextView title = new TextView(activity);
        title.setText("内置键盘 · 不弹系统输入法");
        title.setTextColor(Color.rgb(232, 201, 138));
        title.setTextSize(10);
        title.setGravity(Gravity.CENTER);
        addView(title, new LayoutParams(LayoutParams.MATCH_PARENT, dp(18)));

        addRow("1234567890");
        addRow("QWERTYUIOP");
        addRow("ASDFGHJKL");
        addRow("ZXCVBNM");

        LinearLayout actions = new LinearLayout(activity);
        actions.setOrientation(HORIZONTAL);
        addAction(actions, "退格", new OnClickListener() {
            @Override
            public void onClick(View v) {
                key(SC_BACKSPACE);
            }
        });
        addAction(actions, "清除", new OnClickListener() {
            @Override
            public void onClick(View v) {
                for (int i = 0; i < 24; i++) {
                    key(SC_BACKSPACE);
                }
            }
        });
        addAction(actions, "确定", new OnClickListener() {
            @Override
            public void onClick(View v) {
                key(SC_RETURN);
                hide();
            }
        });
        addAction(actions, "取消", new OnClickListener() {
            @Override
            public void onClick(View v) {
                key(SC_ESCAPE);
                hide();
            }
        });
        addAction(actions, "收起", new OnClickListener() {
            @Override
            public void onClick(View v) {
                hide();
            }
        });
        addView(actions, new LayoutParams(LayoutParams.MATCH_PARENT, dp(38)));
        setVisibility(GONE);
    }

    private void addRow(String chars) {
        LinearLayout row = new LinearLayout(getContext());
        row.setOrientation(HORIZONTAL);
        for (int i = 0; i < chars.length(); i++) {
            final String ch = String.valueOf(chars.charAt(i));
            TextView key = makeKey(ch, 1);
            key.setOnClickListener(new OnClickListener() {
                @Override
                public void onClick(View v) {
                    try {
                        GameActivity.nativeSendText(ch);
                    } catch (Throwable ignored) {
                    }
                }
            });
            row.addView(key, new LayoutParams(0, dp(34), 1));
        }
        addView(row, new LayoutParams(LayoutParams.MATCH_PARENT, dp(36)));
    }

    private void addAction(LinearLayout row, String text, OnClickListener listener) {
        TextView key = makeKey(text, 0.7f);
        key.setTextSize(11);
        key.setBackgroundColor(0x30E8C98A);
        key.setOnClickListener(listener);
        row.addView(key, new LayoutParams(0, dp(34), text.length() > 2 ? 1.4f : 1));
    }

    private TextView makeKey(String text, float weight) {
        TextView key = new TextView(getContext());
        key.setText(text);
        key.setTextColor(Color.WHITE);
        key.setTextSize(14);
        key.setGravity(Gravity.CENTER);
        key.setFocusable(false);
        key.setClickable(true);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(0x40FFFFFF);
        bg.setCornerRadius(4 * density);
        bg.setStroke((int) density, 0x80E8C98A);
        key.setBackground(bg);
        key.setPadding(0, 0, 0, 0);
        return key;
    }

    private void key(int scancode) {
        try {
            GameActivity.nativeKey(scancode, true);
            GameActivity.nativeKey(scancode, false);
        } catch (Throwable ignored) {
        }
    }

    public void show() {
        setVisibility(VISIBLE);
        bringToFront();
    }

    public void hide() {
        setVisibility(GONE);
    }

    public void toggle() {
        if (getVisibility() == VISIBLE) {
            hide();
        } else {
            show();
        }
    }

    private int dp(int value) {
        return (int) (value * density);
    }
}
