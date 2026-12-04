/* Drive Schedule's SDL event path and inspect the durable garage after a restart. */
#include <SDL3/SDL.h>
#define SDL_RenderPresent(renderer) ((void)(renderer))
#define main schedule_entry
#include "../schedule.c"
#undef main
#include "../store.h"
#include <unistd.h>

static void require(bool ok,const char *label){if(!ok){fprintf(stderr,"FAIL %s\n",label);exit(1);}}
static void press(SDL_Keycode k){SDL_Event e={.key={.type=SDL_EVENT_KEY_DOWN,.key=k}};event(&e);}
static void type(const char *text){SDL_Event e={.text={.type=SDL_EVENT_TEXT_INPUT,.text=text}};event(&e);}
static void next(const char *text){press(SDLK_TAB);type(text);}
static void equal(sqlite3 *db,const char *sql,const char *expected){
    char *value=garage_scalar(db,sql);require(value && !strcmp(value,expected),sql);sqlite3_free(value);
}
int main(int argc,char **argv){
    char temp[]="/tmp/schedule-sdl-XXXXXX";require(mkdtemp(temp)!=NULL,"temporary folder");
    char dbfile[256],tsv[256];snprintf(dbfile,sizeof dbfile,"%s/fixture.db",temp);
    snprintf(tsv,sizeof tsv,"%s/events.tsv",temp);setenv("SCHEDULE_GARAGE_DB",dbfile,1);
    require(view_init("Schedule","schedule-test","0.2.0")==0,"SDL window");
    gs_init();sqlite3 *db=NULL;require(garage_open(dbfile,&db)==SQLITE_OK,"readback database");
    require(sqlite3_exec(db,"INSERT INTO operations(id,type,entity,body) VALUES('a','vehicle','a','{\"name\":\"Fixture A\"}'),('b','vehicle','b','{\"name\":\"Fixture B\"}'),('c','vehicle','c','{\"name\":\"Fixture C\"}')",NULL,NULL,NULL)==SQLITE_OK,"three existing cars");
    press(SDLK_V);render();press(SDLK_A);type("Fourth vehicle");next("2004");next("Synthetic");next("Sedan");press(SDLK_RETURN);render();
    equal(db,"SELECT count(*) FROM vehicles","4");char *v=garage_scalar(db,"SELECT id FROM vehicles WHERE name='Fourth vehicle'");
    char *setup=sqlite3_mprintf("INSERT INTO operations(id,type,entity,body) VALUES"
        "('filter','part','filter',json_object('name','Fixture filter','number','FX-01','vehicles',json_array(%Q))),"
        "('stock','stock','stock','{\"part\":\"filter\",\"qty\":3}'),"
        "('change','task','change',json_object('vehicle',%Q,'name','Oil change','miles',5000,'months',1,'segment','current'))",v,v);
    require(sqlite3_exec(db,setup,NULL,NULL,NULL)==SQLITE_OK,"stock and task setup");sqlite3_free(setup);sqlite3_free(v);
    press(SDLK_N);for(int i=0;i<10;i++)press(SDLK_BACKSPACE);type("2028-01-31");
    next("Oil and filter");next("15000");next("Fixture service");next("oil change");next("FX-01");press(SDLK_RETURN);
    require(!gs_typing(),"saved native form");equal(db,"SELECT count(*) FROM service_history WHERE status='done'","1");equal(db,"SELECT on_hand FROM stock_balance","2.0");
    equal(db,"SELECT due_date||' '||CAST(due_miles AS INT)||' '||CAST(reading_miles AS INT) FROM maintenance_due","2028-02-29 20000 15000");
    FILE *feed=fopen(tsv,"w");require(feed!=NULL,"calendar feed");fputs("2028-02-29\t10:00\tSeparate appointment\tFixture\n",feed);fclose(feed);
    snprintf(path,sizeof path,"%s",tsv);load_events();require(event_count==2 && events[0].minute==-1 && events[1].minute==600,"Days and Month share both event sources");
    gs_close();gs_init();press(SDLK_V);press(SDLK_1);render();
    equal(db,"SELECT count(*) FROM service_history","1");
    if(argc==2){SDL_Surface *surface=SDL_RenderReadPixels(ren,NULL);require(surface && SDL_SavePNG(surface,argv[1]),"native screenshot");SDL_DestroySurface(surface);}
    gs_close();sqlite3_close(db);clear_events();SDL_Quit();unlink(tsv);unlink(dbfile);rmdir(temp);
    puts("PASS native SDL fourth vehicle, oil service, filter used, date and mileage basis, live calendar, restart");
}
