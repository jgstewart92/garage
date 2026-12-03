/* The garage's file on an Apple device, see store.h. */
#include "store.h"
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <stdbool.h>

/* The first value of a query, for sqlite3_free; NULL when there is none. */
static char *garage_scalar(sqlite3 *db,const char *sql) {
    sqlite3_stmt *s=NULL;
    char *out=NULL;
    if(sqlite3_prepare_v2(db,sql,-1,&s,NULL)==SQLITE_OK && sqlite3_step(s)==SQLITE_ROW) {
        const unsigned char *v=sqlite3_column_text(s,0);
        if(v) out=sqlite3_mprintf("%s",v);
    }
    sqlite3_finalize(s);
    return out;
}
/* The two tables of the garage's file, the same as the Android app's (GarageActivity.java). A saved change is one row, and no
   row is ever changed or removed. */
static const char schema[] =
    "BEGIN IMMEDIATE;"
    "CREATE TABLE IF NOT EXISTS meta(key TEXT PRIMARY KEY, value TEXT NOT NULL);"
    "INSERT OR IGNORE INTO meta VALUES('garage',lower(hex(randomblob(16))));"
    "CREATE TABLE IF NOT EXISTS operations("
    " seq INTEGER PRIMARY KEY AUTOINCREMENT,"
    " id TEXT NOT NULL UNIQUE CHECK(length(id)>0),"
    " type TEXT NOT NULL CHECK(length(type)>0),"
    " entity TEXT NOT NULL CHECK(length(entity)>0),"
    " parent TEXT NOT NULL DEFAULT '',"
    " body TEXT NOT NULL CHECK(json_valid(body) AND json_type(body)='object'));"
    "CREATE INDEX IF NOT EXISTS operation_entity ON operations(type,entity,id);"
    "PRAGMA user_version=1;"
    "COMMIT;";

int garage_open(const char *path,sqlite3 **db) {
    int rc=sqlite3_open_v2(path,db,SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE|SQLITE_OPEN_FULLMUTEX,NULL);
    if(rc!=SQLITE_OK) return rc;
    sqlite3_busy_timeout(*db,5000);
    char *version=garage_scalar(*db,"PRAGMA user_version");
    if(!version) return SQLITE_ERROR;
    int v=atoi(version);
    sqlite3_free(version);
    if(v>1) return SQLITE_MISMATCH;   /* made by a newer app */
    if(v==0) {
        char *count=garage_scalar(*db,"SELECT count(*) FROM sqlite_master WHERE type='table' AND name NOT LIKE 'sqlite_%'");
        bool empty=count && strcmp(count,"0")==0;
        sqlite3_free(count);
        if(!empty) return SQLITE_NOTADB;   /* somebody else's database */
    }
    rc=sqlite3_exec(*db,"PRAGMA journal_mode=WAL;PRAGMA synchronous=FULL",NULL,NULL,NULL);
    return rc==SQLITE_OK?sqlite3_exec(*db,schema,NULL,NULL,NULL):rc;
}
static int fail(char **out,int status,const char *message) {
    *out=sqlite3_mprintf("{\"error\":\"%s\"}",message);
    return status;
}
static int changes(sqlite3 *db,sqlite3_int64 after,char **out) {
    sqlite3_stmt *s=NULL;
    /* The cursor and rows come from one snapshot. Page by cumulative payload to keep CAN pulls bounded. */
    int rc=sqlite3_prepare_v2(db,
      "WITH selected AS(SELECT *,sum(length(body)) OVER (ORDER BY seq) bytes FROM "
      "(SELECT * FROM operations WHERE seq>?1 ORDER BY seq LIMIT 500)), "
      "page AS(SELECT * FROM selected WHERE bytes-length(body)<2097152 ORDER BY seq) "
      "SELECT json_object('garage',(SELECT value FROM meta WHERE key='garage'),'cursor',coalesce(max(seq),?1),"
      "'more',EXISTS(SELECT 1 FROM operations WHERE seq>(SELECT coalesce(max(seq),?1) FROM page)),"
      "'ops',json_group_array(json_object('id',id,'type',type,'key',entity,'parent',parent,'body',json(body)))) FROM page",
      -1,&s,NULL);
    if(rc==SQLITE_OK){sqlite3_bind_int64(s,1,after);rc=sqlite3_step(s);}
    if(rc==SQLITE_ROW) *out=sqlite3_mprintf("%s",sqlite3_column_text(s,0));
    sqlite3_finalize(s);
    return rc==SQLITE_ROW && *out?200:fail(out,500,"Could not read the garage");
}
static bool nonempty_text(sqlite3_stmt *s,int col) {
    return sqlite3_column_type(s,col)==SQLITE_TEXT && sqlite3_column_bytes(s,col)>0 &&
           (size_t)sqlite3_column_bytes(s,col)==strlen((const char*)sqlite3_column_text(s,col));
}
static bool known_type(const char *t) {
    static const char *types[]={"vehicle","service","task","spec","job","part","stock","reading","capture","chunk","note","event","setup","tire_set","logger","logchunk"};
    for(size_t i=0;i<sizeof(types)/sizeof(*types);i++) if(!strcmp(t,types[i])) return true;
    return false;
}
static int accept(sqlite3 *db,const char *data,char **out) {
    sqlite3_stmt *s=NULL,*rows=NULL,*write=NULL,*same=NULL,*owner=NULL,*resolution=NULL;
    int status=400;
    const char *err="Invalid change envelope";
    bool began=false;
    if(sqlite3_prepare_v2(db,"SELECT json_valid(?1)",-1,&s,NULL)!=SQLITE_OK) goto end;
    sqlite3_bind_text(s,1,data,-1,SQLITE_STATIC);
    if(sqlite3_step(s)!=SQLITE_ROW || !sqlite3_column_int(s,0)) goto end;
    sqlite3_finalize(s);s=NULL;
    if(sqlite3_prepare_v2(db,"SELECT json_type(?1,'$.ops'),json_type(?1,'$.garage'),json_extract(?1,'$.garage')=(SELECT value FROM meta WHERE key='garage')",-1,&s,NULL)!=SQLITE_OK) goto end;
    sqlite3_bind_text(s,1,data,-1,SQLITE_STATIC);
    if(sqlite3_step(s)!=SQLITE_ROW || !nonempty_text(s,0) || strcmp((const char*)sqlite3_column_text(s,0),"array")||
       !nonempty_text(s,1) || strcmp((const char*)sqlite3_column_text(s,1),"text")) goto end;
    if(!sqlite3_column_int(s,2)){status=409;err="Different garage";goto end;}
    if(sqlite3_exec(db,"BEGIN IMMEDIATE",NULL,NULL,NULL)!=SQLITE_OK){status=503;err="Garage is busy";goto end;}
    began=true;
    if(sqlite3_prepare_v2(db,"SELECT value->>'$.id',value->>'$.type',value->>'$.key',value->>'$.parent',value->'$.body',json_type(value,'$.body') FROM json_each(?1,'$.ops')",-1,&rows,NULL)!=SQLITE_OK ||
       sqlite3_prepare_v2(db,"INSERT INTO operations(id,type,entity,parent,body) VALUES(?,?,?,?,json(?)) ON CONFLICT(id) DO NOTHING",-1,&write,NULL)!=SQLITE_OK ||
       sqlite3_prepare_v2(db,"SELECT type=?2 AND entity=?3 AND parent=?4 AND NOT EXISTS(SELECT fullkey,type,atom FROM json_tree(body) EXCEPT SELECT fullkey,type,atom FROM json_tree(?5)) AND NOT EXISTS(SELECT fullkey,type,atom FROM json_tree(?5) EXCEPT SELECT fullkey,type,atom FROM json_tree(body)) FROM operations WHERE id=?1",-1,&same,NULL)!=SQLITE_OK ||
       sqlite3_prepare_v2(db,"SELECT 1 FROM operations WHERE id=?1 AND type=?2 AND entity=?3",-1,&owner,NULL)!=SQLITE_OK ||
       sqlite3_prepare_v2(db,"SELECT json_type(?5,'$._resolves') IS NULL OR (json_type(?5,'$._resolves')='array' AND NOT EXISTS("
           "SELECT 1 FROM json_each(?5,'$._resolves') r WHERE r.type<>'text' OR r.value=?1 OR NOT EXISTS("
           "SELECT 1 FROM operations o WHERE o.id=r.value AND o.type=?2 AND o.entity=?3)))",-1,&resolution,NULL)!=SQLITE_OK) {status=500;err="Garage database is unavailable";goto end;}
    sqlite3_bind_text(rows,1,data,-1,SQLITE_STATIC);
    int step;
    while((step=sqlite3_step(rows))==SQLITE_ROW) {
        if(!nonempty_text(rows,0)||!nonempty_text(rows,1)||!nonempty_text(rows,2)||
            sqlite3_column_type(rows,3)!=SQLITE_TEXT||!nonempty_text(rows,5)||strcmp((const char*)sqlite3_column_text(rows,5),"object")||
            !known_type((const char*)sqlite3_column_text(rows,1))) {err="Invalid change";goto end;}
        if(sqlite3_column_bytes(rows,3)>0) {
            sqlite3_reset(owner);
            sqlite3_bind_value(owner,1,sqlite3_column_value(rows,3));sqlite3_bind_value(owner,2,sqlite3_column_value(rows,1));sqlite3_bind_value(owner,3,sqlite3_column_value(rows,2));
            if(sqlite3_step(owner)!=SQLITE_ROW){status=409;err="Missing or mismatched parent revision";goto end;}
        }
        sqlite3_reset(resolution);
        for(int i=0;i<5;i++)sqlite3_bind_value(resolution,i+1,sqlite3_column_value(rows,i));
        if(sqlite3_step(resolution)!=SQLITE_ROW||!sqlite3_column_int(resolution,0)){
            status=409;err="Missing or mismatched conflict revision";goto end;
        }
        sqlite3_reset(write);
        for(int i=0;i<5;i++) sqlite3_bind_value(write,i+1,sqlite3_column_value(rows,i));
        if(sqlite3_step(write)!=SQLITE_DONE){status=500;err="Change could not be saved";goto end;}
        if(!sqlite3_changes(db)){
            sqlite3_reset(same);
            for(int i=0;i<5;i++) sqlite3_bind_value(same,i+1,sqlite3_column_value(rows,i));
            if(sqlite3_step(same)!=SQLITE_ROW || !sqlite3_column_int(same,0)){status=409;err="Change ID already has different content";goto end;}
        }
    }
    if(step!=SQLITE_DONE){err="Malformed change";goto end;}
    if(sqlite3_exec(db,"COMMIT",NULL,NULL,NULL)!=SQLITE_OK){status=503;err="Could not commit changes";goto end;}
    began=false;
    *out=garage_scalar(db,"SELECT json_object('garage',(SELECT value FROM meta WHERE key='garage'),'cursor',coalesce(max(seq),0)) FROM operations");
    status=*out?200:500;
    err="Unable to read confirmation";
end:
    sqlite3_finalize(s);sqlite3_finalize(rows);sqlite3_finalize(write);sqlite3_finalize(same);sqlite3_finalize(owner);sqlite3_finalize(resolution);
    if(began) sqlite3_exec(db,"ROLLBACK",NULL,NULL,NULL);
    return status==200?200:fail(out,status,err);
}
int garage_call(sqlite3 *db,const char *method,const char *path,const char *data,char **out) {
    *out=NULL;
    if(!strcmp(method,"GET") && !strcmp(path,"/api/info")) {
        *out=garage_scalar(db,"SELECT json_object('garage',value,'local',json('true'),'schema',1) FROM meta WHERE key='garage'");
        return *out?200:fail(out,500,"Garage identity unavailable");
    }
    if(!strcmp(method,"GET") && (!strcmp(path,"/api/changes") || !strncmp(path,"/api/changes?after=",19))) {
        char *end=NULL;sqlite3_int64 n=0;
        if(path[12]) {errno=0;n=strtoll(path+19,&end,10);if(end==path+19 || *end || errno || n<0) return fail(out,400,"Invalid cursor");}
        return changes(db,n,out);
    }
    if(!strcmp(method,"POST")&&!strcmp(path,"/api/changes")) return accept(db,data?data:"",out);
    /* What the calendar app's host also answers: nothing of it is here. */
    if(!strcmp(path,"/api/events")) return (*out=sqlite3_mprintf("{\"events\":[],\"badLines\":0}"))?200:500;
    if(!strcmp(path,"/api/can/status")||!strcmp(path,"/api/can/interfaces"))
        return (*out=sqlite3_mprintf("{\"active\":false,\"interfaces\":[],\"status\":\"NOT CONNECTED\"}"))?200:500;
    if(!strcmp(path,"/api/share")) return (*out=sqlite3_mprintf("{\"enabled\":false,\"canHost\":false}"))?200:500;
    return fail(out,404,"Unknown operation");
}
