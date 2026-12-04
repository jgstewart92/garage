#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <sys/stat.h>
#include <errno.h>
#include <unistd.h>
int schedule_serve(const char *file,const char *assets,int port,bool show,bool init_only);
int main(int argc,char **argv){
    char folder[4096],database[8192],assets[8192];const char *data=getenv("XDG_DATA_HOME"),*home=getenv("HOME");
    if(!home)home=".";
    if(data && *data)snprintf(folder,sizeof folder,"%s/schedule",data);else snprintf(folder,sizeof folder,"%s/.local/share/schedule",home);
    snprintf(database,sizeof database,"%s/garage.sqlite3",folder);
    snprintf(assets,sizeof assets,"%s/.local/share/schedule-app/web",home);
    const char *file=database,*web=assets;int port=48739;bool init=false;
    for(int i=1;i<argc;i++){
        if(!strcmp(argv[i],"--database")&&i+1<argc)file=argv[++i];
        else if(!strcmp(argv[i],"--assets")&&i+1<argc)web=argv[++i];
        else if(!strcmp(argv[i],"--port")&&i+1<argc){char *e=NULL;long n=strtol(argv[++i],&e,10);if(*e||n<0||n>=65535)return 2;port=(int)n;}
        else if(!strcmp(argv[i],"--init"))init=true;
        else {fprintf(stderr,"Usage: schedule-host [--database FILE] [--assets DIR] [--port PORT] [--init]\n");return 2;}
    }
    if(file==database && mkdir(folder,0700) && errno!=EEXIST){perror(folder);return 1;}
    return schedule_serve(file,web,port,false,init);
}
