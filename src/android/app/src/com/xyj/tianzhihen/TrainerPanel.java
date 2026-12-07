package com.xyj.tianzhihen;

import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.view.Gravity;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

/**
 * 修改器面板：暗底 + 金色描边 + 衬线字，浮在 SDL 画面上（不改窗口尺寸）。
 * 所有操作只写 filesDir/.cheat_cmd，引擎每 250ms 轮询执行。
 * 数值输入用面板自带数字键盘，不弹系统 IME。
 */
public class TrainerPanel extends FrameLayout {

    private final GameActivity activity;
    private final float density;

    private final String[] targets = {"等级", "属性", "事件", "旗标"};
    private final String[] values = {"30", "200", "4018", "1234"};
    private final TextView[] targetButtons = new TextView[4];

    private int target = 0;
    private TextView valueView;
    private TextView applyButton;
    private TextView jumpButton;
    private TextView flagOnButton;
    private TextView flagOffButton;
    private boolean eventConfirm = false;
    private long eventConfirmAt = 0;

    public TrainerPanel(GameActivity activity) {
        super(activity);
        this.activity = activity;
        this.density = activity.getResources().getDisplayMetrics().density;
        setBackgroundColor(0xB8000000);
        setClickable(true);
        setFocusable(false);

        LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.HORIZONTAL);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(0xF018120C);
        bg.setCornerRadius(10 * density);
        bg.setStroke((int) (1.5f * density), Color.rgb(232, 201, 138));
        card.setBackground(bg);
        card.setPadding(dp(14), dp(10), dp(14), dp(10));
        card.setClipToPadding(false);

        FrameLayout.LayoutParams cardParams = new FrameLayout.LayoutParams(
                Math.min(dp(760), (int) (activity.getResources().getDisplayMetrics().widthPixels * 0.92f)),
                LayoutParams.WRAP_CONTENT);
        cardParams.gravity = Gravity.CENTER;
        addView(card, cardParams);

        card.addView(buildLeft(), new LinearLayout.LayoutParams(0, LayoutParams.WRAP_CONTENT, 1.0f));
        card.addView(buildRight(), new LinearLayout.LayoutParams(0, LayoutParams.WRAP_CONTENT, 1.15f));

        setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                // 点面板外的暗底不关闭，避免误触；只认「关闭」。
            }
        });

        setVisibility(GONE);
    }

    private View buildLeft() {
        LinearLayout column = new LinearLayout(getContext());
        column.setOrientation(LinearLayout.VERTICAL);

        TextView title = label("修改器 · 写入 .cheat_cmd", 13, Color.rgb(232, 201, 138));
        title.setTypeface(Typeface.SERIF, Typeface.BOLD);
        column.addView(title, rowParams(24));

        column.addView(label("金钱（设为）", 10, 0xFFBFA77A), rowParams(14));
        LinearLayout money = row();
        money.addView(action("1万", new Runnable() {
            @Override
            public void run() {
                send("gold 10000", "金钱 = 10000");
            }
        }), weight());
        money.addView(action("10万", new Runnable() {
            @Override
            public void run() {
                send("gold 100000", "金钱 = 100000");
            }
        }), weight());
        money.addView(action("99万", new Runnable() {
            @Override
            public void run() {
                send("gold 999999", "金钱 = 999999");
            }
        }), weight());
        column.addView(money, rowParams(34));

        column.addView(label("角色", 10, 0xFFBFA77A), rowParams(14));
        LinearLayout chars = row();
        chars.addView(action("满血", new Runnable() {
            @Override
            public void run() {
                send("heal", "全员满血满灵满体");
            }
        }), weight());
        chars.addView(action("经验10万", new Runnable() {
            @Override
            public void run() {
                send("exp 100000", "经验 = 100000");
            }
        }), weight());
        column.addView(chars, rowParams(34));

        LinearLayout levels = row();
        levels.addView(action("等级30", applyLevel(30)), weight());
        levels.addView(action("50", applyLevel(50)), weight());
        levels.addView(action("99", applyLevel(99)), weight());
        column.addView(levels, rowParams(34));

        LinearLayout stats = row();
        stats.addView(action("属性200", applyStat(200)), weight());
        stats.addView(action("500", applyStat(500)), weight());
        stats.addView(action("999", applyStat(999)), weight());
        column.addView(stats, rowParams(34));

        column.addView(label("剧情跳转/旗标在右侧输入", 9, 0xFF8F7B58), rowParams(18));
        column.addView(action("关闭", new Runnable() {
            @Override
            public void run() {
                hide();
            }
        }), rowParams(30));
        return column;
    }

    private View buildRight() {
        LinearLayout column = new LinearLayout(getContext());
        column.setOrientation(LinearLayout.VERTICAL);

        column.addView(label("输入目标", 10, 0xFFBFA77A), rowParams(14));
        LinearLayout chips = row();
        for (int i = 0; i < targets.length; i++) {
            final int index = i;
            TextView chip = action(targets[i], new Runnable() {
                @Override
                public void run() {
                    selectTarget(index);
                }
            });
            targetButtons[i] = chip;
            chips.addView(chip, weight());
        }
        column.addView(chips, rowParams(32));

        valueView = label("值：30", 14, Color.WHITE);
        valueView.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        valueView.setGravity(Gravity.CENTER);
        column.addView(valueView, rowParams(28));

        column.addView(keypad(), rowParams(104));

        LinearLayout actions = row();
        applyButton = action("应用", new Runnable() {
            @Override
            public void run() {
                applyValue();
            }
        });
        jumpButton = action("跳转(双击)", new Runnable() {
            @Override
            public void run() {
                jumpEvent();
            }
        });
        flagOnButton = action("旗标开", new Runnable() {
            @Override
            public void run() {
                sendFlag(true);
            }
        });
        flagOffButton = action("旗标关", new Runnable() {
            @Override
            public void run() {
                sendFlag(false);
            }
        });
        actions.addView(applyButton, weight());
        actions.addView(jumpButton, weight());
        actions.addView(flagOnButton, weight());
        actions.addView(flagOffButton, weight());
        column.addView(actions, rowParams(34));

        TextView note = label("命令示例：event 4018 / flag 1234 1", 8, 0xFF8F7B58);
        note.setGravity(Gravity.CENTER);
        column.addView(note, rowParams(18));

        selectTarget(0);
        return column;
    }

    private View keypad() {
        LinearLayout grid = new LinearLayout(getContext());
        grid.setOrientation(LinearLayout.VERTICAL);
        String[][] rows = {{"1", "2", "3"}, {"4", "5", "6"}, {"7", "8", "9"}, {"0", "退格", "清空"}};
        for (String[] keys : rows) {
            LinearLayout row = row();
            for (String key : keys) {
                final String text = key;
                row.addView(action(key, new Runnable() {
                    @Override
                    public void run() {
                        onKey(text);
                    }
                }), weight());
            }
            grid.addView(row, new LinearLayout.LayoutParams(LayoutParams.MATCH_PARENT, 0, 1));
        }
        return grid;
    }

    private void selectTarget(int index) {
        target = index;
        eventConfirm = false;
        jumpButton.setText("跳转(双击)");
        for (int i = 0; i < targetButtons.length; i++) {
            if (targetButtons[i] == null) {
                continue;
            }
            GradientDrawable bg = new GradientDrawable();
            bg.setColor(i == target ? 0x50E8C98A : 0x30000000);
            bg.setCornerRadius(5 * density);
            bg.setStroke((int) density, Color.argb(i == target ? 230 : 110, 232, 201, 138));
            targetButtons[i].setBackground(bg);
            targetButtons[i].setTextColor(i == target ? Color.rgb(255, 235, 190) : Color.rgb(220, 200, 160));
        }
        valueView.setText("值：" + values[target]);
        applyButton.setVisibility(target <= 1 ? VISIBLE : GONE);
        jumpButton.setVisibility(target == 2 ? VISIBLE : GONE);
        flagOnButton.setVisibility(target == 3 ? VISIBLE : GONE);
        flagOffButton.setVisibility(target == 3 ? VISIBLE : GONE);
    }

    private void onKey(String key) {
        String current = values[target];
        if (key.equals("清空")) {
            current = "0";
        } else if (key.equals("退格")) {
            current = current.length() <= 1 ? "0" : current.substring(0, current.length() - 1);
            if (current.isEmpty()) {
                current = "0";
            }
        } else {
            if (current.equals("0")) {
                current = key;
            } else if (current.length() < 5) {
                current = current + key;
            }
        }
        values[target] = current;
        valueView.setText("值：" + current);
        eventConfirm = false;
        if (target == 2) {
            jumpButton.setText("跳转(双击)");
        }
    }

    private void applyValue() {
        int value;
        try {
            value = Integer.parseInt(values[target]);
        } catch (NumberFormatException e) {
            value = 0;
        }
        if (target == 0) {
            value = Math.max(1, Math.min(99, value));
            send("level " + value, "等级 = " + value);
        } else if (target == 1) {
            value = Math.max(0, Math.min(999, value));
            send("stat " + value, "属性 = " + value);
        }
    }

    private void jumpEvent() {
        int value;
        try {
            value = Integer.parseInt(values[2]);
        } catch (NumberFormatException e) {
            value = 0;
        }
        if (value <= 0 || value > 0xFFFF) {
            toast("事件 id 需在 1..65535");
            return;
        }
        long now = System.currentTimeMillis();
        if (!eventConfirm || now - eventConfirmAt > 3000) {
            eventConfirm = true;
            eventConfirmAt = now;
            jumpButton.setText("再点确认 " + value);
            return;
        }
        eventConfirm = false;
        jumpButton.setText("跳转(双击)");
        send("event " + value, "跳事件 " + value + "（剧情进行中会被拒绝）");
    }

    private void sendFlag(boolean on) {
        int value;
        try {
            value = Integer.parseInt(values[3]);
        } catch (NumberFormatException e) {
            value = 0;
        }
        if (value < 0 || value > 8191) {
            toast("旗标需在 0..8191");
            return;
        }
        send("flag " + value + " " + (on ? 1 : 0), "旗标 " + value + (on ? " = 开" : " = 关"));
    }

    private Runnable applyLevel(final int value) {
        return new Runnable() {
            @Override
            public void run() {
                send("level " + value, "等级 = " + value);
            }
        };
    }

    private Runnable applyStat(final int value) {
        return new Runnable() {
            @Override
            public void run() {
                send("stat " + value, "属性 = " + value);
            }
        };
    }

    private void send(String command, String message) {
        boolean ok = Trainer.send(activity, command);
        toast(ok ? message : "写入失败：" + command);
    }

    private void toast(String text) {
        Toast.makeText(getContext(), text, Toast.LENGTH_SHORT).show();
    }

    public void show() {
        setVisibility(VISIBLE);
        bringToFront();
    }

    public void hide() {
        setVisibility(GONE);
        eventConfirm = false;
    }

    public void toggle() {
        if (getVisibility() == VISIBLE) {
            hide();
        } else {
            show();
        }
    }

    private LinearLayout row() {
        LinearLayout row = new LinearLayout(getContext());
        row.setOrientation(LinearLayout.HORIZONTAL);
        return row;
    }

    private LinearLayout.LayoutParams weight() {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, LayoutParams.MATCH_PARENT, 1);
        lp.setMargins(dp(2), dp(2), dp(2), dp(2));
        return lp;
    }

    private LinearLayout.LayoutParams rowParams(int heightDp) {
        return new LinearLayout.LayoutParams(LayoutParams.MATCH_PARENT, dp(heightDp));
    }

    private TextView label(String text, int size, int color) {
        TextView view = new TextView(getContext());
        view.setText(text);
        view.setTextSize(size);
        view.setTextColor(color);
        view.setTypeface(Typeface.SERIF);
        view.setGravity(Gravity.CENTER_VERTICAL);
        return view;
    }

    private TextView action(String text, final Runnable action) {
        TextView view = new TextView(getContext());
        view.setText(text);
        view.setTextSize(11);
        view.setTextColor(Color.rgb(232, 201, 138));
        view.setTypeface(Typeface.SERIF);
        view.setGravity(Gravity.CENTER);
        view.setFocusable(false);
        view.setClickable(true);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(0x30000000);
        bg.setCornerRadius(5 * density);
        bg.setStroke((int) density, Color.argb(110, 232, 201, 138));
        view.setBackground(bg);
        view.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                v.animate().alpha(0.55f).setDuration(60).withEndAction(new Runnable() {
                    @Override
                    public void run() {
                        v.animate().alpha(1.0f).setDuration(120).start();
                    }
                }).start();
                action.run();
            }
        });
        return view;
    }

    private int dp(int value) {
        return (int) (value * density);
    }
}
