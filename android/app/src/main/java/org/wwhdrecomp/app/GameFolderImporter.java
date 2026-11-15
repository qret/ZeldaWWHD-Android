package org.wwhdrecomp.app;

import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.provider.DocumentsContract;
import android.util.Log;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Deque;
import java.util.List;
import java.util.Locale;
import java.util.function.BooleanSupplier;

/**
 * Imports an already-extracted Wii U game folder (code/, content/, meta/) from a user-picked
 * SAF directory tree or from a manually copied subfolder under game/ or import/.
 */
final class GameFolderImporter {
    private static final String TAG = "wwhd";
    private static final String[] PROJECTION = {
            DocumentsContract.Document.COLUMN_DOCUMENT_ID,
            DocumentsContract.Document.COLUMN_DISPLAY_NAME,
            DocumentsContract.Document.COLUMN_MIME_TYPE,
            DocumentsContract.Document.COLUMN_SIZE
    };

    private static volatile boolean active;
    private static volatile long bytesDone;
    private static volatile long bytesTotal;

    private GameFolderImporter() {}

    static boolean hasFolderPicker(Context c) {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
        return i.resolveActivity(c.getPackageManager()) != null;
    }

    static boolean isActive() { return active; }

    static long[] progress() { return new long[] {bytesDone, bytesTotal}; }

    static final class InvalidFolderException extends IOException {
        InvalidFolderException(String message) { super(message); }
    }

    static final class Entry {
        final String docId;
        final String relPath;
        final long size;

        Entry(String docId, String relPath, long size) {
            this.docId = docId;
            this.relPath = relPath;
            this.size = Math.max(0L, size);
        }
    }

    static final class Plan {
        final Uri treeUri;
        final List<Entry> entries;
        final long totalBytes;

        Plan(Uri treeUri, List<Entry> entries, long totalBytes) {
            this.treeUri = treeUri;
            this.entries = entries;
            this.totalBytes = totalBytes;
        }
    }

    private static final class DocNode {
        final String id;
        final String name;
        final boolean isDir;
        final long size;

        DocNode(String id, String name, boolean isDir, long size) {
            this.id = id;
            this.name = name;
            this.isDir = isDir;
            this.size = size;
        }
    }

    private static boolean isSafeSegment(String name) {
        return name != null && !name.isEmpty() && !name.equals(".") && !name.equals("..")
                && !name.contains("/") && !name.contains("\\");
    }

    private static List<DocNode> listChildren(ContentResolver cr, Uri treeUri, String parentDocId) throws IOException {
        List<DocNode> out = new ArrayList<>();
        Uri childrenUri = DocumentsContract.buildChildDocumentsUriUsingTree(treeUri, parentDocId);
        try (Cursor c = cr.query(childrenUri, PROJECTION, null, null, null)) {
            if (c == null) throw new IOException("Cannot read selected folder");
            while (c.moveToNext()) {
                String id = c.getString(0);
                String name = c.getString(1);
                String mime = c.getString(2);
                long size = c.isNull(3) ? 0L : c.getLong(3);
                if (!isSafeSegment(name) || id == null) continue;
                boolean isDir = DocumentsContract.Document.MIME_TYPE_DIR.equals(mime);
                out.add(new DocNode(id, name, isDir, size));
            }
        } catch (SecurityException | IllegalArgumentException e) {
            throw new IOException("Permission denied reading selected folder", e);
        }
        return out;
    }

    private static final class RootCandidate {
        final String codeDocId;
        final String contentDocId;
        final String metaDocId;
        final String rpxDocId;

        RootCandidate(String codeDocId, String contentDocId, String metaDocId, String rpxDocId) {
            this.codeDocId = codeDocId;
            this.contentDocId = contentDocId;
            this.metaDocId = metaDocId;
            this.rpxDocId = rpxDocId;
        }
    }

    private static RootCandidate probeGameRoot(ContentResolver cr, Uri treeUri, String docId) throws IOException {
        DocNode code = null, content = null, meta = null;
        for (DocNode child : listChildren(cr, treeUri, docId)) {
            if (!child.isDir) continue;
            String low = child.name.toLowerCase(Locale.ROOT);
            if ("code".equals(low)) code = child;
            else if ("content".equals(low)) content = child;
            else if ("meta".equals(low)) meta = child;
        }
        if (code == null || content == null) return null;
        String rpxDocId = null;
        for (DocNode child : listChildren(cr, treeUri, code.id)) {
            if (!child.isDir && "cking.rpx".equalsIgnoreCase(child.name)) {
                rpxDocId = child.id;
                break;
            }
        }
        if (rpxDocId == null) return null;
        return new RootCandidate(code.id, content.id, meta != null ? meta.id : null, rpxDocId);
    }

    static Plan inspectTree(ContentResolver cr, Uri treeUri) throws IOException {
        String treeDocId = DocumentsContract.getTreeDocumentId(treeUri);
        RootCandidate root = probeGameRoot(cr, treeUri, treeDocId);
        if (root == null) {
            for (DocNode sub : listChildren(cr, treeUri, treeDocId)) {
                if (!sub.isDir) continue;
                root = probeGameRoot(cr, treeUri, sub.id);
                if (root != null) break;
            }
        }
        if (root == null) {
            throw new InvalidFolderException("missing_root");
        }

        Uri rpxUri = DocumentsContract.buildDocumentUriUsingTree(treeUri, root.rpxDocId);
        byte[] header = new byte[0x1C];
        int read = 0;
        try (InputStream in = cr.openInputStream(rpxUri)) {
            if (in == null) throw new InvalidFolderException("cannot_read_rpx");
            while (read < header.length) {
                int n = in.read(header, read, header.length - read);
                if (n < 0) break;
                read += n;
            }
        }
        if (read < header.length) throw new InvalidFolderException("bad_rpx");
        String rpxErr = Native.checkRpxHeader(header);
        if (rpxErr != null) throw new InvalidFolderException(rpxErr);

        List<Entry> entries = new ArrayList<>(2048);
        Deque<String[]> dirs = new ArrayDeque<>();
        dirs.add(new String[] {root.codeDocId, "code"});
        dirs.add(new String[] {root.contentDocId, "content"});
        if (root.metaDocId != null) dirs.add(new String[] {root.metaDocId, "meta"});

        long total = 0L;
        while (!dirs.isEmpty()) {
            String[] cur = dirs.removeFirst();
            String dirId = cur[0], prefix = cur[1];
            for (DocNode child : listChildren(cr, treeUri, dirId)) {
                String rel = prefix + "/" + child.name;
                if (child.isDir) {
                    dirs.addLast(new String[] {child.id, rel});
                } else {
                    long sz = Math.max(0L, child.size);
                    entries.add(new Entry(child.id, rel, sz));
                    total += sz;
                }
            }
        }
        if (entries.isEmpty()) throw new InvalidFolderException("missing_root");
        return new Plan(treeUri, entries, total);
    }

    static String copyToWorkDir(ContentResolver cr, Plan plan, File workDir, BooleanSupplier cancelled) {
        long knownTotal = plan.totalBytes > 0 ? plan.totalBytes : (long) plan.entries.size();
        bytesTotal = knownTotal;
        bytesDone = 0L;
        active = true;
        byte[] buf = new byte[128 * 1024];
        try {
            if (!workDir.exists() && !workDir.mkdirs()) {
                return "cannot create " + workDir.getAbsolutePath();
            }
            String canonicalRoot = workDir.getCanonicalPath() + File.separator;
            int filesDone = 0;
            for (Entry e : plan.entries) {
                if (cancelled.getAsBoolean()) return "cancelled";
                File dst = new File(workDir, e.relPath);
                if (!dst.getCanonicalPath().startsWith(canonicalRoot)) {
                    return "invalid path in folder: " + e.relPath;
                }
                File parent = dst.getParentFile();
                if (parent != null && !parent.exists() && !parent.mkdirs()) {
                    return "cannot create directory: " + parent.getAbsolutePath();
                }
                Uri docUri = DocumentsContract.buildDocumentUriUsingTree(plan.treeUri, e.docId);
                try (InputStream in = cr.openInputStream(docUri);
                     OutputStream out = new FileOutputStream(dst)) {
                    if (in == null) return "cannot read " + e.relPath;
                    int n;
                    while ((n = in.read(buf)) > 0) {
                        if (cancelled.getAsBoolean()) return "cancelled";
                        out.write(buf, 0, n);
                        if (plan.totalBytes > 0) bytesDone += n;
                    }
                }
                filesDone++;
                if (plan.totalBytes <= 0) bytesDone = filesDone;
            }
            return null;
        } catch (IOException e) {
            return e.getMessage() != null ? e.getMessage() : e.toString();
        } finally {
            active = false;
            bytesDone = 0L;
            bytesTotal = 0L;
        }
    }

    static boolean isLocalGameRoot(File dir) {
        return dir != null && dir.isDirectory()
                && new File(dir, "code/cking.rpx").isFile()
                && new File(dir, "content").isDirectory();
    }

    static File findLocalUnpackedRoot(File dir) {
        if (isLocalGameRoot(dir)) return dir;
        if (dir == null || !dir.isDirectory()) return null;
        File[] children = dir.listFiles(File::isDirectory);
        if (children == null) return null;
        for (File sub : children) {
            if (isLocalGameRoot(sub)) return sub;
        }
        return null;
    }

    /**
     * Checks whether an unpacked game directory was manually placed inside a subfolder of gameDir
     * (e.g. game/ZeldaWWHD [BCZP01]/code/cking.rpx) or inside importDir, and moves code/content/meta
     * into gameDir if needed. Returns true when gameDir was newly populated.
     */
    static boolean normalizeLocalGameDirs(File gameDir, File importDir) {
        if (isLocalGameRoot(gameDir)) return false;

        File nested = findLocalUnpackedRoot(gameDir);
        if (nested != null && !nested.equals(gameDir)) {
            if (moveGameTree(nested, gameDir)) {
                Backup.deleteTree(nested);
                return isLocalGameRoot(gameDir);
            }
        }

        File imported = findLocalUnpackedRoot(importDir);
        if (imported != null) {
            if (moveGameTree(imported, gameDir)) {
                if (!imported.equals(importDir)) Backup.deleteTree(imported);
                return isLocalGameRoot(gameDir);
            }
        }
        return false;
    }

    private static boolean moveGameTree(File srcRoot, File dstRoot) {
        if (!dstRoot.exists() && !dstRoot.mkdirs()) return false;
        String[] parts = {"code", "content", "meta"};
        for (String p : parts) {
            File src = new File(srcRoot, p);
            if (!src.exists()) continue;
            File dst = new File(dstRoot, p);
            if (dst.exists()) Backup.deleteTree(dst);
            if (!moveRecursive(src, dst)) {
                Log.w(TAG, "Failed moving " + src + " to " + dst);
                return false;
            }
        }
        return isLocalGameRoot(dstRoot);
    }

    private static boolean moveRecursive(File src, File dst) {
        if (src.renameTo(dst)) return true;
        if (src.isDirectory()) {
            if (!dst.exists() && !dst.mkdirs()) return false;
            File[] children = src.listFiles();
            if (children != null) {
                for (File ch : children) {
                    if (!moveRecursive(ch, new File(dst, ch.getName()))) return false;
                }
            }
            //noinspection ResultOfMethodCallIgnored
            src.delete();
            return true;
        }
        byte[] buf = new byte[128 * 1024];
        try (InputStream in = new FileInputStream(src);
             OutputStream out = new FileOutputStream(dst)) {
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
        } catch (IOException e) {
            return false;
        }
        //noinspection ResultOfMethodCallIgnored
        src.delete();
        return true;
    }
}
