#include "store.h"
#include <stdlib.h>
#include <string.h>

/* Decode a Schedule backup through SQLite's own file reader. Never execute SQL from the file. */
int garage_read_backup(const char *file,char **out){
    sqlite3 *b=NULL;sqlite3_stmt *s=NULL;int status=400;*out=NULL;
    /* The uploaded snapshot is closed and private to this call. Immutable mode also
       allows older WAL-mode snapshots to be read without creating WAL/SHM files. */
    sqlite3_str *uri=sqlite3_str_new(NULL);
    sqlite3_str_appendall(uri,"file:");
    for(const unsigned char *p=(const unsigned char*)file;*p;p++){
        if(*p=='%' || *p=='?' || *p=='#')sqlite3_str_appendf(uri,"%%%02X",(unsigned)*p);
        else sqlite3_str_appendchar(uri,1,(char)*p);
    }
    sqlite3_str_appendall(uri,"?immutable=1");
    char *name=sqlite3_str_finish(uri);
    if(!name)goto done;
    int opened=sqlite3_open_v2(name,&b,SQLITE_OPEN_READONLY|SQLITE_OPEN_URI|SQLITE_OPEN_NOMUTEX,NULL);sqlite3_free(name);
    if(opened!=SQLITE_OK)goto done;
    sqlite3_db_config(b,SQLITE_DBCONFIG_TRUSTED_SCHEMA,0,NULL);
    sqlite3_exec(b,"PRAGMA query_only=ON",NULL,NULL,NULL);
    char *check=garage_scalar(b,"SELECT count(*) FROM sqlite_schema WHERE type='table' AND name IN ('meta','operations') AND sql NOT LIKE 'CREATE VIRTUAL TABLE%'");
    int ok=check && !strcmp(check,"2");sqlite3_free(check);if(!ok)goto done;
    check=garage_scalar(b,"PRAGMA user_version");ok=check && !strcmp(check,"1");sqlite3_free(check);if(!ok)goto done;
    check=garage_scalar(b,"PRAGMA quick_check");ok=check && !strcmp(check,"ok");sqlite3_free(check);if(!ok)goto done;
    if(sqlite3_prepare_v2(b,"SELECT value FROM meta WHERE key='garage' AND typeof(value)='text' AND length(value)>0",-1,&s,NULL)!=SQLITE_OK || sqlite3_step(s)!=SQLITE_ROW)goto done;
    sqlite3_finalize(s);s=NULL;
    *out=garage_scalar(b,"SELECT json_object('format','schedule-garage','version',1,'garage',(SELECT value FROM meta WHERE key='garage'),'ops',"
        "json((SELECT json_group_array(json_object('id',id,'type',type,'key',entity,'parent',parent,'body',json(body))) FROM (SELECT * FROM operations ORDER BY seq))))");
    if(*out)status=200;
done:
    sqlite3_finalize(s);if(b)sqlite3_close(b);
    if(!*out)*out=sqlite3_mprintf("{\"error\":\"This file is not a valid Schedule SQLite backup\"}");
    return status;
}
