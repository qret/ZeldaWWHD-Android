package org.wwhdrecomp.app;

import android.content.ActivityNotFoundException;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.net.Uri;
import android.provider.Settings;
import android.util.Log;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.BufferedInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.Locale;
import java.util.concurrent.atomic.AtomicBoolean;

/**
 * Checks GitHub Releases for newer APKs, verifies SHA-256 when provided,
 * downloads with progress inside GameDialog, and hands the APK to Android's installer.
 */
final class AppUpdater {
    private static final String TAG = "WWHDUpdates";

    static final String PREF_AUTO_CHECK = "auto_update_check";
    static final String PREF_LAST_CHECK_MS = "update_last_check_ms";
    static final String PREF_CACHED_TAG = "update_cached_tag";
    static final String PREF_SKIPPED_TAG = "update_skipped_tag";

    private static final long AUTO_CHECK_INTERVAL_MS = 12L * 60 * 60 * 1000L;
    private static final int CONNECT_TIMEOUT_MS = 10_000;
    private static final int READ_TIMEOUT_MS = 20_000;
    private static final int MAX_REDIRECTS = 5;
    private static final String UPDATE_FILE_NAME = "ZeldaWWHD-Android-update.apk";

    private static boolean autoCheckedThisRun;
    private static File pendingInstallApk;

    private AppUpdater() {}

    static File updateDir(Context c) { return new File(c.getCacheDir(), "updates"); }

    static boolean isUpdateFileName(String name) { return UPDATE_FILE_NAME.equals(name); }

    static boolean isAutoCheckEnabled(SharedPreferences prefs) {
        return prefs.getBoolean(PREF_AUTO_CHECK, true);
    }

    static String statusSummary(Context c, SharedPreferences prefs) {
        String cached = prefs.getString(PREF_CACHED_TAG, "");
        if (!cached.isEmpty() && UpdateCheckLogic.isNewer(cached, BuildConfig.VERSION_NAME)) {
            return c.getString(R.string.update_status_available, UpdateCheckLogic.displayTag(cached));
        }
        return c.getString(R.string.update_status_current, UpdateCheckLogic.displayTag(BuildConfig.VERSION_NAME));
    }

    static void maybeCheckOnStart(MainActivity a) {
        if (autoCheckedThisRun) return;
        autoCheckedThisRun = true;
        if (!isAutoCheckEnabled(a.prefs)) return;
        long last = a.prefs.getLong(PREF_LAST_CHECK_MS, 0L);
        long now = System.currentTimeMillis();
        if (last > 0 && now - last < AUTO_CHECK_INTERVAL_MS) return;
        runCheck(a, true, new AtomicBoolean(false), null);
    }

    static void checkNow(MainActivity a) {
        AtomicBoolean canceled = new AtomicBoolean(false);
        GameDialog progress = new GameDialog(a)
                .title(R.string.update_title)
                .message(R.string.update_checking)
                .cancelable(true)
                .button(android.R.string.cancel, () -> canceled.set(true));
        progress.setOnCancelListener(d -> canceled.set(true));
        progress.show();
        runCheck(a, false, canceled, progress);
    }

    static void onResume(MainActivity a) {
        File apk = pendingInstallApk;
        if (apk == null || !apk.isFile()) return;
        if (a.getPackageManager().canRequestPackageInstalls()) {
            pendingInstallApk = null;
            launchInstaller(a, apk);
        }
    }

    private static void runCheck(MainActivity a, boolean silent, AtomicBoolean canceled, GameDialog progressDialog) {
        new Thread(() -> {
            CheckOutcome outcome = fetchLatest(a);
            if (canceled.get()) return;
            a.runOnUiThread(() -> {
                if (progressDialog != null && progressDialog.isShowing()) progressDialog.dismiss();
                if (a.isFinishing() || a.isDestroyed() || canceled.get()) return;
                if (outcome.release != null) {
                    a.prefs.edit()
                            .putLong(PREF_LAST_CHECK_MS, System.currentTimeMillis())
                            .putString(PREF_CACHED_TAG, outcome.release.tag)
                            .apply();
                    if (UpdateCheckLogic.isNewer(outcome.release.tag, BuildConfig.VERSION_NAME)) {
                        String skipped = a.prefs.getString(PREF_SKIPPED_TAG, "");
                        if (silent && outcome.release.tag.equalsIgnoreCase(skipped)) return;
                        showAvailableDialog(a, outcome.release, silent);
                    } else if (!silent) {
                        new GameDialog(a)
                                .title(R.string.update_title)
                                .message(a.getString(R.string.update_up_to_date,
                                        UpdateCheckLogic.displayTag(BuildConfig.VERSION_NAME)))
                                .button(R.string.opt_ok, null)
                                .show();
                    }
                } else if (!silent) {
                    String msg = outcome.notFound
                            ? a.getString(R.string.update_not_published)
                            : a.getString(R.string.update_check_failed, outcome.error != null ? outcome.error : "unknown");
                    new GameDialog(a)
                            .title(R.string.update_title)
                            .message(msg)
                            .button(R.string.opt_ok, null)
                            .show();
                }
            });
        }, "wwhd-update-check").start();
    }

    private static void showAvailableDialog(MainActivity a, ReleaseInfo r, boolean silent) {
        StringBuilder msg = new StringBuilder();
        msg.append(a.getString(R.string.update_available_body,
                UpdateCheckLogic.displayTag(r.tag),
                UpdateCheckLogic.displayTag(BuildConfig.VERSION_NAME),
                r.expectedSize > 0 ? UpdateCheckLogic.formatBytes(r.expectedSize) : a.getString(R.string.update_size_unknown)));
        String notes = UpdateCheckLogic.summarizeNotes(r.notes, 700);
        if (!notes.isEmpty()) msg.append("\n\n").append(notes);
        GameDialog d = new GameDialog(a)
                .title(a.getString(R.string.update_available_title, UpdateCheckLogic.displayTag(r.tag)))
                .message(msg.toString());
        if (silent) {
            d.button(R.string.update_skip_version, () ->
                    a.prefs.edit().putString(PREF_SKIPPED_TAG, r.tag).apply());
        }
        d.button(R.string.update_later, null);
        if (r.apkUrl != null && !r.apkUrl.isEmpty()) {
            d.button(R.string.update_install_now, () -> downloadAndInstall(a, r));
        } else if (r.htmlUrl != null && !r.htmlUrl.isEmpty()) {
            d.button(R.string.update_open_page, () -> openBrowser(a, r.htmlUrl));
        }
        d.show();
    }

    private static void downloadAndInstall(MainActivity a, ReleaseInfo r) {
        AtomicBoolean canceled = new AtomicBoolean(false);
        GameDialog dlg = new GameDialog(a)
                .title(a.getString(R.string.update_title))
                .message(a.getString(R.string.update_downloading, UpdateCheckLogic.displayTag(r.tag), 0, ""))
                .cancelable(false)
                .button(android.R.string.cancel, () -> canceled.set(true));
        dlg.show();

        new Thread(() -> {
            File dir = updateDir(a);
            //noinspection ResultOfMethodCallIgnored
            dir.mkdirs();
            cleanupDir(dir);
            File part = new File(dir, UPDATE_FILE_NAME + ".part");
            File target = new File(dir, UPDATE_FILE_NAME);
            String err = null;
            HttpURLConnection conn = null;
            try {
                conn = openFollowingRedirects(r.apkUrl, false);
                int code = conn.getResponseCode();
                if (code < 200 || code >= 300) {
                    throw new IOException("HTTP " + code);
                }
                long total = conn.getContentLengthLong();
                if (total <= 0) total = r.expectedSize;
                MessageDigest md = MessageDigest.getInstance("SHA-256");
                byte[] buf = new byte[32 * 1024];
                long downloaded = 0;
                long lastUiUpdate = 0;
                try (InputStream in = new BufferedInputStream(conn.getInputStream());
                     FileOutputStream out = new FileOutputStream(part)) {
                    int n;
                    while ((n = in.read(buf)) != -1) {
                        if (canceled.get()) break;
                        out.write(buf, 0, n);
                        md.update(buf, 0, n);
                        downloaded += n;
                        long now = System.currentTimeMillis();
                        if (now - lastUiUpdate >= 200) {
                            lastUiUpdate = now;
                            final long dl = downloaded;
                            final long tot = total;
                            a.runOnUiThread(() -> {
                                if (!dlg.isShowing() || canceled.get()) return;
                                int pct = tot > 0 ? (int) Math.min(100, (dl * 100L) / tot) : 0;
                                String sizes = tot > 0
                                        ? UpdateCheckLogic.formatBytes(dl) + " / " + UpdateCheckLogic.formatBytes(tot)
                                        : UpdateCheckLogic.formatBytes(dl);
                                dlg.setMessage(a.getString(R.string.update_downloading,
                                        UpdateCheckLogic.displayTag(r.tag), pct, sizes));
                            });
                        }
                    }
                    out.flush();
                }
                if (canceled.get()) {
                    //noinspection ResultOfMethodCallIgnored
                    part.delete();
                    a.runOnUiThread(() -> { if (dlg.isShowing()) dlg.dismiss(); });
                    return;
                }
                if (downloaded <= 0 || (r.expectedSize > 0 && downloaded != r.expectedSize)) {
                    throw new IOException("incomplete download (" + downloaded + " B)");
                }
                if (r.sha256 != null) {
                    String actualSha = toHex(md.digest());
                    if (!r.sha256.equalsIgnoreCase(actualSha)) {
                        throw new IOException(a.getString(R.string.update_bad_checksum));
                    }
                }
                if (target.exists() && !target.delete()) {
                    throw new IOException("cannot replace cached update file");
                }
                if (!part.renameTo(target)) {
                    throw new IOException("cannot finalize update file");
                }
            } catch (Exception e) {
                Log.w(TAG, "update download failed", e);
                //noinspection ResultOfMethodCallIgnored
                part.delete();
                err = e.getMessage() != null ? e.getMessage() : e.getClass().getSimpleName();
            } finally {
                if (conn != null) conn.disconnect();
            }

            final String finalErr = err;
            a.runOnUiThread(() -> {
                if (dlg.isShowing()) dlg.dismiss();
                if (a.isFinishing() || a.isDestroyed() || canceled.get()) return;
                if (finalErr != null) {
                    GameDialog fail = new GameDialog(a)
                            .title(R.string.update_title)
                            .message(a.getString(R.string.update_download_failed, finalErr))
                            .button(R.string.opt_ok, null);
                    if (r.htmlUrl != null && !r.htmlUrl.isEmpty()) {
                        fail.button(R.string.update_open_page, () -> openBrowser(a, r.htmlUrl));
                    }
                    fail.show();
                } else {
                    launchInstaller(a, target);
                }
            });
        }, "wwhd-update-dl").start();
    }

    private static void launchInstaller(MainActivity a, File apk) {
        if (!a.getPackageManager().canRequestPackageInstalls()) {
            pendingInstallApk = apk;
            new GameDialog(a)
                    .title(R.string.update_title)
                    .message(R.string.update_permission_needed)
                    .button(android.R.string.cancel, () -> pendingInstallApk = null)
                    .button(R.string.update_open_settings, () -> {
                        try {
                            Intent i = new Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES,
                                    Uri.parse("package:" + a.getPackageName()));
                            a.startActivity(i);
                        } catch (ActivityNotFoundException e) {
                            pendingInstallApk = null;
                            Log.w(TAG, "cannot open unknown sources settings", e);
                        }
                    })
                    .show();
            return;
        }
        try {
            Uri uri = AppUpdateProvider.uri(a, apk);
            Intent intent = new Intent(Intent.ACTION_VIEW);
            intent.setDataAndType(uri, "application/vnd.android.package-archive");
            intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_ACTIVITY_NEW_TASK);
            a.startActivity(intent);
        } catch (Exception e) {
            Log.w(TAG, "installer launch failed", e);
            new GameDialog(a)
                    .title(R.string.update_title)
                    .message(a.getString(R.string.update_install_failed,
                            e.getMessage() != null ? e.getMessage() : e.getClass().getSimpleName()))
                    .button(R.string.opt_ok, null)
                    .show();
        }
    }

    private static CheckOutcome fetchLatest(Context c) {
        String repo = BuildConfig.GITHUB_REPO;
        if (repo == null || repo.isEmpty() || !repo.contains("/")) {
            return CheckOutcome.error("repository not configured");
        }
        String apiUrl = "https://api.github.com/repos/" + repo + "/releases/latest";
        HttpURLConnection conn = null;
        try {
            conn = openFollowingRedirects(apiUrl, true);
            int code = conn.getResponseCode();
            if (code == 404) return CheckOutcome.notFound();
            if (code == 403 || code == 429) {
                conn.disconnect();
                conn = null;
                return fetchLatestViaRedirect(repo);
            }
            if (code < 200 || code >= 300) return CheckOutcome.error("HTTP " + code);
            String jsonText = readUtf8(conn.getInputStream());
            JSONObject obj = new JSONObject(jsonText);
            String tag = obj.optString("tag_name", "");
            if (tag.isEmpty()) return CheckOutcome.error("missing tag_name");
            String htmlUrl = obj.optString("html_url", "https://github.com/" + repo + "/releases/tag/" + tag);
            String body = obj.optString("body", "");
            String apkUrl = null;
            long apkSize = -1;
            String digest = null;
            JSONArray assets = obj.optJSONArray("assets");
            if (assets != null) {
                JSONObject preferred = null;
                JSONObject firstApk = null;
                for (int i = 0; i < assets.length(); i++) {
                    JSONObject a = assets.optJSONObject(i);
                    if (a == null) continue;
                    String name = a.optString("name", "");
                    if (BuildConfig.RELEASE_APK_NAME.equalsIgnoreCase(name)) {
                        preferred = a;
                        break;
                    }
                    if (firstApk == null && name.toLowerCase(Locale.ROOT).endsWith(".apk")) {
                        firstApk = a;
                    }
                }
                JSONObject chosen = preferred != null ? preferred : firstApk;
                if (chosen != null) {
                    apkUrl = chosen.optString("browser_download_url", "");
                    apkSize = chosen.optLong("size", -1);
                    digest = chosen.optString("digest", "");
                }
            }
            String sha256 = UpdateCheckLogic.extractSha256(digest, body);
            return CheckOutcome.found(new ReleaseInfo(tag, htmlUrl, body, apkUrl, apkSize, sha256));
        } catch (Exception e) {
            Log.w(TAG, "GitHub API update check failed, trying redirect fallback", e);
            if (conn != null) {
                conn.disconnect();
                conn = null;
            }
            CheckOutcome fb = fetchLatestViaRedirect(repo);
            if (fb.release != null || fb.notFound) return fb;
            return CheckOutcome.error(e.getMessage() != null ? e.getMessage() : e.getClass().getSimpleName());
        } finally {
            if (conn != null) conn.disconnect();
        }
    }

    private static CheckOutcome fetchLatestViaRedirect(String repo) {
        HttpURLConnection conn = null;
        try {
            URL url = new URL("https://github.com/" + repo + "/releases/latest");
            conn = (HttpURLConnection) url.openConnection();
            conn.setInstanceFollowRedirects(false);
            conn.setRequestMethod("HEAD");
            conn.setConnectTimeout(CONNECT_TIMEOUT_MS);
            conn.setReadTimeout(READ_TIMEOUT_MS);
            conn.setRequestProperty("User-Agent", userAgent());
            int code = conn.getResponseCode();
            if (code == 404) return CheckOutcome.notFound();
            String loc = conn.getHeaderField("Location");
            String tag = UpdateCheckLogic.parseTagFromLocation(loc);
            if (tag == null || tag.isEmpty()) {
                return CheckOutcome.error("HTTP " + code);
            }
            String htmlUrl = "https://github.com/" + repo + "/releases/tag/" + tag;
            String apkUrl = "https://github.com/" + repo + "/releases/download/" + tag + "/" + BuildConfig.RELEASE_APK_NAME;
            return CheckOutcome.found(new ReleaseInfo(tag, htmlUrl, "", apkUrl, -1, null));
        } catch (Exception e) {
            return CheckOutcome.error(e.getMessage() != null ? e.getMessage() : e.getClass().getSimpleName());
        } finally {
            if (conn != null) conn.disconnect();
        }
    }

    private static HttpURLConnection openFollowingRedirects(String urlStr, boolean api) throws IOException {
        String current = urlStr;
        for (int i = 0; i <= MAX_REDIRECTS; i++) {
            HttpURLConnection conn = (HttpURLConnection) new URL(current).openConnection();
            conn.setInstanceFollowRedirects(false);
            conn.setConnectTimeout(CONNECT_TIMEOUT_MS);
            conn.setReadTimeout(READ_TIMEOUT_MS);
            conn.setRequestProperty("User-Agent", userAgent());
            if (api) conn.setRequestProperty("Accept", "application/vnd.github+json");
            int code = conn.getResponseCode();
            if (code == HttpURLConnection.HTTP_MOVED_PERM || code == HttpURLConnection.HTTP_MOVED_TEMP
                    || code == HttpURLConnection.HTTP_SEE_OTHER || code == 307 || code == 308) {
                String loc = conn.getHeaderField("Location");
                conn.disconnect();
                if (loc == null || loc.isEmpty()) throw new IOException("redirect without Location");
                current = new URL(new URL(current), loc).toString();
                continue;
            }
            return conn;
        }
        throw new IOException("too many redirects");
    }

    private static String userAgent() {
        return "ZeldaWWHD-Android/" + BuildConfig.VERSION_NAME;
    }

    private static String readUtf8(InputStream in) throws IOException {
        try (InputStream s = in) {
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] buf = new byte[4096];
            int n;
            while ((n = s.read(buf)) != -1) out.write(buf, 0, n);
            return new String(out.toByteArray(), StandardCharsets.UTF_8);
        }
    }

    private static String toHex(byte[] bytes) {
        StringBuilder sb = new StringBuilder(bytes.length * 2);
        for (byte b : bytes) sb.append(String.format(Locale.ROOT, "%02x", b & 0xff));
        return sb.toString();
    }

    private static void cleanupDir(File dir) {
        File[] files = dir.listFiles();
        if (files == null) return;
        for (File f : files) {
            if (f.isFile()) {
                //noinspection ResultOfMethodCallIgnored
                f.delete();
            }
        }
    }

    private static void openBrowser(MainActivity a, String url) {
        try {
            a.startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(url)));
        } catch (ActivityNotFoundException e) {
            Log.w(TAG, "cannot open browser for " + url, e);
        }
    }

    private static final class ReleaseInfo {
        final String tag;
        final String htmlUrl;
        final String notes;
        final String apkUrl;
        final long expectedSize;
        final String sha256;

        ReleaseInfo(String tag, String htmlUrl, String notes, String apkUrl, long expectedSize, String sha256) {
            this.tag = tag;
            this.htmlUrl = htmlUrl;
            this.notes = notes;
            this.apkUrl = apkUrl;
            this.expectedSize = expectedSize;
            this.sha256 = sha256;
        }
    }

    private static final class CheckOutcome {
        final ReleaseInfo release;
        final boolean notFound;
        final String error;

        private CheckOutcome(ReleaseInfo release, boolean notFound, String error) {
            this.release = release;
            this.notFound = notFound;
            this.error = error;
        }

        static CheckOutcome found(ReleaseInfo r) { return new CheckOutcome(r, false, null); }
        static CheckOutcome notFound() { return new CheckOutcome(null, true, null); }
        static CheckOutcome error(String msg) { return new CheckOutcome(null, false, msg); }
    }
}
