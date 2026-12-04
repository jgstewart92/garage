#include "garage_screen.h"
#include "store.h"
#include "view.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/time.h>

static sqlite3 *garage;
static char dbfile[8192],vehicle[192],message[300],edit[8][320];
static int last_version=-1,vehicle_slot,section,offset,row_top,tab_top,form,field,form_top,form_step,form_actions;
static const char *sections[]={"Due","History","Specs","Jobs","Parts","CAN"};
static const char *forms[][8]={{0},{"Date (YYYY-MM-DD)","Work","Odometer (mi)","Notes","Task name (optional)","Part name or number","Quantity used",NULL},{"Vehicle name","Year","Make","Model","Trim",NULL}};
static void output(char *to,size_t cap,const char *s){snprintf(to,cap,"%s",s?s:"");}
static char *scalar(const char *sql){return garage?garage_scalar(garage,sql):NULL;}
void gs_init(void){
    const char *d=getenv("XDG_DATA_HOME"),*h=getenv("HOME"),*override=getenv("SCHEDULE_GARAGE_DB");char dir[4000];
    if(override && *override)output(dbfile,sizeof dbfile,override);
    else{
        if(d && *d)snprintf(dir,sizeof dir,"%s/schedule",d);
        else snprintf(dir,sizeof dir,"%s/.local/share/schedule",h?h:".");
        if(mkdir(dir,0700)&&errno!=EEXIST){output(message,sizeof message,"Cannot create the garage data folder");return;}
        snprintf(dbfile,sizeof dbfile,"%s/garage.sqlite3",dir);
    }
    if(garage_open(dbfile,&garage)!=SQLITE_OK){output(message,sizeof message,"Cannot open the garage database");sqlite3_close(garage);garage=NULL;}
}
void gs_close(void){sqlite3_close(garage);garage=NULL;}
bool gs_changed(void){
    if(!garage)return false;
    char *s=scalar("PRAGMA data_version");int v=s?atoi(s):-1;sqlite3_free(s);
    bool changed=v!=last_version;last_version=v;return changed;
}
void gs_calendar(void (*add)(const char*,const char*)){
    sqlite3_stmt *s=NULL;
    if(garage && sqlite3_prepare_v2(garage,"SELECT d.due_date,v.name||' - '||d.name FROM due_calendar d JOIN vehicles v ON v.id=d.vehicle WHERE d.due_date IS NOT NULL ORDER BY d.due_date", -1,&s,NULL)==SQLITE_OK)
        while(sqlite3_step(s)==SQLITE_ROW)add((const char*)sqlite3_column_text(s,0),(const char*)sqlite3_column_text(s,1));
    sqlite3_finalize(s);
}
static char *select_vehicle(void){
    char *n=scalar("SELECT count(*) FROM vehicles");int count=n?atoi(n):0;sqlite3_free(n);
    vehicle[0]=0;if(!count)return sqlite3_mprintf("No vehicles yet");
    vehicle_slot=(vehicle_slot%count+count)%count;sqlite3_stmt *s=NULL;char *name=NULL;
    if(sqlite3_prepare_v2(garage,"SELECT id,name FROM vehicles ORDER BY name LIMIT 1 OFFSET ?",-1,&s,NULL)==SQLITE_OK){
        sqlite3_bind_int(s,1,vehicle_slot);
        if(sqlite3_step(s)==SQLITE_ROW){output(vehicle,sizeof vehicle,(const char*)sqlite3_column_text(s,0));name=sqlite3_mprintf("%s",sqlite3_column_text(s,1));}}
    sqlite3_finalize(s);return name;
}
static void start_form(int next){
    if(!garage || (next==1 && !*vehicle))return;
    form=next;field=0;memset(edit,0,sizeof edit);message[0]=0;
    if(form==1){time_t t=time(NULL);struct tm tm;localtime_r(&t,&tm);strftime(edit[0],sizeof edit[0],"%Y-%m-%d",&tm);output(edit[6],sizeof edit[6],"1");}
    SDL_StartTextInput(win);dirty=1;
}
static void leave_form(void){form=0;SDL_StopTextInput(win);dirty=1;}
static bool match_entry(const char *input,const char *query,char *key,size_t cap){
    key[0]=0;if(!*input)return true;
    sqlite3_stmt *s=NULL;bool found=false;
    if(sqlite3_prepare_v2(garage,query,-1,&s,NULL)==SQLITE_OK){
        sqlite3_bind_text(s,1,vehicle,-1,SQLITE_STATIC);sqlite3_bind_text(s,2,input,-1,SQLITE_STATIC);
        if(sqlite3_step(s)==SQLITE_ROW){
            output(key,cap,(const char*)sqlite3_column_text(s,0));found=sqlite3_step(s)==SQLITE_DONE;
        }
    }
    sqlite3_finalize(s);return found;
}
static void save_form(void){
    if(!form||!garage)return;
    if((form==1 && (!*edit[0]||!*edit[1])) || (form==2 && !*edit[0])){output(message,sizeof message,"Enter the required name or service and date");return;}
    if(form==1){
        sqlite3_stmt *s=NULL;bool valid=false;
        if(sqlite3_prepare_v2(garage,"SELECT length(?1)=10 AND date(?1,'+0 days')=?1",-1,&s,NULL)==SQLITE_OK){sqlite3_bind_text(s,1,edit[0],-1,SQLITE_STATIC);if(sqlite3_step(s)==SQLITE_ROW)valid=sqlite3_column_int(s,0);}
        sqlite3_finalize(s);if(!valid){output(message,sizeof message,"Enter a valid YYYY-MM-DD date");return;}
    }
    double miles=0;
    if(form==1 && *edit[2]){char *e;errno=0;miles=strtod(edit[2],&e);if(*e||errno||!(miles>=0)||miles>1e10){output(message,sizeof message,"Enter a valid odometer reading");return;}}
    char task[320]="",part[320]="";double qty=0;
    if(form==1){
        if(!match_entry(edit[4],"SELECT entity FROM current_records WHERE type='task' AND body->>'$.vehicle'=?1 AND (entity=?2 OR body->>'$.name'=?2 COLLATE NOCASE)",task,sizeof task)){
            output(message,sizeof message,"Enter one matching task name from Due");return;
        }
        if(!match_entry(edit[5],"SELECT id FROM parts WHERE (id=?2 OR name=?2 COLLATE NOCASE OR number=?2 COLLATE NOCASE) AND (coalesce(json_array_length(body,'$.vehicles'),0)=0 OR EXISTS(SELECT 1 FROM json_each(body,'$.vehicles') WHERE value=?1))",part,sizeof part)){
            output(message,sizeof message,"Enter one fitting part name or number from Parts");return;
        }
        if(*part){char *end;errno=0;qty=strtod(edit[6],&end);if(errno||*end||!(qty>0)||qty>1e9){
            output(message,sizeof message,"Enter a positive quantity for the part used");return;}}
    }
    sqlite3_stmt *s=NULL;
    const char *sql=form==1?
      "SELECT json_object('vehicle',?1,'date',?2,'work',?3,'odometer',?4,'note',?5,'parts',json(CASE WHEN ?7='' THEN '[]' ELSE json_array(json_object('part',?7,'qty',?8)) END),'task',?6,'status','done','segment',coalesce((SELECT segment FROM vehicles WHERE id=?1),'original'))":
      "SELECT json_object('name',?1,'year',?2,'make',?3,'model',?4,'trim',?5,'segment','current')";
    if(sqlite3_prepare_v2(garage,sql,-1,&s,NULL)!=SQLITE_OK)return;
    if(form==1){sqlite3_bind_text(s,1,vehicle,-1,SQLITE_STATIC);sqlite3_bind_text(s,2,edit[0],-1,SQLITE_STATIC);sqlite3_bind_text(s,3,edit[1],-1,SQLITE_STATIC);if(*edit[2])sqlite3_bind_double(s,4,miles);sqlite3_bind_text(s,5,edit[3],-1,SQLITE_STATIC);
        sqlite3_bind_text(s,6,task,-1,SQLITE_STATIC);sqlite3_bind_text(s,7,part,-1,SQLITE_STATIC);sqlite3_bind_double(s,8,qty);}
    else for(int i=0;i<5;i++)sqlite3_bind_text(s,i+1,edit[i],-1,SQLITE_STATIC);
    char *b=sqlite3_step(s)==SQLITE_ROW?sqlite3_mprintf("%s",sqlite3_column_text(s,0)):NULL;sqlite3_finalize(s);
    char *id=scalar("SELECT lower(hex(randomblob(16)))"),*g=scalar("SELECT value FROM meta WHERE key='garage'");
    char *request=b&&id&&g?sqlite3_mprintf("{\"garage\":\"%s\",\"ops\":[{\"id\":\"%s\",\"type\":\"%s\",\"key\":\"%s\",\"parent\":\"\",\"body\":%s}]}",g,id,form==1?"service":"vehicle",id,b):NULL,*reply=NULL;
    int status=request?garage_call(garage,"POST","/api/changes",request,&reply):500;
    if(status==200){
        if(form==1){section=1;offset=0;}
        else{sqlite3_stmt *pos=NULL;if(sqlite3_prepare_v2(garage,"SELECT pos FROM (SELECT id,row_number() OVER (ORDER BY name)-1 pos FROM vehicles) WHERE id=?",-1,&pos,NULL)==SQLITE_OK){sqlite3_bind_text(pos,1,id,-1,SQLITE_STATIC);if(sqlite3_step(pos)==SQLITE_ROW)vehicle_slot=sqlite3_column_int(pos,0);}sqlite3_finalize(pos);}
        leave_form();last_version=-1;output(message,sizeof message,"Saved");
    }else output(message,sizeof message,"Could not save the entry");
    sqlite3_free(request);sqlite3_free(reply);sqlite3_free(b);sqlite3_free(id);sqlite3_free(g);
}
static const char *queries[]={
    "SELECT coalesce(due_date||' ','')||CASE WHEN due_miles IS NOT NULL THEN printf('%.0f mi',due_miles) WHEN due_date IS NULL THEN 'Needs baseline' ELSE '' END,"
    "name||CASE WHEN due_miles IS NOT NULL AND basis_segment<>current_segment THEN ' [prior odometer]' ELSE '' END"
    "||CASE WHEN basis_date IS NOT NULL OR basis_miles IS NOT NULL THEN '  /  '||coalesce(service_work,'Opening baseline')"
    "||coalesce('  '||basis_date,'')||CASE WHEN basis_miles IS NULL THEN '' ELSE printf('  %.0f mi',basis_miles) END ELSE '' END "
    "FROM maintenance_due WHERE vehicle=?1 ORDER BY due_date IS NULL,due_date,name LIMIT 150 OFFSET ?2",
    "SELECT coalesce(nullif(date,''),'Undated'),work||'  ['||coalesce(status,'unknown')||']' FROM service_history WHERE vehicle=?1 ORDER BY date DESC,id LIMIT 150 OFFSET ?2",
    "SELECT name,coalesce(value,'Unknown')||' '||coalesce(unit,'')||CASE WHEN confidence='UNVERIFIED' THEN '  [UNVERIFIED]' ELSE '' END FROM specifications WHERE vehicle=?1 ORDER BY category,name LIMIT 150 OFFSET ?2",
    "SELECT coalesce(status,'Open'),name FROM jobs WHERE vehicle=?1 ORDER BY status,name LIMIT 150 OFFSET ?2",
    "SELECT p.name,coalesce(p.number,'')||'   On hand: '||coalesce(b.on_hand,'Unknown') FROM parts p JOIN stock_balance b ON p.id=b.id WHERE EXISTS(SELECT 1 FROM json_each(p.body,'$.vehicles') WHERE value=?1) OR json_array_length(p.body,'$.vehicles')=0 ORDER BY p.name LIMIT 150 OFFSET ?2",
    "SELECT coalesce(status,'Unknown'),coalesce(interface,'')||'  '||coalesce(body->>'$.started','') FROM can_captures WHERE vehicle=?1 ORDER BY body->>'$.started' DESC LIMIT 150 OFFSET ?2"
};
void gs_draw(int top,int bottom){
    char *name=select_vehicle();int x=cw,y=top+lh/2;
    draw_fit(name?name:"Garage unavailable",G_FOCUS,x,y,out_w/cw-2);sqlite3_free(name);y+=2*lh;
    if(form){
        draw_str(form==1?"Log service":"Add vehicle",G_TEXT,x,y);y+=2*lh;
        int fields=form==1?7:5;form_top=y;form_step=(bottom-y-3*lh)/fields;
        if(form_step<lh)form_step=lh;
        if(form_step>lh+lh/2)form_step=lh+lh/2;
        for(int i=0;forms[form][i];i++){draw_str(forms[form][i],G_SECONDARY,x,y);draw_fit(edit[i][0]?edit[i]:(i==field?"_":""),i==field?G_FOCUS:G_TEXT,24*cw,y,out_w/cw-26);y+=form_step;}
        form_actions=y;draw_fit("Save (Enter)    Cancel (Esc)    Tab next field",G_FOCUS,x,y,out_w/cw-2);
    }else{
        draw_fit("Left/Right vehicle    N log service    A add vehicle    Enter full garage",G_TEXT,x,y,out_w/cw-2);y+=2*lh;tab_top=y;
        for(int i=0;i<6;i++)draw_str(sections[i],i==section?G_FOCUS:G_SECONDARY,x+i*10*cw,y);
        y+=2*lh;
        if(section==0){draw_str("Due date / mileage",G_SECONDARY,x,y);draw_fit("Task  /  based on",G_SECONDARY,x+out_w/(3*cw)*cw,y,out_w/(2*cw));y+=lh+lh/3;}
        row_top=y;
        sqlite3_stmt *s=NULL;int shown=0;
        if(garage && sqlite3_prepare_v2(garage,queries[section],-1,&s,NULL)==SQLITE_OK){
            sqlite3_bind_text(s,1,vehicle,-1,SQLITE_STATIC);sqlite3_bind_int(s,2,offset);
            while(y<bottom-lh*2 && sqlite3_step(s)==SQLITE_ROW){
                const char *a=(const char*)sqlite3_column_text(s,0),*b=(const char*)sqlite3_column_text(s,1);
                int col=out_w/(3*cw);draw_fit(a?a:"",G_SECONDARY,x,y,col-2);draw_fit(b?b:"",G_TEXT,x+col*cw,y,out_w/cw-col-3);shown++;y+=lh+lh/3;
            }}
        sqlite3_finalize(s);if(!shown)draw_fit(offset?"End of list":"No entries in this view",G_SECONDARY,x,row_top,out_w/cw-2);
        if(section==5 && garage){
            char *query=sqlite3_mprintf("SELECT 'Physical capture: '||physical_capture FROM vehicle_capture_status WHERE vehicle=%Q",vehicle);
            char *physical=scalar(query);if(physical)draw_fit(physical,G_SECONDARY,x,bottom-3*lh,out_w/cw-2);
            sqlite3_free(physical);sqlite3_free(query);
        }
        draw_fit("1-6 view   Up/Down scroll   Enter for search, editing, stock, sync and Record CAN",G_SECONDARY,x,bottom-2*lh,out_w/cw-2);
    }
    if(*message)draw_fit(message,G_WARNING,x,bottom-lh,out_w/cw-2);
}
bool gs_typing(void){return form!=0;}
void gs_text(const char *s){if(!form || !s)return;size_t n=strlen(edit[field]),l=strlen(s);if(n+l<sizeof edit[field])memcpy(edit[field]+n,s,l+1);dirty=1;}
static bool server_ready(const char *expected){
    int fd=socket(AF_INET,SOCK_STREAM,0);if(fd<0)return false;struct sockaddr_in a={0};a.sin_family=AF_INET;a.sin_port=htons(48739);a.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    struct timeval timeout={0,150000};
    setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof timeout);
    bool ok=false;
    if(connect(fd,(struct sockaddr*)&a,sizeof a)==0){
        const char request[]="GET /api/info HTTP/1.1\r\nHost: 127.0.0.1:48739\r\nConnection: close\r\n\r\n";
        char reply[2048];size_t size=0;
        if(send(fd,request,sizeof request-1,MSG_NOSIGNAL)==(ssize_t)(sizeof request-1)){
            while(size<sizeof reply-1){
                ssize_t n=recv(fd,reply+size,sizeof reply-1-size,0);if(n<=0)break;size+=(size_t)n;
                reply[size]=0;if(strstr(reply,"\r\n\r\n") && strstr(reply,expected)){ok=!strncmp(reply,"HTTP/1.1 200 ",13);break;}
            }
        }
    }
    close(fd);return ok;
}
void gs_web(void){
    char *identity=scalar("SELECT json_object('garage',value,'local',json('true'),'schema',1) FROM meta WHERE key='garage'");
    if(!identity){output(message,sizeof message,"Garage identity unavailable");return;}
    bool ready=server_ready(identity);
    if(!ready){
        pid_t pid=fork();
        if(pid==0){if(setsid()<0)_exit(1);pid=fork();if(pid<0)_exit(1);if(pid>0)_exit(0);
            int nil=open("/dev/null",O_RDWR);if(nil>=0){dup2(nil,0);dup2(nil,1);dup2(nil,2);if(nil>2)close(nil);}
            char app[4096];snprintf(app,sizeof app,"%s/.local/bin/schedule-host",getenv("HOME")?getenv("HOME"):".");
            execl(app,app,"--database",dbfile,(char*)NULL);_exit(127);}
        if(pid>0)waitpid(pid,NULL,0);
        for(int i=0;i<25&&!ready;i++){SDL_Delay(20);ready=server_ready(identity);}
    }
    if(!ready||!SDL_OpenURL("http://127.0.0.1:48739/"))output(message,sizeof message,"Could not open this garage on the local port");
    sqlite3_free(identity);
}
bool gs_key(SDL_Keycode k){
    if(form){
        if(k==SDLK_ESCAPE)leave_form();
        else if(k==SDLK_TAB){field++;if(!forms[form][field])field=0;}
        else if(k==SDLK_RETURN||k==SDLK_KP_ENTER)save_form();
        else if(k==SDLK_BACKSPACE){size_t n=strlen(edit[field]);if(n){n--;while(n && ((unsigned char)edit[field][n]&0xc0)==0x80)n--;edit[field][n]=0;}}
        dirty=1;return true;
    }
    if(k>=SDLK_1&&k<=SDLK_6){section=(int)(k-SDLK_1);offset=0;}
    else if(k==SDLK_LEFT||k==SDLK_RIGHT){vehicle_slot+=k==SDLK_LEFT?-1:1;offset=0;}
    else if(k==SDLK_UP){if(offset)offset--;}else if(k==SDLK_DOWN){offset++;}
    else if(k==SDLK_N)start_form(1);else if(k==SDLK_A)start_form(2);else if(k==SDLK_RETURN||k==SDLK_KP_ENTER)gs_web();else return false;
    dirty=1;return true;
}
void gs_click(float x,float y){
    if(form){
        if(y>=form_top && y<form_actions && form_step>0)field=((int)y-form_top)/form_step;
        else if(y>=form_actions && y<form_actions+lh){if(x<15*cw)save_form();else if(x<31*cw)leave_form();}
        dirty=1;return;
    }
    if(y>=tab_top && y<tab_top+lh*2){int i=((int)x-cw)/(10*cw);if(i>=0&&i<6){section=i;offset=0;}}
    else if(y>=tab_top-2*lh && y<tab_top){int c=(int)x/cw;if(c<19)vehicle_slot++;else if(c<37)start_form(1);else if(c<55)start_form(2);else gs_web();}
    dirty=1;
}
