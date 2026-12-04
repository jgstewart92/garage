/* The local listener is a desktop capability. The separate shared listener always requires the pairing key. */
#include "store.h"
#include "can/capture.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdint.h>
#include <errno.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>
#include <direct.h>
#define strcasecmp _stricmp
#define strncasecmp _strnicmp
#define close_socket closesocket
typedef SOCKET sock_t;
#define BAD_SOCKET INVALID_SOCKET
#else
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <ifaddrs.h>
#include <net/if.h>
#define close_socket close
typedef int sock_t;
#define BAD_SOCKET (-1)
#endif
#include <limits.h>
#include <stdbool.h>
#define PATHCAP 8192
#define BODY_MAX (16U*1024U*1024U)
static volatile int active=1;
void schedule_request_stop(void){active=0;}
static void (*ready_callback)(int);
void schedule_set_ready(void (*callback)(int)){ready_callback=callback;}
static sqlite3 *db;
static char dbpath[PATHCAP],webroot[PATHCAP],pairkey[100],sharehost[100];
static int port=48739,shared_port;
static sock_t shared=BAD_SOCKET;
static void stop_signal(int unused){(void)unused;active=0;}
static int ok_send(sock_t fd,const void *p,size_t n){
    const char *s=p;
    while(n){int len=n>65536?65536:(int)n;int k=send(fd,s,len,0);if(k<=0)return 0;s+=k;n-=(size_t)k;}
    return 1;
}
static sock_t listen_at(int requested,bool lan){
    sock_t fd=socket(AF_INET,SOCK_STREAM,0);if(fd==BAD_SOCKET)return fd;
    int yes=1;
#ifdef _WIN32
    setsockopt(fd,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,(const char*)&yes,sizeof(yes));
#else
    setsockopt(fd,SOL_SOCKET,SO_REUSEADDR,&yes,sizeof(yes));fcntl(fd,F_SETFD,FD_CLOEXEC);
#endif
    struct sockaddr_in a={0};a.sin_family=AF_INET;a.sin_port=htons((unsigned short)requested);a.sin_addr.s_addr=htonl(lan?INADDR_ANY:INADDR_LOOPBACK);
    if(bind(fd,(struct sockaddr*)&a,sizeof(a))||listen(fd,20)){close_socket(fd);return BAD_SOCKET;}
    return fd;
}
static int listener_port(sock_t fd){
    struct sockaddr_in address={0};
#ifdef _WIN32
    int size=sizeof address;
#else
    socklen_t size=sizeof address;
#endif
    return getsockname(fd,(struct sockaddr*)&address,&size)==0?ntohs(address.sin_port):0;
}
static void lan_address(void){
    snprintf(sharehost,sizeof sharehost,"localhost");
#ifndef _WIN32
    struct ifaddrs *ifs=NULL;
    if(getifaddrs(&ifs)==0){
        for(struct ifaddrs *i=ifs;i;i=i->ifa_next)if(i->ifa_addr && i->ifa_addr->sa_family==AF_INET && (i->ifa_flags&IFF_UP) && !(i->ifa_flags&IFF_LOOPBACK)){
            char s[INET_ADDRSTRLEN];if(inet_ntop(AF_INET,&((struct sockaddr_in*)i->ifa_addr)->sin_addr,s,sizeof(s))){
                snprintf(sharehost,sizeof sharehost,"%s",s);uint32_t h=ntohl(((struct sockaddr_in*)i->ifa_addr)->sin_addr.s_addr);
                if((h>>24)==10||(h>>20)==0xAC1||(h>>16)==0xC0A8)break;   /* 10/8, 172.16/12, 192.168/16 */
            }
        }
        freeifaddrs(ifs);
    }
#else
    gethostname(sharehost,sizeof(sharehost)-1);
#endif
}
static int toggle_share(bool enabled){
    if(!enabled && shared!=BAD_SOCKET){close_socket(shared);shared=BAD_SOCKET;}
    if(enabled && shared==BAD_SOCKET){
        shared=listen_at(shared_port,true);
        if(shared!=BAD_SOCKET && shared_port==0)shared_port=listener_port(shared);
        if(shared!=BAD_SOCKET && !shared_port){close_socket(shared);shared=BAD_SOCKET;}
    }
    if(enabled && shared==BAD_SOCKET)return 0;
    return sqlite3_exec(db,enabled?"INSERT OR REPLACE INTO meta VALUES('share','1')":"INSERT OR REPLACE INTO meta VALUES('share','0')",NULL,NULL,NULL)==SQLITE_OK;
}
static int token_file(void){
    char *name=sqlite3_mprintf("%s.pair",dbpath);if(!name)return 0;
    FILE *f=fopen(name,"rb");
    if(f){size_t n=fread(pairkey,1,64,f);fclose(f);sqlite3_free(name);if(n!=64)return 0;
        pairkey[64]=0;for(int i=0;i<64;i++)if(!isxdigit((unsigned char)pairkey[i]))return 0;return 1;}
    char *key=garage_scalar(db,"SELECT lower(hex(randomblob(32)))");
    if(!key){sqlite3_free(name);return 0;}
    f=fopen(name,"wbx");sqlite3_free(name);
    bool ok=f && fwrite(key,1,64,f)==64;
    if(f && fclose(f))ok=false;
    if(ok)snprintf(pairkey,sizeof pairkey,"%s",key);
    sqlite3_free(key);return ok;
}
static int equal_token(const char *v){size_t n=strlen(pairkey);if(strncmp(v,"Bearer ",7)||strlen(v+7)!=n)return 0;unsigned diff=0;for(size_t i=0;i<n;i++)diff|=(unsigned char)(v[7+i]^pairkey[i]);return !diff;}
static void headers(sock_t fd,int code,const char *mime,size_t n,const char *origin,const char *extra){
    const char *why=code==200?"OK":code==204?"No Content":code==400?"Bad Request":code==401?"Unauthorized":code==403?"Forbidden":code==404?"Not Found":code==409?"Conflict":code==413?"Content Too Large":code==503?"Unavailable":"Error";
    char *h=sqlite3_mprintf("HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %llu\r\nConnection: close\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\n%s%s%s%s\r\n",
        code,why,mime,(unsigned long long)n,origin?"Access-Control-Allow-Origin: ":"",origin?origin:"",origin?"\r\nVary: Origin\r\nAccess-Control-Allow-Methods: GET, POST, OPTIONS\r\nAccess-Control-Allow-Headers: Authorization, Content-Type\r\nAccess-Control-Allow-Private-Network: true\r\n":"",extra?extra:"");
    if(h){ok_send(fd,h,strlen(h));sqlite3_free(h);}
}
static void json_reply(sock_t fd,int code,const char *json,const char *origin){
    if(!json)json="{\"error\":\"Out of memory\"}";
    size_t n=strlen(json);headers(fd,code,"application/json; charset=utf-8",n,origin,NULL);ok_send(fd,json,n);
}
static int stream_file(sock_t fd,const char *p,const char *mime,const char *origin,const char *extra){
    FILE *f=fopen(p,"rb");if(!f)return 0;
    if(fseek(f,0,SEEK_END)){fclose(f);return 0;}
    long n=ftell(f);if(n<0||fseek(f,0,SEEK_SET)){fclose(f);return 0;}
    headers(fd,200,mime,(size_t)n,origin,extra);
    char buf[16384];size_t k;
    while((k=fread(buf,1,sizeof(buf),f))>0 && ok_send(fd,buf,k)){}
    fclose(f);return 1;
}
static void asset(sock_t fd,const char *path){
    if(*path=='/')path++;
    if(!*path)path="index.html";
    if(strstr(path,"..")||strchr(path,'/')||strspn(path,"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.")!=strlen(path)){
        json_reply(fd,404,"{\"error\":\"Unknown asset\"}",NULL);return;
    }
    const char *ext=strrchr(path,'.'),*mime=NULL;
    if(ext){if(!strcmp(ext,".html"))mime="text/html; charset=utf-8";
        else if(!strcmp(ext,".css"))mime="text/css; charset=utf-8";
        else if(!strcmp(ext,".js")||!strcmp(ext,".mjs"))mime="text/javascript; charset=utf-8";
        else if(!strcmp(ext,".json")||!strcmp(ext,".webmanifest"))mime="application/json";
        else if(!strcmp(ext,".csv"))mime="text/csv; charset=utf-8";
        else if(!strcmp(ext,".wasm"))mime="application/wasm";
        else if(!strcmp(ext,".svg"))mime="image/svg+xml";
        else if(!strcmp(ext,".png"))mime="image/png";}
    char *p=sqlite3_mprintf("%s/%s",webroot,path);
    if(!mime||!p||!stream_file(fd,p,mime,NULL,"Content-Security-Policy: default-src 'self'; script-src 'self' 'wasm-unsafe-eval'; style-src 'self' 'unsafe-inline'; img-src 'self' data:; connect-src 'self' https: http:; worker-src 'self'; object-src 'none'; base-uri 'none'; frame-ancestors 'none'\r\n"))
        json_reply(fd,404,"{\"error\":\"Asset unavailable\"}",NULL);
    sqlite3_free(p);
}
static char *get_text(const char *body,const char *key){
    sqlite3_stmt *s=NULL;char *out=NULL;
    if(sqlite3_prepare_v2(db,"SELECT json_extract(?1,?2) WHERE json_valid(?1) AND json_type(?1,?2) IN ('text','true','false')",-1,&s,NULL)==SQLITE_OK){
        sqlite3_bind_text(s,1,body,-1,SQLITE_STATIC);sqlite3_bind_text(s,2,key,-1,SQLITE_STATIC);
        if(sqlite3_step(s)==SQLITE_ROW)out=sqlite3_mprintf("%s",sqlite3_column_text(s,0));}
    sqlite3_finalize(s);return out;
}
static char *calendar_feed(bool local){
#ifdef _WIN32
    const char *roaming=getenv("APPDATA");
    char path[PATHCAP];
    snprintf(path,sizeof path,"%s/Schedule/events.tsv",roaming?roaming:".");
#else
    const char *config=getenv("XDG_CONFIG_HOME"), *home=getenv("HOME");
    char path[PATHCAP];
    if(config && *config)snprintf(path,sizeof path,"%s/schedule/events.tsv",config);
    else snprintf(path,sizeof path,"%s/.config/schedule/events.tsv",home?home:"");
#endif
    FILE *f=local?fopen(path,"rb"):NULL;
    sqlite3_str *out=sqlite3_str_new(db);sqlite3_str_appendall(out,"{\"events\":[");
    sqlite3_stmt *s=NULL;int count=0,bad=0;
    if(f && sqlite3_prepare_v2(db,"SELECT json_object('date',?1,'time',?2,'title',?3,'source',?4) WHERE length(?1)=10 AND date(?1,'+0 days')=?1 AND (?2='' OR (length(?2)=5 AND ?2 GLOB '[0-2][0-9]:[0-5][0-9]' AND substr(?2,1,2)<'24'))",-1,&s,NULL)==SQLITE_OK){
        sqlite3_str *line=sqlite3_str_new(db);int c;
        do {
            c=fgetc(f);
            if(c!=EOF && c!='\n'){sqlite3_str_appendchar(line,1,(char)c);continue;}
            char *text=sqlite3_str_finish(line);line=sqlite3_str_new(db);
            if(!text)continue;
            size_t n=strlen(text);if(n && text[n-1]=='\r')text[n-1]=0;
            if(text[0]!='#' && text[strspn(text," \t\r")]){
                char *time=strchr(text,'\t'),*title=time?strchr(time+1,'\t'):NULL;
                if(time && title && !strchr(text,'\r')){
                    *time++=0;*title++=0;char *src=strchr(title,'\t');if(src)*src++=0;
                    sqlite3_reset(s);sqlite3_bind_text(s,1,text,-1,SQLITE_TRANSIENT);sqlite3_bind_text(s,2,time,-1,SQLITE_TRANSIENT);
                    sqlite3_bind_text(s,3,title,-1,SQLITE_TRANSIENT);sqlite3_bind_text(s,4,src?src:"",-1,SQLITE_TRANSIENT);
                    if(*title && sqlite3_step(s)==SQLITE_ROW){if(count++)sqlite3_str_appendchar(out,1,',');sqlite3_str_appendall(out,(const char*)sqlite3_column_text(s,0));}else bad++;
                }else bad++;
            }
            sqlite3_free(text);
        }while(c!=EOF);
        sqlite3_free(sqlite3_str_finish(line));
    }
    sqlite3_finalize(s);if(f)fclose(f);sqlite3_str_appendf(out,"],\"badLines\":%d}",bad);return sqlite3_str_finish(out);
}
static bool private_address(uint32_t address){
    uint32_t a=ntohl(address);
    return (a>>24)==127 || (a>>24)==10 || (a>>20)==0xac1 || (a>>16)==0xc0a8 || (a>>16)==0xa9fe;
}
static void handle(sock_t fd,bool lan){
    char head[16385];size_t got=0;char *split=NULL;
    while(got<sizeof(head)-1){int n=recv(fd,head+got,(int)(sizeof(head)-1-got),0);if(n<=0)return;got+=(size_t)n;head[got]=0;if((split=strstr(head,"\r\n\r\n")))break;}
    if(!split){json_reply(fd,400,"{\"error\":\"Invalid headers\"}",NULL);return;}
    size_t offset=(size_t)(split-head)+4;*split=0;
    char *first=strstr(head,"\r\n");if(!first)return;*first=0;
    char method[12],path[1024],version[24];if(sscanf(head,"%11s %1023s %23s",method,path,version)!=3 || path[0]!='/')return;
    char *auth="",*origin=NULL,*host="",*content="",*length=NULL;bool transfer=false;
    for(char *line=first+2;line && *line;){
        char *next=strstr(line,"\r\n");if(next){*next=0;next+=2;}
        char *v=strchr(line,':');if(!v)return;*v++=0;while(*v==' '||*v=='\t')v++;
        if(!strcasecmp(line,"host"))host=v;else if(!strcasecmp(line,"origin"))origin=v;
        else if(!strcasecmp(line,"authorization"))auth=v;else if(!strcasecmp(line,"content-length")){if(length)return;length=v;}
        else if(!strcasecmp(line,"content-type"))content=v;else if(!strcasecmp(line,"transfer-encoding"))transfer=true;
        line=next;
    }
    char expect1[70],expect2[70],localorigin[128];snprintf(expect1,sizeof expect1,"localhost:%d",port);snprintf(expect2,sizeof expect2,"127.0.0.1:%d",port);
    if(!lan && (strcasecmp(host,expect1)&&strcasecmp(host,expect2))){json_reply(fd,403,"{\"error\":\"Use localhost\"}",NULL);return;}
    snprintf(localorigin,sizeof localorigin,"http://%s",!strcasecmp(host,expect1)?expect1:expect2);
    bool api=!strncmp(path,"/api/",5);
    if(!lan && api && origin && strcasecmp(origin,localorigin)){json_reply(fd,403,"{\"error\":\"Unpaired origin\"}",NULL);return;}
    if(lan && !strcmp(method,"OPTIONS")){headers(fd,204,"text/plain",0,origin,NULL);return;}
    if(lan && api && !equal_token(auth)){json_reply(fd,401,"{\"error\":\"Pair this device with the garage key\"}",origin);return;}
    if(!api){if(!strcmp(method,"GET")){char *q=strchr(path,'?');if(q)*q=0;asset(fd,path);}else json_reply(fd,404,"{}",NULL);return;}
    const char *cors=lan?origin:NULL;
    if(!strcmp(path,"/api/read-backup") && !strcmp(method,"POST")){
        if(lan){json_reply(fd,403,"{\"error\":\"Open a SQLite backup on its local host\"}",cors);return;}
        if(transfer || !length || !*length || strspn(length,"0123456789")!=strlen(length) || strcasecmp(content,"application/vnd.sqlite3")){
            json_reply(fd,400,"{\"error\":\"Send a Schedule SQLite file\"}",NULL);return;}
        errno=0;unsigned long long bytes=strtoull(length,NULL,10);
        if(errno || bytes>(unsigned long long)sqlite3_limit(db,SQLITE_LIMIT_LENGTH,-1)){
            json_reply(fd,413,"{\"error\":\"Backup exceeds the SQLite exchange limit\"}",NULL);return;}
        char *nonce=garage_scalar(db,"SELECT lower(hex(randomblob(16)))"),*tmp=nonce?sqlite3_mprintf("%s.read-%s",dbpath,nonce):NULL;sqlite3_free(nonce);
        FILE *f=tmp?fopen(tmp,"wbx"):NULL;if(!f){sqlite3_free(tmp);json_reply(fd,500,"{\"error\":\"Cannot open local backup reader\"}",NULL);return;}
        size_t firstbytes=got-offset;if(firstbytes>bytes)firstbytes=(size_t)bytes;
        bool ok=fwrite(head+offset,1,firstbytes,f)==firstbytes;bytes-=firstbytes;
        char buf[16384];while(ok && bytes){int n=recv(fd,buf,(int)(bytes>sizeof buf?sizeof buf:bytes),0);
            if(n<=0)ok=false;else{ok=fwrite(buf,1,(size_t)n,f)==(size_t)n;bytes-=(size_t)n;}}
        if(fclose(f))ok=false;
        char *j=NULL;int status=ok?garage_read_backup(tmp,&j):400;
        remove(tmp);sqlite3_free(tmp);json_reply(fd,status,j?j:"{\"error\":\"Incomplete backup\"}",NULL);sqlite3_free(j);return;
    }
    if(transfer || (!strcmp(method,"POST") && strncasecmp(content,"application/json",16))){json_reply(fd,400,"{\"error\":\"Send a JSON request\"}",cors);return;}
    char *end=NULL;unsigned long size=length?strtoul(length,&end,10):0;
    if((length && (!*length||*end)) || size>BODY_MAX){json_reply(fd,413,"{\"error\":\"Request too large\"}",cors);return;}
    char *body=malloc(size+1);if(!body)return;
    size_t copied=got-offset;if(copied>size)copied=size;memcpy(body,head+offset,copied);
    while(copied<size){int n=recv(fd,body+copied,(int)(size-copied),0);if(n<=0){free(body);return;}copied+=(size_t)n;}
    body[size]=0;if(strlen(body)!=size){free(body);json_reply(fd,400,"{}",cors);return;}
    if(!strcmp(path,"/api/events") && !strcmp(method,"GET")){
        char *j=calendar_feed(!lan);json_reply(fd,200,j,cors);sqlite3_free(j);free(body);return;
    }
    if(!strcmp(path,"/api/backup") && !strcmp(method,"GET")){
        char *suffix=garage_scalar(db,"SELECT lower(hex(randomblob(10)))");
        char *tmp=suffix?sqlite3_mprintf("%s.bak-%s",dbpath,suffix):NULL;sqlite3_free(suffix);
        if(!tmp||garage_backup(db,tmp)!=SQLITE_OK||!stream_file(fd,tmp,"application/vnd.sqlite3",cors,"Content-Disposition: attachment; filename=\"garage.sqlite3\"\r\n"))
            json_reply(fd,500,"{\"error\":\"Backup failed\"}",cors);
        if(tmp){remove(tmp);sqlite3_free(tmp);}free(body);return;
    }
    if(!strcmp(path,"/api/share")||!strcmp(path,"/api/pair")){
        if(lan){json_reply(fd,403,"{\"error\":\"Sharing is managed on the host\"}",cors);free(body);return;}
        if(!strcmp(method,"POST")){
            char *v=get_text(body,"$.enabled");int ok=v && toggle_share(!strcmp(v,"1"));sqlite3_free(v);
            if(!ok){json_reply(fd,503,"{\"error\":\"Cannot change the shared listener\"}",NULL);free(body);return;}
        }
        char *j=sqlite3_mprintf("{\"enabled\":%s,\"host\":\"%s\",\"port\":%d,\"token\":\"%s\"}",shared==BAD_SOCKET?"false":"true",sharehost,shared_port,pairkey);
        json_reply(fd,200,j,NULL);sqlite3_free(j);free(body);return;
    }
    if(!strncmp(path,"/api/can/",9)){
        char *j=NULL;int st=404;
        if(!strcmp(method,"GET")&&!strcmp(path,"/api/can/status"))st=sc_can_status(&j);
        if(!strcmp(method,"GET")&&!strcmp(path,"/api/can/interfaces"))st=sc_can_interfaces(&j);
        if(!strcmp(method,"POST")&&!strcmp(path,"/api/can/stop"))st=sc_can_stop(&j);
        if(!strcmp(method,"POST")&&!strcmp(path,"/api/can/start")){
            char *v=get_text(body,"$.vehicle"),*job=get_text(body,"$.job"),*iface=get_text(body,"$.interface");
            if(v&&*v&&iface)st=sc_can_start(dbpath,v,job?job:"",iface,&j);else st=400;
            sqlite3_free(v);sqlite3_free(job);sqlite3_free(iface);
        }
        json_reply(fd,st?st:200,j?j:"{\"error\":\"Capture interface unavailable; select a paired receiver\"}",cors);free(j);free(body);return;
    }
    char *j=NULL;int st=garage_call(db,method,path,body,&j);
    if(lan&&!strcmp(path,"/api/info")&&st==200){sqlite3_free(j);j=garage_scalar(db,"SELECT json_object('garage',value,'local',json('false'),'schema',1) FROM meta WHERE key='garage'");}
    json_reply(fd,st,j,cors);sqlite3_free(j);free(body);
}
static void serve_one(sock_t listener,bool lan){
    struct sockaddr_in a;
#ifdef _WIN32
    int n=sizeof(a);
#else
    socklen_t n=sizeof(a);
#endif
    sock_t c=accept(listener,(struct sockaddr*)&a,&n);if(c==BAD_SOCKET)return;
    if(!lan || private_address(a.sin_addr.s_addr)){
#ifdef _WIN32
        DWORD wait=5000;
#else
        struct timeval wait={5,0};
#endif
        setsockopt(c,SOL_SOCKET,SO_RCVTIMEO,(const char*)&wait,sizeof(wait));setsockopt(c,SOL_SOCKET,SO_SNDTIMEO,(const char*)&wait,sizeof(wait));handle(c,lan);
    }
    close_socket(c);
}
int schedule_serve(const char *file,const char *assets,int requested,bool show,bool init_only){
    if(strlen(file)>=sizeof dbpath||strlen(assets)>=sizeof webroot || requested<0||requested>=65535)return 2;
    strcpy(dbpath,file);strcpy(webroot,assets);port=requested;
#ifndef _WIN32
    umask(0077);signal(SIGPIPE,SIG_IGN);signal(SIGTERM,stop_signal);signal(SIGINT,stop_signal);
#else
    WSADATA wsa;if(WSAStartup(MAKEWORD(2,2),&wsa))return 1;
#endif
    if(garage_open(dbpath,&db)!=SQLITE_OK){fprintf(stderr,"Cannot open Schedule database: %s\n",sqlite3_errmsg(db));sqlite3_close(db);return 1;}
    if(init_only){sqlite3_close(db);return 0;}
    sock_t local=listen_at(port,false);
    if(local==BAD_SOCKET){fprintf(stderr,"Schedule local port unavailable\n");sqlite3_close(db);return 1;}
    port=listener_port(local);
    if(!port){close_socket(local);sqlite3_close(db);return 1;}
    shared_port=requested?port+1:0;
    if(!token_file()){fprintf(stderr,"Cannot open the local pairing identity\n");close_socket(local);sqlite3_close(db);return 1;}
    lan_address();
    char *enabled=garage_scalar(db,"SELECT value FROM meta WHERE key='share'");
    if(enabled&&!strcmp(enabled,"1")&&!toggle_share(true))fprintf(stderr,"Shared listener unavailable\n");
    sqlite3_free(enabled);
    sc_can_recover(dbpath);
    printf("Schedule ready http://127.0.0.1:%d/\n",port);fflush(stdout);
    if(ready_callback)ready_callback(port);
#ifdef _WIN32
    if(show){char url[90];snprintf(url,sizeof url,"http://127.0.0.1:%d/",port);ShellExecuteA(NULL,"open",url,NULL,NULL,SW_SHOWNORMAL);}
#else
    (void)show;
#endif
    while(active){
        fd_set readset;FD_ZERO(&readset);FD_SET(local,&readset);
        sock_t lan=shared;if(lan!=BAD_SOCKET)FD_SET(lan,&readset);
        struct timeval timeout={1,0};
        int r=select((int)((lan!=BAD_SOCKET && lan>local?lan:local)+1),&readset,NULL,NULL,&timeout);
        if(r<=0)continue;
        if(FD_ISSET(local,&readset))serve_one(local,false);
        if(lan!=BAD_SOCKET && lan==shared && FD_ISSET(lan,&readset))serve_one(lan,true);
    }
    sc_can_shutdown();
    if(shared!=BAD_SOCKET)close_socket(shared);
    close_socket(local);sqlite3_close(db);return 0;
}
