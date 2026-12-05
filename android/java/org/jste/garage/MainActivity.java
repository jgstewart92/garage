package org.jste.garage;

import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.os.Build;
import android.os.Bundle;
import android.view.View;
import android.webkit.JavascriptInterface;
import android.database.sqlite.SQLiteDatabase;
import android.webkit.ServiceWorkerController;
import android.widget.FrameLayout;
import java.io.File;
import org.json.JSONArray;
import org.json.JSONObject;
import org.jste.schedule.GarageActivity;

/* The garage: GarageActivity's screen and storage with the network closed, the recorder, the Today tab's alarms and files, and the
   way to the viewer. */
public final class MainActivity extends GarageActivity {
    private RecordBridge record;
    private TodayBridge today;

    @Override
    protected boolean offline() {
        return true;
    }

    @Override
    public void onCreate(Bundle saved) {
        super.onCreate(saved);
        ServiceWorkerController.getInstance().getServiceWorkerWebSettings().setBlockNetworkLoads(true);
        if (Build.VERSION.SDK_INT >= 26)   // what is typed here is not offered to an autofill service
            view.setImportantForAutofill(View.IMPORTANT_FOR_AUTOFILL_NO_EXCLUDE_DESCENDANTS);
        view.addJavascriptInterface(new Object() {
            /* what: "garage" opens this garage's database, "pick" asks for a file first */
            @JavascriptInterface
            public void viewer(String what) {
                startActivity(new Intent(MainActivity.this, ViewerActivity.class).putExtra("open", what));
            }
            /* the shown garage's records as tables, in a file of their own for the viewer: [{name, columns, rows}]; "" or a reason */
            @JavascriptInterface
            public String tables(String json) {
                try {
                    writeTables(new JSONArray(json));
                    return "";
                } catch (Exception e) {
                    return "The tables could not be made: " + e.getMessage();
                }
            }
        }, "GarageAndroid");
        record = new RecordBridge(this, view);
        view.addJavascriptInterface(record, "GarageRecorder");
        today = new TodayBridge(this, view);
        view.addJavascriptInterface(today, "GarageToday");
        Sources.test(view);
    }

    @Override
    public void onRequestPermissionsResult(int code, String[] asked, int[] given) {
        record.answered(code);
        today.answered(code);
    }

    @Override
    protected void onResume() {
        super.onResume();
        Alarms.arm(this);   // after a force stop Android keeps none of this app's alarms
    }

    /* A device without the app asked for (the Rigol has no file picker): say so, and answer the waiting request as if cancelled. */
    @Override
    public void startActivityForResult(Intent i, int code, Bundle options) {
        try {
            super.startActivityForResult(i, code, options);
        } catch (ActivityNotFoundException e) {
            if (code >= 0) onActivityResult(code, RESULT_CANCELED, null);
            new AlertDialog.Builder(this).setMessage(missing(i)).setPositiveButton("OK", null).show();
        }
    }

    static String missing(Intent i) {
        String what = String.valueOf(i.getAction());
        if (what.equals(Intent.ACTION_OPEN_DOCUMENT) || what.equals(Intent.ACTION_GET_CONTENT)) return "This device has no file picker, so no file can be chosen here.";
        if (what.equals(Intent.ACTION_CREATE_DOCUMENT)) return "This device has no file picker, so the file cannot be saved here.";
        if (what.equals(Intent.ACTION_CHOOSER) || what.equals(Intent.ACTION_SEND)) return "This device has no app to share with.";
        return "This device has no screen for that. Look in Android's Settings, Apps, Garage.";
    }

    static File tables(android.content.Context c) { return new File(c.getFilesDir(), "tables/Garage tables.db"); }

    private static String quoted(String s) { return '"' + s.replace("\"", "\"\"") + '"'; }

    /* The garage's own database is not touched. */
    private void writeTables(JSONArray all) throws Exception {
        File to = tables(this), part = new File(to.getPath() + ".new");
        to.getParentFile().mkdirs();
        SQLiteDatabase.deleteDatabase(part);
        try (SQLiteDatabase db = SQLiteDatabase.openDatabase(part.getPath(), null,   // without Android's own table of locales
                SQLiteDatabase.CREATE_IF_NECESSARY | SQLiteDatabase.NO_LOCALIZED_COLLATORS)) {
            db.beginTransaction();
            for (int t = 0; t < all.length(); t++) {
                JSONObject one = all.getJSONObject(t);
                JSONArray columns = one.getJSONArray("columns"), rows = one.getJSONArray("rows");
                StringBuilder names = new StringBuilder(), marks = new StringBuilder();
                for (int c = 0; c < columns.length(); c++) {
                    names.append(c == 0 ? "" : ",").append(quoted(columns.getString(c)));
                    marks.append(c == 0 ? "?" : ",?");
                }
                db.execSQL("CREATE TABLE " + quoted(one.getString("name")) + "(" + names + ")");
                for (int r = 0; r < rows.length(); r++) {
                    JSONArray row = rows.getJSONArray(r);
                    Object[] v = new Object[columns.length()];
                    for (int c = 0; c < v.length; c++) v[c] = row.isNull(c) ? null : row.get(c);
                    db.execSQL("INSERT INTO " + quoted(one.getString("name")) + " VALUES(" + marks + ")", v);
                }
            }
            db.setTransactionSuccessful();
            db.endTransaction();
        }
        if (!part.renameTo(to)) throw new java.io.IOException("the file could not be kept");
    }

    /* GarageActivity's WebView, clear of the status bar, the camera cutout and the keyboard */
    @Override
    public void setContentView(View web) {
        FrameLayout frame = new FrameLayout(this);
        // palette exception: Java cannot read the palette files; Schedule's take-palette.py checks this copy
        frame.setBackgroundColor(0xff000000); // palette copy: background
        // end palette exception
        frame.setFitsSystemWindows(true);
        frame.addView(web);
        super.setContentView(frame);
    }

    @Override
    public void onBackPressed() {
        view.evaluateJavascript("window.garageBack ? garageBack() : false", done -> {
            if (!"true".equals(done)) leave();
        });
    }

    private void leave() {
        super.onBackPressed();
    }
}
