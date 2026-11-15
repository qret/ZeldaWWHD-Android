package org.wwhdrecomp.app;

import java.util.Locale;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * Pure version comparison and release metadata parsing helpers (no Android runtime dependencies
 * so they can be verified directly on the host JVM as well as on the device).
 */
final class UpdateCheckLogic {
    private static final Pattern TAG_VERSION_RE = Pattern.compile("^v?(\\d+(?:\\.\\d+)*)(?:-([0-9A-Za-z.-]+))?(?:\\+.*)?$");
    private static final Pattern SHA256_LINE_RE = Pattern.compile("sha256[^:\\r\\n]*:\\s*`?([0-9a-fA-F]{64})`?", Pattern.CASE_INSENSITIVE);
    private static final Pattern SHA256_ANY_RE = Pattern.compile("\\b([0-9a-fA-F]{64})\\b");
    private static final Pattern REDIRECT_TAG_RE = Pattern.compile("/releases/tag/([^/?#]+)");

    private UpdateCheckLogic() {}

    static String normalizeTag(String raw) {
        if (raw == null) return "";
        String t = raw.trim();
        if (t.startsWith("v") || t.startsWith("V")) t = t.substring(1);
        return t.trim();
    }

    static String displayTag(String raw) {
        String norm = normalizeTag(raw);
        return norm.isEmpty() ? "" : "v" + norm;
    }

    /**
     * Compares two semantic version strings (e.g. "1.0.0" and "v1.0.1" or "1.1.0-beta").
     * Returns > 0 if `candidate` is newer than `current`, 0 if equal, < 0 if older.
     */
    static int compareVersions(String candidate, String current) {
        ParsedVersion a = parseVersion(candidate);
        ParsedVersion b = parseVersion(current);
        if (a == null && b == null) return 0;
        if (a == null) return -1;
        if (b == null) return 1;
        int len = Math.max(a.nums.length, b.nums.length);
        for (int i = 0; i < len; i++) {
            int va = i < a.nums.length ? a.nums[i] : 0;
            int vb = i < b.nums.length ? b.nums[i] : 0;
            if (va != vb) return Integer.compare(va, vb);
        }
        boolean aPre = a.pre != null && !a.pre.isEmpty();
        boolean bPre = b.pre != null && !b.pre.isEmpty();
        if (!aPre && bPre) return 1;
        if (aPre && !bPre) return -1;
        if (aPre) return a.pre.compareToIgnoreCase(b.pre);
        return 0;
    }

    static boolean isNewer(String candidate, String current) {
        return compareVersions(candidate, current) > 0;
    }

    static String extractSha256(String assetDigest, String releaseBody) {
        if (assetDigest != null) {
            String d = assetDigest.trim();
            if (d.toLowerCase(Locale.ROOT).startsWith("sha256:")) d = d.substring(7).trim();
            if (d.matches("[0-9a-fA-F]{64}")) return d.toLowerCase(Locale.ROOT);
        }
        if (releaseBody != null) {
            Matcher m = SHA256_LINE_RE.matcher(releaseBody);
            if (m.find()) return m.group(1).toLowerCase(Locale.ROOT);
            Matcher m2 = SHA256_ANY_RE.matcher(releaseBody);
            if (m2.find()) return m2.group(1).toLowerCase(Locale.ROOT);
        }
        return null;
    }

    static String parseTagFromLocation(String locationUrl) {
        if (locationUrl == null) return null;
        Matcher m = REDIRECT_TAG_RE.matcher(locationUrl);
        return m.find() ? m.group(1).trim() : null;
    }

    static String summarizeNotes(String body, int maxChars) {
        if (body == null) return "";
        StringBuilder out = new StringBuilder();
        for (String line : body.split("\\r?\\n")) {
            String s = line.trim();
            if (s.equals("---") || s.toLowerCase(Locale.ROOT).startsWith("sha256 ")) continue;
            if (out.length() > 0 && !s.isEmpty()) out.append('\n');
            if (!s.isEmpty()) out.append(s);
            if (out.length() >= maxChars) break;
        }
        String text = out.toString().trim();
        if (text.length() > maxChars) text = text.substring(0, Math.max(0, maxChars - 1)).trim() + "\u2026";
        return text;
    }

    static String formatBytes(long bytes) {
        if (bytes < 0) return "?";
        if (bytes < 1024) return bytes + " B";
        double kb = bytes / 1024.0;
        if (kb < 1024.0) return String.format(Locale.US, "%.0f KB", kb);
        double mb = kb / 1024.0;
        return String.format(Locale.US, "%.1f MB", mb);
    }

    private static final class ParsedVersion {
        final int[] nums;
        final String pre;

        ParsedVersion(int[] nums, String pre) {
            this.nums = nums;
            this.pre = pre;
        }
    }

    private static ParsedVersion parseVersion(String raw) {
        if (raw == null) return null;
        String s = raw.trim();
        if (s.isEmpty()) return null;
        Matcher m = TAG_VERSION_RE.matcher(s);
        if (!m.matches()) return null;
        String[] parts = m.group(1).split("\\.");
        int[] nums = new int[parts.length];
        for (int i = 0; i < parts.length; i++) {
            try {
                nums[i] = Integer.parseInt(parts[i]);
            } catch (NumberFormatException e) {
                return null;
            }
        }
        return new ParsedVersion(nums, m.group(2));
    }
}
