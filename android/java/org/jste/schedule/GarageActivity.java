package org.jste.schedule;

import android.app.Activity;
import android.content.ContentValues;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.database.Cursor;
import android.database.sqlite.SQLiteDatabase;
import android.net.Uri;
import android.os.Bundle;
import android.webkit.*;
import android.widget.Toast;
import org.json.*;
import java.io.*;
import java.util.*;
import java.nio.charset.StandardCharsets;

public class GarageActivity extends Activity {
    protected WebView view;
    private SQLiteDatabase db;
    private String garageId;
    private byte[] awaitingSave;
    private ValueCallback<Uri[]> selecting;
    private static final String BASE="https://schedule.local/";
    /* MainActivity overrides this with true: nothing is ever loaded from outside the package. */
    protected boolean offline(){return false;}
    @Override public void onCreate(Bundle saved){
        super.onCreate(saved);
        db=openOrCreateDatabase("garage.sqlite3",MODE_PRIVATE,null);
        db.execSQL("CREATE TABLE IF NOT EXISTS meta(key TEXT PRIMARY KEY,value TEXT NOT NULL)");
        db.execSQL("CREATE TABLE IF NOT EXISTS operations(seq INTEGER PRIMARY KEY AUTOINCREMENT,id TEXT NOT NULL UNIQUE,type TEXT NOT NULL,entity TEXT NOT NULL,parent TEXT NOT NULL,body TEXT NOT NULL)");
        db.execSQL("CREATE INDEX IF NOT EXISTS operation_entity ON operations(type,entity,id)");
        db.execSQL("INSERT OR IGNORE INTO meta VALUES('garage',?)",new Object[]{UUID.randomUUID().toString()});
        try(Cursor c=db.rawQuery("SELECT value FROM meta WHERE key='garage'",null)){c.moveToFirst();garageId=c.getString(0);}
        db.setVersion(1);
        view=new WebView(this);
        // palette exception: the ground before the page draws (GUI 4 rule 1); Java cannot read the palette files, take-palette.py checks this copy
        view.setBackgroundColor(0xff000000); // palette copy: background
        // end palette exception
        setContentView(view);
        WebSettings settings=view.getSettings();settings.setJavaScriptEnabled(true);settings.setDomStorageEnabled(true);
        settings.setAllowFileAccess(false);settings.setAllowContentAccess(false);settings.setMixedContentMode(offline()?WebSettings.MIXED_CONTENT_NEVER_ALLOW:WebSettings.MIXED_CONTENT_ALWAYS_ALLOW);
        if(offline())settings.setBlockNetworkLoads(true);
        if((getApplicationInfo().flags&ApplicationInfo.FLAG_DEBUGGABLE)!=0)WebView.setWebContentsDebuggingEnabled(true);
        view.addJavascriptInterface(new Bridge(),"ScheduleAndroid");
        view.setWebViewClient(new WebViewClient(){
            @Override public boolean shouldOverrideUrlLoading(WebView w,WebResourceRequest r){
                return r.isForMainFrame() && !r.getUrl().toString().startsWith(BASE);
            }
            @Override public WebResourceResponse shouldInterceptRequest(WebView w,WebResourceRequest r){
                Uri uri=r.getUrl();if(!"schedule.local".equals(uri.getHost()))return offline()?missing():null;
                String name=uri.getPath();if(name==null||name.equals("/"))name="/index.html";
                if(!name.matches("/[A-Za-z0-9_.-]+")||name.contains(".."))return missing();
                String ext=name.substring(name.lastIndexOf('.')+1);
                String mime="html".equals(ext)?"text/html":"js".equals(ext)?"application/javascript":"css".equals(ext)?"text/css":"png".equals(ext)?"image/png":"wasm".equals(ext)?"application/wasm":"csv".equals(ext)?"text/csv":"application/json";
                try{return new WebResourceResponse(mime,"UTF-8",getAssets().open("web"+name));} catch(IOException ex){return missing();}
            }
        });
        view.setWebChromeClient(new WebChromeClient(){
            @Override public boolean onShowFileChooser(WebView w,ValueCallback<Uri[]> result,FileChooserParams params){
                if(selecting!=null)selecting.onReceiveValue(null);selecting=result;
                Intent i=new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*");
                startActivityForResult(i,41);return true;
            }
        });
        view.loadUrl(BASE+"index.html");
    }
    private static WebResourceResponse missing(){return new WebResourceResponse("text/plain","UTF-8",404,"Missing",new HashMap<String,String>(),new ByteArrayInputStream(new byte[0]));}
    private static String error(String msg){return "{\"error\":"+JSONObject.quote(msg)+"}";}
    private static boolean same(Object a,Object b) throws JSONException{
        if(a instanceof JSONObject && b instanceof JSONObject){
            JSONObject left=(JSONObject)a,right=(JSONObject)b;if(left.length()!=right.length())return false;
            for(Iterator<String> it=left.keys();it.hasNext();){String k=it.next();if(!right.has(k)||!same(left.get(k),right.get(k)))return false;}return true;
        }
        if(a instanceof JSONArray && b instanceof JSONArray){JSONArray x=(JSONArray)a,y=(JSONArray)b;if(x.length()!=y.length())return false;for(int i=0;i<x.length();i++)if(!same(x.get(i),y.get(i)))return false;return true;}
        if(a instanceof Number && b instanceof Number)return Double.compare(((Number)a).doubleValue(),((Number)b).doubleValue())==0;
        return a.equals(b);
    }
    private long cursor(){try(Cursor c=db.rawQuery("SELECT coalesce(max(seq),0) FROM operations",null)){c.moveToFirst();return c.getLong(0);}}
    private void requireRevision(String revision,String kind,String key) throws JSONException {
        try(Cursor c=db.rawQuery("SELECT 1 FROM operations WHERE id=? AND type=? AND entity=?",new String[]{revision,kind,key})){
            if(!c.moveToFirst())throw new JSONException("Missing or mismatched prior revision");
        }
    }
    private final class Bridge {
        @JavascriptInterface public synchronized String request(String method,String path,String data){
            try{
                if("GET".equals(method) && "/api/info".equals(path))return new JSONObject().put("garage",garageId).put("local",true).put("schema",1).toString();
                if("GET".equals(method) && "/api/events".equals(path))return "{\"events\":[],\"badLines\":0}";
                if("GET".equals(method) && path.startsWith("/api/changes?after=")){
                    long since=Long.parseLong(path.substring(19));if(since<0)return error("Invalid cursor");
                    JSONArray ops=new JSONArray();long last=since;int bytes=0;
                    try(Cursor c=db.rawQuery("SELECT seq,id,type,entity,parent,body FROM operations WHERE seq>? ORDER BY seq LIMIT 500",new String[]{Long.toString(since)})){
                        while(c.moveToNext()&&bytes<1800000){String json=c.getString(5);ops.put(new JSONObject().put("id",c.getString(1)).put("type",c.getString(2)).put("key",c.getString(3)).put("parent",c.getString(4)).put("body",new JSONObject(json)));last=c.getLong(0);bytes+=json.length();}
                    }
                    return new JSONObject().put("garage",garageId).put("cursor",last).put("ops",ops).toString();
                }
                if("POST".equals(method) && "/api/changes".equals(path)){
                    JSONObject env=new JSONObject(data);if(!garageId.equals(env.getString("garage")))return error("Different garage");
                    JSONArray ops=env.getJSONArray("ops");db.beginTransaction();
                    try{
                        for(int i=0;i<ops.length();i++){JSONObject op=ops.getJSONObject(i);String id=op.getString("id"),kind=op.getString("type"),key=op.getString("key"),parent=op.getString("parent");
                            if(id.isEmpty()||key.isEmpty()||!Arrays.asList("vehicle","service","task","spec","job","part","stock","reading","capture","chunk","note","event","setup","tire_set","logger","logchunk").contains(kind))throw new JSONException("Invalid operation");
                            JSONObject body=op.getJSONObject("body");
                            try(Cursor c=db.rawQuery("SELECT type,entity,parent,body FROM operations WHERE id=?",new String[]{id})){
                                if(c.moveToFirst()){if(!kind.equals(c.getString(0))||!key.equals(c.getString(1))||!parent.equals(c.getString(2))||!same(body,new JSONObject(c.getString(3))))throw new JSONException("Conflicting operation ID");continue;}
                            }
                            if(!parent.isEmpty())requireRevision(parent,kind,key);
                            if(body.has("_resolves")){
                                JSONArray refs=body.getJSONArray("_resolves");
                                for(int j=0;j<refs.length();j++) {
                                    Object ref=refs.get(j);
                                    if(!(ref instanceof String)||id.equals(ref))throw new JSONException("Invalid conflict revision");
                                    requireRevision((String)ref,kind,key);
                                }
                            }
                            ContentValues v=new ContentValues();v.put("id",id);v.put("type",kind);v.put("entity",key);v.put("parent",parent);v.put("body",body.toString());db.insertOrThrow("operations",null,v);
                        }
                        db.setTransactionSuccessful();
                    }finally{db.endTransaction();}
                    return new JSONObject().put("garage",garageId).put("cursor",cursor()).toString();
                }
                if(path.equals("/api/can/status")||path.equals("/api/can/interfaces"))return "{\"active\":false,\"interfaces\":[],\"status\":\"NOT CONNECTED\"}";
                if(path.equals("/api/share"))return "{\"enabled\":false,\"canHost\":false}";
                return error("Select a paired garage receiver for this operation");
            }catch(Exception ex){return error(ex.getMessage()==null?"Database operation failed":ex.getMessage());}
        }
        @JavascriptInterface public void saveFile(String name,String text,String mime){
            runOnUiThread(()->{
                if(awaitingSave!=null){Toast.makeText(GarageActivity.this,"Finish the open export first",Toast.LENGTH_SHORT).show();return;}
                awaitingSave=text.getBytes(StandardCharsets.UTF_8);
                Intent i=new Intent(Intent.ACTION_CREATE_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType(mime).putExtra(Intent.EXTRA_TITLE,name);
                startActivityForResult(i,42);
            });
        }
    }
    @Override protected void onActivityResult(int req,int result,Intent data){
        super.onActivityResult(req,result,data);
        Uri uri=result==RESULT_OK && data!=null?data.getData():null;
        if(req==41 && selecting!=null){selecting.onReceiveValue(uri==null?null:new Uri[]{uri});selecting=null;}
        if(req==42 && awaitingSave!=null){if(uri!=null)try(OutputStream f=getContentResolver().openOutputStream(uri,"wt")){f.write(awaitingSave);}catch(Exception ex){Toast.makeText(this,"Save failed",Toast.LENGTH_LONG).show();}awaitingSave=null;}
    }
    @Override public void onBackPressed(){if(view.canGoBack())view.goBack();else super.onBackPressed();}
    @Override protected void onDestroy(){view.removeJavascriptInterface("ScheduleAndroid");view.destroy();db.close();super.onDestroy();}
}
