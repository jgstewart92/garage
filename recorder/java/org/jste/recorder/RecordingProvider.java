package org.jste.recorder;

import android.content.ClipData;
import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Context;
import android.content.Intent;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;
import java.io.File;
import java.io.FileNotFoundException;
import java.util.ArrayList;

/** The only way out for a recording: read only, not exported, one grant for each file that is shared. */
public final class RecordingProvider extends ContentProvider {
    /** The share sheet for one recording's files (its log, its audio and its report, those that exist). */
    public static Intent share(Context c, String name) {
        ArrayList<Uri> u = new ArrayList<>();
        for (String ext : new String[] {".dlog.csv", ".wav", ".rec.tsv"})
            if (new File(RecorderService.folder(c), name + ext).isFile())
                u.add(new Uri.Builder().scheme("content").authority(c.getPackageName() + ".recordings").appendPath(name + ext).build());
        if (u.isEmpty()) return null;
        Intent i = new Intent(Intent.ACTION_SEND_MULTIPLE).setType("*/*").putParcelableArrayListExtra(Intent.EXTRA_STREAM, u)
                .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        ClipData d = ClipData.newRawUri("", u.get(0));
        for (int k = 1; k < u.size(); k++) d.addItem(new ClipData.Item(u.get(k)));
        i.setClipData(d);
        return Intent.createChooser(i, name);
    }

    private File file(Uri u) throws FileNotFoundException {
        String n = u.getLastPathSegment();
        if (u.getPathSegments().size() != 1 || n == null || !n.matches("[A-Za-z0-9_-][A-Za-z0-9._-]*")) throw new FileNotFoundException();
        File f = new File(RecorderService.folder(getContext()), n);
        if (!f.isFile()) throw new FileNotFoundException();
        return f;
    }
    @Override public boolean onCreate() { return true; }
    @Override public ParcelFileDescriptor openFile(Uri u, String mode) throws FileNotFoundException {
        if (!"r".equals(mode)) throw new FileNotFoundException();
        return ParcelFileDescriptor.open(file(u), ParcelFileDescriptor.MODE_READ_ONLY);
    }
    @Override public String getType(Uri u) {
        String n = String.valueOf(u.getLastPathSegment());
        return n.endsWith(".wav") ? "audio/wav" : n.endsWith(".csv") ? "text/csv" : "text/tab-separated-values";
    }
    @Override public Cursor query(Uri u, String[] p, String s, String[] a, String o) {
        MatrixCursor c = new MatrixCursor(new String[] {OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE});
        try {
            File f = file(u);
            c.addRow(new Object[] {f.getName(), f.length()});
        } catch (FileNotFoundException e) { /* no row */ }
        return c;
    }
    @Override public Uri insert(Uri u, ContentValues v) { return null; }
    @Override public int delete(Uri u, String s, String[] a) { return 0; }
    @Override public int update(Uri u, ContentValues v, String s, String[] a) { return 0; }
}
