package com.xyj.tianzhihen;

import android.app.Activity;
import android.content.Context;
import android.util.Log;
import android.view.WindowManager;

import org.json.JSONObject;

import java.io.BufferedInputStream;
import java.io.BufferedOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.Charset;
import java.util.ArrayList;
import java.util.Enumeration;
import java.util.List;
import java.util.Locale;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/**
 * 游戏资源（1.4 GB）的下载 / 解压 / 定位 / 删除。
 *
 * 不把 1.4 GB 打进 APK：首启由启动器页触发下载，落到
 *   <filesDir>/TianZhiHen-2.03-HDD.zip
 * 解压到
 *   <filesDir>/game/MAINDIR/swd3e/     （A3 的 ProgramDirectory()==filesDir，main.cpp 自动认这个布局）
 * 视频在 <filesDir>/game/MAINDIR/video/（swd3e 的兄弟目录）。
 */
public final class ResourceManager {

    public static final String TAG = "XYJ/RES";

    public static final int CHECKING = 0;
    public static final int MISSING = 1;
    public static final int DOWNLOADING = 2;
    public static final int EXTRACTING = 3;
    public static final int READY = 4;
    public static final int ERROR = 5;

    private static final String ZIP_NAME = "TianZhiHen-2.03-HDD.zip";

    // 与鸿蒙工程 entry/src/main/ets/pages/Index.ets 保持一致：先走 gh-proxy，失败再走 GitHub 直连。
    private static final String[] URLS = {
        "https://gh-proxy.com/https://github.com/kunruiw1991/tianzhihen-online/releases/download/tianzhihen-203/TianZhiHen-2.03-HDD.zip",
        "https://github.com/kunruiw1991/tianzhihen-online/releases/download/tianzhihen-203/TianZhiHen-2.03-HDD.zip",
    };

    private static final String GAME_SUBDIR = "game/MAINDIR/swd3e";

    private static ResourceManager instance;

    private final Context app;
    private volatile int state = CHECKING;
    private volatile int percent = 0;
    private volatile String detail = "";
    private volatile String errorMsg = "";
    private volatile long downloaded = 0;
    private volatile long total = 0;
    private volatile boolean busy = false;
    private Thread worker;

    private ResourceManager(Context context) {
        this.app = context.getApplicationContext();
    }

    public static synchronized ResourceManager get(Context context) {
        if (instance == null) {
            instance = new ResourceManager(context);
        }
        return instance;
    }

    // ------------------------------------------------------------------
    // 路径
    // ------------------------------------------------------------------

    public static File gameDir(Context context) {
        return new File(context.getFilesDir(), GAME_SUBDIR);
    }

    public static boolean hasGameData(Context context) {
        return new File(gameDir(context), "MAPS.dat").isFile();
    }

    public File zipFile() {
        return new File(app.getFilesDir(), ZIP_NAME);
    }

    // ------------------------------------------------------------------
    // 状态（给 WebView 轮询）
    // ------------------------------------------------------------------

    public String stateJson() {
        try {
            JSONObject json = new JSONObject();
            json.put("state", state);
            json.put("stateName", stateName());
            json.put("percent", percent);
            json.put("detail", detail);
            json.put("error", errorMsg);
            json.put("downloaded", downloaded);
            json.put("total", total);
            json.put("ready", hasGameData(app));
            json.put("busy", busy);
            json.put("gameDir", gameDir(app).getAbsolutePath());
            json.put("filesDir", app.getFilesDir().getAbsolutePath());
            return json.toString();
        } catch (Exception e) {
            return "{\"state\":5,\"error\":\"" + e.getMessage() + "\"}";
        }
    }

    private String stateName() {
        switch (state) {
            case CHECKING: return "checking";
            case MISSING: return "missing";
            case DOWNLOADING: return "downloading";
            case EXTRACTING: return "extracting";
            case READY: return "ready";
            default: return "error";
        }
    }

    public void refresh() {
        if (busy) {
            return;
        }
        state = hasGameData(app) ? READY : MISSING;
        if (state == READY) {
            detail = gameDir(app).getAbsolutePath();
            errorMsg = "";
        }
    }

    // ------------------------------------------------------------------
    // 下载 + 解压
    // ------------------------------------------------------------------

    public synchronized void start(final Activity activity) {
        if (busy) {
            Log.i(TAG, "already busy");
            return;
        }
        if (hasGameData(app)) {
            state = READY;
            detail = gameDir(app).getAbsolutePath();
            return;
        }
        busy = true;
        errorMsg = "";
        percent = 0;
        downloaded = 0;
        total = 0;
        state = DOWNLOADING;
        detail = "准备下载…";

        activity.getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);

        worker = new Thread(new Runnable() {
            @Override
            public void run() {
                try {
                    download();
                    extract();
                    normalize();
                    state = READY;
                    percent = 100;
                    detail = gameDir(app).getAbsolutePath();
                    Log.i(TAG, "resources ready at " + detail);
                    deleteQuietly(zipFile());
                } catch (Exception e) {
                    errorMsg = friendlyError(e);
                    detail = "";
                    state = ERROR;
                    Log.e(TAG, "resource install failed", e);
                } finally {
                    busy = false;
                    activity.runOnUiThread(new Runnable() {
                        @Override
                        public void run() {
                            activity.getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
                        }
                    });
                }
            }
        }, "xyj-resources");
        worker.start();
    }

    private String friendlyError(Exception e) {
        String msg = e.getMessage();
        if (msg == null || msg.isEmpty()) {
            msg = e.getClass().getSimpleName();
        }
        if (e instanceof IOException) {
            return "网络/磁盘错误：" + msg + "（检查网络后点“重试”）";
        }
        return "失败：" + msg + "（点“重试”可重新开始）";
    }

    private void download() throws IOException {
        File zip = zipFile();
        File part = new File(zip.getAbsolutePath() + ".part");
        deleteQuietly(part);
        IOException last = null;

        for (String url : URLS) {
            try {
                Log.i(TAG, "download " + url);
                downloadOne(url, part);
                deleteQuietly(zip);
                if (!part.renameTo(zip)) {
                    copyFile(part, zip);
                    deleteQuietly(part);
                }
                Log.i(TAG, "download ok: " + zip.length() + " bytes");
                return;
            } catch (IOException e) {
                last = e;
                Log.w(TAG, "download failed: " + url + " -> " + e);
                deleteQuietly(part);
                downloaded = 0;
                total = 0;
                percent = 0;
            }
        }
        throw last != null ? last : new IOException("没有可用的下载地址");
    }

    private void downloadOne(String url, File part) throws IOException {
        HttpURLConnection conn = null;
        InputStream in = null;
        OutputStream out = null;
        try {
            URL u = new URL(url);
            conn = (HttpURLConnection) u.openConnection();
            conn.setInstanceFollowRedirects(true);
            conn.setConnectTimeout(20000);
            conn.setReadTimeout(45000);
            conn.setRequestProperty("User-Agent", "xyj-android/1.0");
            conn.setRequestProperty("Accept-Encoding", "identity");
            int code = conn.getResponseCode();
            if (code != HttpURLConnection.HTTP_OK) {
                throw new IOException("HTTP " + code + " " + conn.getResponseMessage());
            }
            total = conn.getContentLengthLong();
            in = new BufferedInputStream(conn.getInputStream(), 1 << 16);
            out = new BufferedOutputStream(new FileOutputStream(part), 1 << 16);

            byte[] buffer = new byte[1 << 16];
            long lastUpdate = 0;
            int read;
            downloaded = 0;
            state = DOWNLOADING;
            while ((read = in.read(buffer)) > 0) {
                out.write(buffer, 0, read);
                downloaded += read;
                if (total > 0) {
                    percent = (int) Math.min(100, downloaded * 100 / total);
                }
                long now = System.currentTimeMillis();
                if (now - lastUpdate > 400) {
                    lastUpdate = now;
                    if (total > 0) {
                        detail = String.format(Locale.US, "下载中 %.2f / %.2f GB", downloaded / 1073741824.0, total / 1073741824.0);
                    } else {
                        detail = String.format(Locale.US, "下载中 %.2f GB", downloaded / 1073741824.0);
                    }
                }
            }
            out.flush();
            if (total > 0 && downloaded != total) {
                throw new IOException("下载不完整：" + downloaded + " / " + total);
            }
            // gh-proxy 有时会用 200 返回一个 HTML 错误页；不是 ZIP 就换下一个源。
            FileInputStream check = new FileInputStream(part);
            try {
                byte[] magic = new byte[4];
                int n = check.read(magic);
                if (n != 4 || magic[0] != 'P' || magic[1] != 'K') {
                    throw new IOException("下载到的不是 ZIP（可能是代理错误页）");
                }
            } finally {
                check.close();
            }
        } finally {
            closeQuietly(out);
            closeQuietly(in);
            if (conn != null) {
                conn.disconnect();
            }
        }
    }

    // ------------------------------------------------------------------
    // 解压
    // ------------------------------------------------------------------

    private void extract() throws IOException {
        File zip = zipFile();
        if (!zip.isFile()) {
            throw new IOException("下载文件不存在：" + zip);
        }
        File root = new File(app.getFilesDir(), "game");
        deleteRecursively(root);
        if (!root.mkdirs() && !root.isDirectory()) {
            throw new IOException("无法创建 " + root);
        }

        state = EXTRACTING;
        percent = 0;
        detail = "解压中…";

        Charset charset = detectCharset(zip);
        Log.i(TAG, "extract " + zip + " charset=" + charset);

        ZipFile zf = new ZipFile(zip, charset);
        try {
            List<ZipEntry> entries = new ArrayList<>();
            long totalBytes = 0;
            Enumeration<? extends ZipEntry> en = zf.entries();
            while (en.hasMoreElements()) {
                ZipEntry e = en.nextElement();
                entries.add(e);
                if (e.getSize() > 0) {
                    totalBytes += e.getSize();
                }
            }
            long done = 0;
            int doneCount = 0;
            byte[] buffer = new byte[1 << 16];

            for (ZipEntry e : entries) {
                String name = e.getName().replace('\\', '/');
                if (name.contains("..")) {
                    continue;
                }
                File out = new File(root, name);
                if (e.isDirectory()) {
                    out.mkdirs();
                    continue;
                }
                File parent = out.getParentFile();
                if (parent != null && !parent.isDirectory() && !parent.mkdirs()) {
                    throw new IOException("无法创建目录 " + parent);
                }
                InputStream in = null;
                OutputStream os = null;
                try {
                    in = new BufferedInputStream(zf.getInputStream(e), 1 << 16);
                    os = new BufferedOutputStream(new FileOutputStream(out), 1 << 16);
                    int read;
                    while ((read = in.read(buffer)) > 0) {
                        os.write(buffer, 0, read);
                        done += read;
                    }
                } finally {
                    closeQuietly(os);
                    closeQuietly(in);
                }
                doneCount++;
                if (totalBytes > 0) {
                    percent = (int) Math.min(99, done * 100 / totalBytes);
                } else {
                    percent = (int) Math.min(99, doneCount * 100L / Math.max(1, entries.size()));
                }
                if ((doneCount % 40) == 0) {
                    detail = "解压中 " + percent + "%（" + doneCount + " 个文件）";
                }
            }
        } finally {
            zf.close();
        }
        Log.i(TAG, "extract done");
    }

    /** ZIP 里若是 GBK 文件名（老的中文压缩包），UTF-8 解出来会出现 U+FFFD。 */
    private Charset detectCharset(File zip) {
        try {
            ZipFile zf = new ZipFile(zip, Charset.forName("UTF-8"));
            try {
                Enumeration<? extends ZipEntry> en = zf.entries();
                while (en.hasMoreElements()) {
                    if (en.nextElement().getName().indexOf('\uFFFD') >= 0) {
                        return Charset.forName("GBK");
                    }
                }
            } finally {
                zf.close();
            }
        } catch (Exception ignored) {
        }
        return Charset.forName("UTF-8");
    }

    // ------------------------------------------------------------------
    // 解压后把数据摆成 A3 认的布局
    // ------------------------------------------------------------------

    private void normalize() throws IOException {
        File root = new File(app.getFilesDir(), "game");
        File found = findGameDir(root, 0, 6);
        File target = gameDir(app);

        if (found != null && !found.getAbsoluteFile().equals(target.getAbsoluteFile())) {
            Log.i(TAG, "normalize " + found + " -> " + target);
            File parent = target.getParentFile();
            if (parent != null && !parent.isDirectory() && !parent.mkdirs()) {
                throw new IOException("无法创建 " + parent);
            }
            if (target.exists()) {
                deleteRecursively(target);
            }
            if (!found.renameTo(target)) {
                copyRecursively(found, target);
                deleteRecursively(found);
            }
            // 视频目录是 swd3e 的兄弟目录
            File video = new File(found.getParentFile(), "video");
            File targetVideo = new File(target.getParentFile(), "video");
            if (video.isDirectory() && !targetVideo.exists()) {
                if (!video.renameTo(targetVideo)) {
                    copyRecursively(video, targetVideo);
                    deleteRecursively(video);
                }
            }
        } else if (found == null) {
            throw new IOException("解压完成但没找到 MAPS.dat（游戏数据目录）");
        }

        if (!new File(target, "MAPS.dat").isFile()) {
            throw new IOException("游戏数据不完整：缺少 MAPS.dat");
        }
        File video = new File(target.getParentFile(), "video");
        Log.i(TAG, "data dir = " + target + " video=" + (video.isDirectory() ? video : "missing"));
    }

    private File findGameDir(File dir, int depth, int maxDepth) {
        if (depth > maxDepth || !dir.isDirectory()) {
            return null;
        }
        if (new File(dir, "MAPS.dat").isFile()) {
            return dir;
        }
        File[] children = dir.listFiles();
        if (children == null) {
            return null;
        }
        for (File child : children) {
            if (child.isDirectory()) {
                File found = findGameDir(child, depth + 1, maxDepth);
                if (found != null) {
                    return found;
                }
            }
        }
        return null;
    }

    // ------------------------------------------------------------------
    // 删除 / 资源复制
    // ------------------------------------------------------------------

    public synchronized void deleteAll() {
        if (busy) {
            return;
        }
        File root = new File(app.getFilesDir(), "game");
        deleteRecursively(root);
        deleteQuietly(zipFile());
        deleteQuietly(new File(zipFile().getAbsolutePath() + ".part"));
        percent = 0;
        downloaded = 0;
        total = 0;
        detail = "";
        errorMsg = "";
        state = MISSING;
        Log.i(TAG, "resources deleted");
    }

    /** 把 APK assets 里的 font.bin / asset/launcher 拷到 filesDir/asset（A3 的 AssetDirectory() 指向这里）。 */
    public synchronized void installAssets() {
        try {
            File assetDir = new File(app.getFilesDir(), "asset");
            File font = new File(assetDir, "font.bin");
            File launcher = new File(assetDir, "launcher");
            if (font.isFile() && font.length() > 100000 && launcher.isDirectory()) {
                return;
            }
            if (!assetDir.isDirectory() && !assetDir.mkdirs()) {
                Log.w(TAG, "cannot create " + assetDir);
                return;
            }
            copyAsset("asset/font.bin", font);
            String[] names = app.getAssets().list("asset/launcher");
            if (names != null) {
                if (!launcher.isDirectory() && !launcher.mkdirs()) {
                    return;
                }
                for (String name : names) {
                    copyAsset("asset/launcher/" + name, new File(launcher, name));
                }
            }
            Log.i(TAG, "assets installed to " + assetDir);
        } catch (Exception e) {
            Log.w(TAG, "installAssets failed", e);
        }
    }

    private void copyAsset(String name, File out) throws IOException {
        InputStream in = null;
        OutputStream os = null;
        try {
            in = app.getAssets().open(name);
            os = new BufferedOutputStream(new FileOutputStream(out), 1 << 16);
            byte[] buffer = new byte[1 << 16];
            int read;
            while ((read = in.read(buffer)) > 0) {
                os.write(buffer, 0, read);
            }
        } finally {
            closeQuietly(os);
            closeQuietly(in);
        }
    }

    // ------------------------------------------------------------------
    // 杂项
    // ------------------------------------------------------------------

    private static void closeQuietly(java.io.Closeable c) {
        if (c != null) {
            try {
                c.close();
            } catch (IOException ignored) {
            }
        }
    }

    private static void deleteQuietly(File file) {
        try {
            if (file != null && file.exists()) {
                file.delete();
            }
        } catch (Exception ignored) {
        }
    }

    public static void deleteRecursively(File file) {
        if (file == null || !file.exists()) {
            return;
        }
        File[] children = file.listFiles();
        if (children != null) {
            for (File child : children) {
                deleteRecursively(child);
            }
        }
        if (!file.delete()) {
            Log.w(TAG, "cannot delete " + file);
        }
    }

    private static void copyFile(File from, File to) throws IOException {
        InputStream in = null;
        OutputStream out = null;
        try {
            in = new BufferedInputStream(new FileInputStream(from), 1 << 16);
            out = new BufferedOutputStream(new FileOutputStream(to), 1 << 16);
            byte[] buffer = new byte[1 << 16];
            int read;
            while ((read = in.read(buffer)) > 0) {
                out.write(buffer, 0, read);
            }
        } finally {
            closeQuietly(out);
            closeQuietly(in);
        }
    }

    private static void copyRecursively(File from, File to) throws IOException {
        if (from.isDirectory()) {
            if (!to.isDirectory() && !to.mkdirs()) {
                throw new IOException("无法创建 " + to);
            }
            File[] children = from.listFiles();
            if (children != null) {
                for (File child : children) {
                    copyRecursively(child, new File(to, child.getName()));
                }
            }
        } else {
            File parent = to.getParentFile();
            if (parent != null && !parent.isDirectory() && !parent.mkdirs()) {
                throw new IOException("无法创建 " + parent);
            }
            copyFile(from, to);
        }
    }

    public static String logTail(Context context, int maxBytes) {
        try {
            File logs = new File(context.getFilesDir(), "logs");
            File[] files = logs.listFiles();
            if (files == null || files.length == 0) {
                return "(还没有日志：先进一次游戏)";
            }
            File engine = null;
            File latest = null;
            File ui = null;
            for (File f : files) {
                if (!f.isFile()) {
                    continue;
                }
                if (latest == null || f.lastModified() > latest.lastModified()) {
                    latest = f;
                }
                String name = f.getName();
                if (name.startsWith("swd3er")) {
                    if (engine == null || f.lastModified() > engine.lastModified()) {
                        engine = f;
                    }
                } else if (name.equals("android-ui.log")) {
                    ui = f;
                }
            }
            File primary = engine != null ? engine : latest;
            if (primary == null) {
                return "(没有日志文件)";
            }
            StringBuilder out = new StringBuilder();
            out.append(primary.getName()).append('\n').append(tail(primary, maxBytes));
            if (ui != null) {
                out.append("\n\n--- android-ui.log ---\n").append(tail(ui, Math.min(maxBytes, 6000)));
            }
            return out.toString();
        } catch (Exception e) {
            return "读取日志失败：" + e;
        }
    }

    private static String tail(File file, int maxBytes) throws IOException {
        long len = file.length();
        long start = Math.max(0, len - maxBytes);
        FileInputStream in = new FileInputStream(file);
        try {
            long skipped = 0;
            while (skipped < start) {
                long n = in.skip(start - skipped);
                if (n <= 0) {
                    break;
                }
                skipped += n;
            }
            byte[] data = new byte[(int) Math.min(maxBytes, len - skipped)];
            int off = 0;
            int read;
            while (off < data.length && (read = in.read(data, off, data.length - off)) > 0) {
                off += read;
            }
            return new String(data, 0, off, "UTF-8");
        } finally {
            in.close();
        }
    }
}
