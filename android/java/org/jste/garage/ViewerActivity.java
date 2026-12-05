package org.jste.garage;

import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.OpenableColumns;
import android.system.ErrnoException;
import android.system.Os;
import android.view.KeyEvent;
import android.view.View;
import android.view.WindowInsets;
import android.widget.Button;
import android.widget.LinearLayout;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import org.jste.dbview.DbviewBase;

/* The database viewer: dbview under a bar with the way back to the garage. It shows the garage's own database and
   copies of the files a person picks, all read only. First comes MainActivity's file of readable tables, made from the
   shown garage each time it is opened. The list dbview reads is files/dbview/databases; the copies are
   in files/db. */
public final class ViewerActivity extends DbviewBase {
    private static final int PICK = 9177;   // SDL's own file dialogs count up from 0
    private static final long SPARE = 64L << 20;   // room left on the phone after a copy
    private static final String[] PARTS = { "", "-wal", "-shm", "-journal" };
    private File copies;

    /* viewer_glue.c: null when SQLite reads the file, else its reason; show: the viewer turns to this file */
    private static native String check(String path);
    private static native void show(String path);

    @Override
    protected void onCreate(Bundle saved) {
        copies = new File(getFilesDir(), "db");
        copies.mkdirs();
        remove(new File(getFilesDir(), "import"));
        String wrong = writeList();
        super.onCreate(saved);
        if (wrong != null) say(wrong);
        else if (saved == null && "pick".equals(getIntent().getStringExtra("open"))) pick();
    }

    /* upright, the rows show first; the list of databases opens with the button at the left of the tabs */
    @Override
    protected String[] getArguments() {
        return getResources().getConfiguration().screenWidthDp < 430 ? new String[] { "--rows" } : new String[0];
    }

    @Override
    public void setContentView(View sdl) {
        LinearLayout bar = new LinearLayout(this), column = new LinearLayout(this);
        column.setOrientation(LinearLayout.VERTICAL);
        // palette exception: Java cannot read the palette files; Schedule's take-palette.py checks this copy
        column.setBackgroundColor(0xff000000); // palette copy: recessed
        // end palette exception
        bar.addView(button("‹ Garage", v -> finish()));
        bar.addView(button("Open file", v -> pick()));
        bar.addView(button("Files", v -> files()));
        column.addView(bar);
        column.addView(sdl, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1));
        if (Build.VERSION.SDK_INT >= 30)   // the bar clears the status bar and the cutout; dbview clears the rest
            column.setOnApplyWindowInsetsListener((v, all) -> {
                android.graphics.Insets in = all.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
                v.setPadding(in.left, in.top, in.right, 0);
                sdl.dispatchApplyWindowInsets(all.inset(in.left, in.top, in.right, 0));
                return WindowInsets.CONSUMED;
            });
        super.setContentView(column);
    }

    private Button button(String text, View.OnClickListener go) {
        Button b = new Button(this, null, android.R.attr.borderlessButtonStyle);
        b.setText(text);
        b.setAllCaps(false);
        // palette exception: the same
        b.setTextColor(0xffdfdfdf); // palette copy: text
        // end palette exception
        b.setOnClickListener(go);
        b.setFocusable(false);   // keys stay with the viewer
        return b;
    }

    /* Back returns to the garage */
    @Override
    public boolean dispatchKeyEvent(KeyEvent e) {
        if (e.getKeyCode() != KeyEvent.KEYCODE_BACK) return super.dispatchKeyEvent(e);
        if (e.getAction() == KeyEvent.ACTION_UP && !e.isCanceled()) finish();
        return true;
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        System.exit(0);   // this process only: the next opening starts dbview from nothing
    }

    private File[] kept() {
        File[] f = copies.listFiles((d, n) -> !n.endsWith("-wal") && !n.endsWith("-shm") && !n.endsWith("-journal"));
        if (f == null) return new File[0];
        Arrays.sort(f);
        return f;
    }

    private static void remove(File f) {
        for (String s : PARTS) new File(f.getPath() + s).delete();
    }

    /* null, or what went wrong */
    private String writeList() {
        StringBuilder b = new StringBuilder();
        File tables = MainActivity.tables(this);
        if (tables.isFile()) b.append(tables.getPath()).append('\n');
        b.append(getDatabasePath("garage.sqlite3")).append('\n');
        for (File f : kept()) b.append(f.getPath()).append('\n');
        File dir = new File(getFilesDir(), "dbview"), part = new File(dir, "databases.new");
        dir.mkdirs();
        try {
            try (OutputStream o = new FileOutputStream(part)) { o.write(b.toString().getBytes(StandardCharsets.UTF_8)); }
            new File(dir, "trees").createNewFile();   // dbview reads one; this app has no trees
            if (!part.renameTo(new File(dir, "databases"))) throw new IOException("rename");
            return null;
        } catch (IOException e) {
            return "The list of databases could not be written: " + e.getMessage();
        }
    }

    private void say(String message) {
        if (!isFinishing()) new AlertDialog.Builder(this).setMessage(message).setPositiveButton("OK", null).show();
    }

    private void pick() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*");
        try {
            startActivityForResult(i, PICK);
        } catch (ActivityNotFoundException e) {   // the Rigol has none
            say(MainActivity.missing(i));
        }
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        if (request != PICK) {
            super.onActivityResult(request, result, data);
            return;
        }
        Uri from = result == RESULT_OK && data != null ? data.getData() : null;
        if (from != null) new Thread(() -> take(from), "copy").start();
    }

    /* Copy the picked file in, let SQLite read all of it, then keep it read only and show it, or say why not. */
    private synchronized void take(Uri from) {
        String name = "database", wrong;
        long size = -1;
        try (Cursor c = getContentResolver().query(from, null, null, null, null)) {
            if (c != null && c.moveToFirst()) {
                int n = c.getColumnIndex(OpenableColumns.DISPLAY_NAME), s = c.getColumnIndex(OpenableColumns.SIZE);
                if (n >= 0 && !c.isNull(n)) name = c.getString(n);
                if (s >= 0 && !c.isNull(s)) size = c.getLong(s);
            }
        } catch (RuntimeException e) { /* a provider without these columns */ }
        File part = new File(getFilesDir(), "import"), to = null;
        try {
            copy(from, part, size);
            wrong = check(part.getPath());
            if (wrong == null) {
                to = place(name.replaceAll("[^A-Za-z0-9._-]", "_").replaceAll("^\\.+", "_"));
                Os.chmod(part.getPath(), 0400);
                if (!part.renameTo(to)) wrong = "the copy could not be kept";
            }
        } catch (IOException | ErrnoException | RuntimeException e) {
            wrong = e.getMessage() == null ? e.toString() : e.getMessage();
        }
        remove(part);
        String shown = name, reason = wrong;
        File kept = to;
        runOnUiThread(() -> {
            String list = reason == null ? writeList() : shown + " was not opened: " + reason + ".";
            if (list != null) say(list);
            else show(kept.getPath());
        });
    }

    private void copy(Uri from, File to, long size) throws IOException {
        if (size > getFilesDir().getUsableSpace() - SPARE) throw new IOException("there is not enough room for a copy");
        try (InputStream in = getContentResolver().openInputStream(from); OutputStream out = new FileOutputStream(to)) {
            if (in == null) throw new IOException("the file could not be read");
            byte[] buf = new byte[65536];
            for (int n, k = 0; (n = in.read(buf)) > 0; k++) {
                out.write(buf, 0, n);
                if (k % 64 == 0 && getFilesDir().getUsableSpace() < SPARE) throw new IOException("there is not enough room for a copy");
            }
        }
    }

    private File place(String name) {   // a name already there gets a number
        int dot = name.lastIndexOf('.');
        String stem = dot > 0 ? name.substring(0, dot) : name, end = dot > 0 ? name.substring(dot) : "";
        File f = new File(copies, name);
        for (int i = 2; f.exists(); i++) f = new File(copies, stem + "-" + i + end);
        return f;
    }

    private void files() {
        File[] all = kept();
        if (all.length == 0) {
            say("No copied files. Open file copies a database here to look at it.");
            return;
        }
        String[] names = new String[all.length];
        for (int i = 0; i < all.length; i++) names[i] = all[i].getName() + " (" + (all[i].length() + 1023) / 1024 + " KB)";
        new AlertDialog.Builder(this).setTitle("Copied files: tap one to remove it").setNegativeButton("Close", null)
            .setItems(names, (d, i) -> new AlertDialog.Builder(this)
                .setMessage("Remove this app's copy of " + all[i].getName() + "? The file you chose stays where it is.")
                .setNegativeButton("Keep", null)
                .setPositiveButton("Remove", (d2, w) -> {
                    remove(all[i]);
                    String wrong = writeList();
                    if (wrong != null) say(wrong);
                }).show())
            .show();
    }
}
