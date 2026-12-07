package com.xyj.tianzhihen;

import android.content.Context;
import android.util.Log;

import java.io.File;
import java.io.FileOutputStream;

/** 写 <filesDir>/.cheat_cmd；引擎 Game::Run 每 250ms 读一次、执行、删除。 */
final class Trainer {

    private static final String TAG = "XYJ/TRAINER";
    private static final Object LOCK = new Object();

    private Trainer() {
    }

    static boolean send(Context context, String command) {
        synchronized (LOCK) {
            try {
                File dir = context.getFilesDir();
                File target = new File(dir, ".cheat_cmd");
                File temp = new File(dir, ".cheat_cmd.tmp");
                FileOutputStream out = new FileOutputStream(temp, false);
                try {
                    out.write((command + "\n").getBytes("UTF-8"));
                    out.flush();
                } finally {
                    out.close();
                }
                if (!temp.renameTo(target)) {
                    // 某些文件系统 rename 不能覆盖；退化为直接写（命令很短，一次 write）。
                    FileOutputStream direct = new FileOutputStream(target, false);
                    try {
                        direct.write((command + "\n").getBytes("UTF-8"));
                        direct.flush();
                    } finally {
                        direct.close();
                    }
                    temp.delete();
                }
                Log.i(TAG, "sent: " + command);
                return true;
            } catch (Throwable t) {
                Log.w(TAG, "send failed: " + command, t);
                return false;
            }
        }
    }
}
