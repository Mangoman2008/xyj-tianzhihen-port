package com.xyj.tianzhihen;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.drawable.GradientDrawable;
import android.util.Log;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.TextView;

/**
 * 屏幕上的一组按键：左下方向盘、右下「确定 / 取消 / 跑」。
 *
 * A3 的走路、对话、战斗指令、菜单全部是键盘操作（方向键 + Enter + Esc）。
 * 这里把触摸翻译成 SDL_Scancode，通过 GameActivity.nativeKey 塞进 SDL 事件队列，
 * 走引擎原来那条键盘路径 —— 不改游戏逻辑。
 */
public class ControlPad extends FrameLayout {

    private static final String TAG = "XYJ/PAD";

    // SDL_Scancode（SDL3）
    public static final int SC_LEFT = 80;
    public static final int SC_RIGHT = 79;
    public static final int SC_UP = 82;
    public static final int SC_DOWN = 81;
    public static final int SC_ENTER = 40;
    public static final int SC_ESCAPE = 41;
    public static final int SC_LSHIFT = 225;

    private final float density;
    private final Dpad dpad;
    private final TextView ok;
    private final TextView cancel;
    private final TextView run;
    private final TextView toggle;
    private final TextView quit;
    private final TextView keys;
    private final TextView input;
    private final TextView trainer;
    private final TextView trainer2;

    private boolean visible = true;

    public ControlPad(Context context) {
        super(context);
        density = context.getResources().getDisplayMetrics().density;
        setClipChildren(false);

        dpad = new Dpad(context);
        LayoutParams dp = new LayoutParams((int) (150 * density), (int) (150 * density));
        dp.gravity = Gravity.BOTTOM | Gravity.START;
        dp.leftMargin = (int) (14 * density);
        dp.bottomMargin = (int) (14 * density);
        addView(dpad, dp);

        ok = makeButton("确定", 1.0f);
        LayoutParams okp = new LayoutParams((int) (74 * density), (int) (74 * density));
        okp.gravity = Gravity.BOTTOM | Gravity.END;
        okp.rightMargin = (int) (22 * density);
        okp.bottomMargin = (int) (86 * density);
        addView(ok, okp);

        cancel = makeButton("取消", 0.85f);
        LayoutParams cp = new LayoutParams((int) (64 * density), (int) (64 * density));
        cp.gravity = Gravity.BOTTOM | Gravity.END;
        cp.rightMargin = (int) (108 * density);
        cp.bottomMargin = (int) (34 * density);
        addView(cancel, cp);

        run = makeButton("跑", 0.8f);
        LayoutParams rp = new LayoutParams((int) (56 * density), (int) (56 * density));
        rp.gravity = Gravity.BOTTOM | Gravity.END;
        rp.rightMargin = (int) (130 * density);
        rp.bottomMargin = (int) (126 * density);
        addView(run, rp);

        bindHold(ok, SC_ENTER);
        bindHold(cancel, SC_ESCAPE);
        bindHold(run, SC_LSHIFT);

        toggle = makeSmallButton("键");
        LayoutParams tp = new LayoutParams((int) (44 * density), (int) (32 * density));
        tp.gravity = Gravity.TOP | Gravity.END;
        tp.rightMargin = (int) (10 * density);
        tp.topMargin = (int) (10 * density);
        toggle.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                setPadVisible(!visible);
            }
        });
        addView(toggle, tp);

        quit = makeSmallButton("退出");
        LayoutParams qp = new LayoutParams((int) (56 * density), (int) (32 * density));
        qp.gravity = Gravity.TOP | Gravity.END;
        qp.rightMargin = (int) (62 * density);
        qp.topMargin = (int) (10 * density);
        quit.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                GameActivity activity = (GameActivity) getContext();
                activity.confirmQuit();
            }
        });
        addView(quit, qp);

        keys = makeSmallButton("⌨");
        LayoutParams kbp = new LayoutParams((int) (44 * density), (int) (32 * density));
        kbp.gravity = Gravity.TOP | Gravity.END;
        kbp.rightMargin = (int) (126 * density);
        kbp.topMargin = (int) (10 * density);
        keys.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                ((GameActivity) getContext()).toggleKeyboard();
            }
        });
        addView(keys, kbp);

        // 上面那排小按钮在这台 HarmonyOS 4 上没画出来（布局/兼容层问题），
        // 再放一个大的「⌨ 输入」在左下角、方向盘上方，保证一定能点到。
        input = makeSmallButton("⌨ 输入");
        LayoutParams ip = new LayoutParams((int) (88 * density), (int) (36 * density));
        ip.gravity = Gravity.BOTTOM | Gravity.START;
        ip.leftMargin = (int) (18 * density);
        ip.bottomMargin = (int) (182 * density);
        input.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                ((GameActivity) getContext()).toggleKeyboard();
            }
        });
        addView(input, ip);

        trainer = makeSmallButton("改");
        LayoutParams tp2 = new LayoutParams((int) (44 * density), (int) (32 * density));
        tp2.gravity = Gravity.TOP | Gravity.END;
        tp2.rightMargin = (int) (190 * density);
        tp2.topMargin = (int) (10 * density);
        trainer.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                ((GameActivity) getContext()).toggleTrainer();
            }
        });
        addView(trainer, tp2);

        trainer2 = makeSmallButton("改");
        LayoutParams tp3 = new LayoutParams((int) (44 * density), (int) (36 * density));
        tp3.gravity = Gravity.BOTTOM | Gravity.START;
        tp3.leftMargin = (int) (112 * density);
        tp3.bottomMargin = (int) (182 * density);
        trainer2.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                ((GameActivity) getContext()).toggleTrainer();
            }
        });
        addView(trainer2, tp3);
    }

    private void setPadVisible(boolean show) {
        visible = show;
        int state = show ? VISIBLE : INVISIBLE;
        dpad.setVisibility(state);
        ok.setVisibility(state);
        cancel.setVisibility(state);
        run.setVisibility(state);
        toggle.setText(show ? "键" : "键");
        toggle.setAlpha(show ? 1.0f : 0.55f);
    }

    private TextView makeButton(String text, float alpha) {
        TextView view = new TextView(getContext());
        view.setText(text);
        view.setTextSize(18);
        view.setTextColor(Color.WHITE);
        view.setGravity(Gravity.CENTER);
        view.setAlpha(alpha);
        GradientDrawable bg = new GradientDrawable();
        bg.setShape(GradientDrawable.OVAL);
        bg.setColor(Color.argb(90, 20, 16, 12));
        bg.setStroke((int) (1.5f * density), Color.argb(170, 232, 201, 138));
        view.setBackground(bg);
        view.setFocusable(false);
        view.setClickable(true);
        return view;
    }

    private TextView makeSmallButton(String text) {
        TextView view = new TextView(getContext());
        view.setText(text);
        view.setTextSize(12);
        view.setTextColor(Color.argb(220, 232, 201, 138));
        view.setGravity(Gravity.CENTER);
        GradientDrawable bg = new GradientDrawable();
        bg.setCornerRadius(6 * density);
        bg.setColor(Color.argb(70, 20, 16, 12));
        bg.setStroke((int) density, Color.argb(120, 232, 201, 138));
        view.setBackground(bg);
        view.setFocusable(false);
        view.setClickable(true);
        return view;
    }

    private void bindHold(TextView view, final int scancode) {
        view.setOnTouchListener(new OnTouchListener() {
            private boolean down;

            @Override
            public boolean onTouch(View v, MotionEvent event) {
                switch (event.getActionMasked()) {
                    case MotionEvent.ACTION_DOWN:
                        down = true;
                        v.setPressed(true);
                        send(scancode, true);
                        return true;
                    case MotionEvent.ACTION_UP:
                    case MotionEvent.ACTION_CANCEL:
                        if (down) {
                            down = false;
                            v.setPressed(false);
                            send(scancode, false);
                        }
                        return true;
                    default:
                        return true;
                }
            }
        });
    }

    private void send(int scancode, boolean down) {
        try {
            GameActivity.nativeKey(scancode, down);
        } catch (Throwable t) {
            Log.w(TAG, "nativeKey failed", t);
        }
    }

    /** 触摸方向盘：按住哪个方向就发哪个方向的 DOWN，换方向先发旧方向的 UP。 */
    private final class Dpad extends View {

        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final RectF rect = new RectF();
        private int active = -1;

        Dpad(Context context) {
            super(context);
            paint.setStyle(Paint.Style.FILL);
        }

        @Override
        protected void onDraw(Canvas canvas) {
            float w = getWidth();
            float h = getHeight();
            float cx = w / 2f;
            float cy = h / 2f;
            float r = Math.min(w, h) / 2f;

            paint.setColor(Color.argb(60, 20, 16, 12));
            canvas.drawCircle(cx, cy, r, paint);
            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeWidth(1.5f * density);
            paint.setColor(Color.argb(150, 232, 201, 138));
            canvas.drawCircle(cx, cy, r - density, paint);
            paint.setStyle(Paint.Style.FILL);

            Path path = new Path();
            float a = r * 0.30f;   // 箭头半宽
            float b = r * 0.52f;   // 箭头半高
            // 上
            path.moveTo(cx, cy - b);
            path.lineTo(cx - a, cy - b + a * 1.4f);
            path.lineTo(cx + a, cy - b + a * 1.4f);
            path.close();
            paint.setColor(active == SC_UP ? Color.argb(230, 240, 217, 168) : Color.argb(150, 232, 201, 138));
            canvas.drawPath(path, paint);
            // 下
            path.reset();
            path.moveTo(cx, cy + b);
            path.lineTo(cx - a, cy + b - a * 1.4f);
            path.lineTo(cx + a, cy + b - a * 1.4f);
            path.close();
            paint.setColor(active == SC_DOWN ? Color.argb(230, 240, 217, 168) : Color.argb(150, 232, 201, 138));
            canvas.drawPath(path, paint);
            // 左
            path.reset();
            path.moveTo(cx - b, cy);
            path.lineTo(cx - b + a * 1.4f, cy - a);
            path.lineTo(cx - b + a * 1.4f, cy + a);
            path.close();
            paint.setColor(active == SC_LEFT ? Color.argb(230, 240, 217, 168) : Color.argb(150, 232, 201, 138));
            canvas.drawPath(path, paint);
            // 右
            path.reset();
            path.moveTo(cx + b, cy);
            path.lineTo(cx + b - a * 1.4f, cy - a);
            path.lineTo(cx + b - a * 1.4f, cy + a);
            path.close();
            paint.setColor(active == SC_RIGHT ? Color.argb(230, 240, 217, 168) : Color.argb(150, 232, 201, 138));
            canvas.drawPath(path, paint);
        }

        private int directionOf(float x, float y) {
            float cx = getWidth() / 2f;
            float cy = getHeight() / 2f;
            float dx = x - cx;
            float dy = y - cy;
            float dead = Math.min(getWidth(), getHeight()) * 0.14f;
            if (Math.abs(dx) < dead && Math.abs(dy) < dead) {
                return -1;
            }
            if (Math.abs(dx) > Math.abs(dy)) {
                return dx > 0 ? SC_RIGHT : SC_LEFT;
            }
            return dy > 0 ? SC_DOWN : SC_UP;
        }

        private void switchTo(int direction) {
            if (direction == active) {
                return;
            }
            if (active != -1) {
                send(active, false);
            }
            active = direction;
            if (active != -1) {
                send(active, true);
            }
            invalidate();
        }

        @Override
        public boolean onTouchEvent(MotionEvent event) {
            switch (event.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    getParent().requestDisallowInterceptTouchEvent(true);
                    switchTo(directionOf(event.getX(), event.getY()));
                    return true;
                case MotionEvent.ACTION_MOVE:
                    switchTo(directionOf(event.getX(), event.getY()));
                    return true;
                case MotionEvent.ACTION_UP:
                case MotionEvent.ACTION_CANCEL:
                    switchTo(-1);
                    return true;
                default:
                    return true;
            }
        }
    }
}
