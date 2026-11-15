package org.wwhdrecomp.app;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Context;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;

import java.io.File;
import java.io.FileNotFoundException;

/**
 * Hands a downloaded APK update (AppUpdater) to Android's package installer as read-only
 * content:// URI without requiring AndroidX FileProvider.
 */
public final class AppUpdateProvider extends ContentProvider {
    static String authority(Context c) { return c.getPackageName() + ".updates"; }

    static Uri uri(Context c, File apk) {
        return new Uri.Builder().scheme("content").authority(authority(c)).appendPath(apk.getName()).build();
    }

    private File resolve(Uri u) throws FileNotFoundException {
        Context c = getContext();
        if (c == null) throw new FileNotFoundException("no context");
        String name = u.getLastPathSegment();
        if (name == null || !AppUpdater.isUpdateFileName(name)) throw new FileNotFoundException(String.valueOf(u));
        File f = new File(AppUpdater.updateDir(c), name);
        if (!f.isFile()) throw new FileNotFoundException(name);
        return f;
    }

    @Override
    public boolean onCreate() { return true; }

    @Override
    public ParcelFileDescriptor openFile(Uri u, String mode) throws FileNotFoundException {
        if (!"r".equals(mode)) throw new FileNotFoundException("read only");
        return ParcelFileDescriptor.open(resolve(u), ParcelFileDescriptor.MODE_READ_ONLY);
    }

    @Override
    public Cursor query(Uri u, String[] projection, String selection, String[] args, String sort) {
        File f;
        try {
            f = resolve(u);
        } catch (FileNotFoundException e) {
            return null;
        }
        String[] cols = projection != null ? projection : new String[] {OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE};
        Object[] row = new Object[cols.length];
        for (int i = 0; i < cols.length; i++) {
            if (OpenableColumns.DISPLAY_NAME.equals(cols[i])) row[i] = f.getName();
            else if (OpenableColumns.SIZE.equals(cols[i])) row[i] = f.length();
        }
        MatrixCursor c = new MatrixCursor(cols, 1);
        c.addRow(row);
        return c;
    }

    @Override
    public String getType(Uri u) { return "application/vnd.android.package-archive"; }

    @Override
    public Uri insert(Uri u, ContentValues v) { throw new UnsupportedOperationException(); }

    @Override
    public int delete(Uri u, String s, String[] a) { throw new UnsupportedOperationException(); }

    @Override
    public int update(Uri u, ContentValues v, String s, String[] a) { throw new UnsupportedOperationException(); }
}
