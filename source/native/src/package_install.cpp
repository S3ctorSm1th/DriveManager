// SPDX-License-Identifier: GPL-3.0-or-later
// AppInstUtil ABI from ps5-web-file-manager v1.15, src/pkg_installer.c (GPL-3.0-or-later).
// Streams a .pkg from any readable drive (system-mounted exFAT/FAT32 or the app's NTFS
// reader) to the system installer over a loopback HTTP server.
#ifdef DM_PACKAGE_INSTALL
#include "fileio.hpp"
#include "storage.hpp"
#include "syslib.hpp"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <fcntl.h>
#include <pthread.h>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>

namespace {
struct Metadata {
    const char *uri, *extra, *scenario, *id, *title, *icon;
    uint32_t slot, playgo;
};
struct PackageInfo { char id[48]; int type, platform; };
struct Playgo { alignas(8) char data[0x2700]; };
static_assert(sizeof(Metadata)==0x38 && sizeof(PackageInfo)==56);
#ifdef __PROSPERO__
// The system installer library is looked up when first needed rather than linked: if the
// console refuses to load it for this title, installs fail with an error but the app starts.
using InstallerInit=int (*)();
using InstallerInstall=int (*)(const Metadata *, PackageInfo *, Playgo *);
using InstallerUninstall=int (*)(const char *);
struct Installer { InstallerInit init; InstallerInstall install; InstallerUninstall uninstall; };
const Installer &installer() {
    static const Installer functions=[] {
        const char *module="/system/common/lib/libSceAppInstUtil.sprx";
        Installer result{};
        result.init=reinterpret_cast<InstallerInit>(drive::system_symbol(module,"sceAppInstUtilInitialize"));
        result.install=reinterpret_cast<InstallerInstall>(drive::system_symbol(module,"sceAppInstUtilInstallByPackage"));
        result.uninstall=reinterpret_cast<InstallerUninstall>(drive::system_symbol(module,"sceAppInstUtilAppUnInstall"));
        return result;
    }();
    return functions;
}
int sceAppInstUtilInitialize() { return installer().init ? installer().init() : ENOSYS; }
int sceAppInstUtilInstallByPackage(const Metadata *meta, PackageInfo *info, Playgo *playgo) {
    return installer().install ? installer().install(meta,info,playgo) : ENOSYS;
}
int sceAppInstUtilAppUnInstall(const char *title_id) {
    return installer().uninstall ? installer().uninstall(title_id) : ENOSYS;
}
#else
extern "C" int sceAppInstUtilInitialize();
extern "C" int sceAppInstUtilInstallByPackage(const Metadata *, PackageInfo *, Playgo *);
extern "C" int sceAppInstUtilAppUnInstall(const char *title_id);
#endif

struct Source { char path[drive::path_size]; struct stat original; };
Source sources[20]{};
unsigned count;
pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
int listener=-1;
unsigned port;
bool initialized;

bool send_all(int socket, const char *bytes, size_t length) {
    while (length) {
        auto n=send(socket,bytes,length,MSG_NOSIGNAL);
        if (n<0 && errno==EINTR) continue;
        if (n<=0) return false;
        bytes+=n;
        length-=static_cast<size_t>(n);
    }
    return true;
}

void respond(int socket, const char *status) {
    char reply[160];
    int length=snprintf(reply,sizeof(reply),"HTTP/1.1 %s\r\nConnection: close\r\nContent-Length: 0\r\n\r\n",status);
    send_all(socket,reply,length);
}

bool number(const char *&p, uint64_t &value) {
    if (*p<'0' || *p>'9') return false;
    value=0;
    while (*p>='0' && *p<='9') {
        unsigned digit=static_cast<unsigned>(*p++-'0');
        if (value>(UINT64_MAX-digit)/10) return false;
        value=value*10+digit;
    }
    return true;
}

void serve(int client) {
    timeval timeout{10,0};
    setsockopt(client,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof(timeout));
    setsockopt(client,SOL_SOCKET,SO_SNDTIMEO,&timeout,sizeof(timeout));
    char header[8192]{};
    size_t used=0;
    while (!strstr(header,"\r\n\r\n")) {
        auto n=recv(client,header+used,sizeof(header)-used-1,0);
        if (n<=0) return;
        used+=static_cast<size_t>(n);
        header[used]=0;
    }
    char method[8],path[80];
    if (sscanf(header,"%7s %79s",method,path)!=2 || (strcmp(method,"HEAD") && strcmp(method,"GET"))) {
        respond(client,"405 Method Not Allowed"); return;
    }
    const char *p=path;
    if (strncmp(p,"/package/",9)) { respond(client,"404 Not Found"); return; }
    p+=9;
    uint64_t index;
    if (!number(p,index) || strcmp(p,".pkg")) { respond(client,"404 Not Found"); return; }
    Source source{};
    pthread_mutex_lock(&lock);
    if (index<count) source=sources[index];
    pthread_mutex_unlock(&lock);
    if (!source.path[0]) { respond(client,"404 Not Found"); return; }
    drive::Reader file;
    if (!file.open(source.path)) { respond(client,"503 Service Unavailable"); return; }
    struct stat st{};
    if (!file.stat(st) || st.st_size<=0 || st.st_size!=source.original.st_size ||
        st.st_dev!=source.original.st_dev || st.st_ino!=source.original.st_ino ||
        st.st_mtim.tv_sec!=source.original.st_mtim.tv_sec || st.st_mtim.tv_nsec!=source.original.st_mtim.tv_nsec) {
        respond(client,"409 Conflict"); return;
    }
    uint64_t size=static_cast<uint64_t>(st.st_size),first=0,last=size-1;
    bool partial=false;
    char *line=strstr(header,"\r\n")+2;
    while (*line && *line!='\r') {
        char *end=strstr(line,"\r\n");
        if (!end) return;
        *end=0;
        if (!strncasecmp(line,"Range:",6)) {
            p=line+6;
            while (*p==' ') ++p;
            if (partial || strncmp(p,"bytes=",6)) { respond(client,"416 Range Not Satisfiable"); return; }
            p+=6;
            if (*p=='-') {
                ++p;
                uint64_t suffix;
                if (!number(p,suffix) || !suffix || *p) { respond(client,"416 Range Not Satisfiable"); return; }
                first=suffix>=size ? 0 : size-suffix;
            } else {
                if (!number(p,first) || *p++!='-' || (*p && !number(p,last)) || *p || first>=size || last<first) {
                    respond(client,"416 Range Not Satisfiable"); return;
                }
                if (last>=size) last=size-1;
            }
            partial=true;
        }
        line=end+2;
    }
    char range[120]{},reply[360];
    if (partial) snprintf(range,sizeof(range),"Content-Range: bytes %llu-%llu/%llu\r\n",
                          (unsigned long long)first,(unsigned long long)last,(unsigned long long)size);
    int n=snprintf(reply,sizeof(reply),"HTTP/1.1 %s\r\nContent-Type: application/octet-stream\r\nAccept-Ranges: bytes\r\n%sContent-Length: %llu\r\nConnection: close\r\n\r\n",
                   partial?"206 Partial Content":"200 OK",range,(unsigned long long)(last-first+1));
    if (!send_all(client,reply,n) || !strcmp(method,"HEAD")) return;
    char buffer[32768];
    while (first<=last) {
        auto length=last-first+1;
        auto got=file.read_at(buffer,length<sizeof(buffer)?size_t(length):sizeof(buffer),first);
        if (got<=0 || !send_all(client,buffer,static_cast<size_t>(got))) break;
        first+=static_cast<size_t>(got);
    }
}

void *stream_loop(void *) {
    for (;;) {
        int client=accept(listener,nullptr,nullptr);
        if (client<0) { if(errno==EINTR) continue; return nullptr; }
        serve(client);
        close(client);
    }
}

int start_server() {
    if (listener>=0) return 0;
    int fd=socket(AF_INET,SOCK_STREAM,0);
    if (fd<0) return errno;
    sockaddr_in addr{};
    addr.sin_family=AF_INET;
#ifdef __FreeBSD__
    addr.sin_len=sizeof(addr);
#endif
    addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    socklen_t len=sizeof(addr);
    if (bind(fd,reinterpret_cast<sockaddr*>(&addr),sizeof(addr)) ||
        getsockname(fd,reinterpret_cast<sockaddr*>(&addr),&len) || listen(fd,8)) {
        int e=errno; close(fd); return e;
    }
    listener=fd;
    port=ntohs(addr.sin_port);
    pthread_t worker;
    int error=pthread_create(&worker,nullptr,stream_loop,nullptr);
    if (error) { listener=-1; close(fd); return error; }
    pthread_detach(worker);
    return 0;
}
} // namespace

// Called serially by the storage worker. A successful return means submission.
int submit_package(const char *path,const char *title) {
    if (!initialized) {
        int result=sceAppInstUtilInitialize();
        if (result) return result;
        initialized=true;
    }
    int error=start_server();
    if (error) return error;
    Source source{};
    if (drive::path_stat(path,source.original)) return errno ? errno : ENOENT;
    if (!S_ISREG(source.original.st_mode) || source.original.st_size<=0) return EINVAL;
    if (strlen(path)>=sizeof(source.path)) return ENAMETOOLONG;
    strcpy(source.path,path);
    pthread_mutex_lock(&lock);
    unsigned index=count;
    if (index<20) sources[count++]=source;
    pthread_mutex_unlock(&lock);
    if (index>=20) return ENOSPC;
    char url[96];
    snprintf(url,sizeof(url),"http://127.0.0.1:%u/package/%u.pkg",port,index);
    Metadata meta{url,"","","",title,"",0,0};
    PackageInfo info{};
    Playgo playgo{};
    int result=sceAppInstUtilInstallByPackage(&meta,&info,&playgo);
    if (result) {
        pthread_mutex_lock(&lock);
        sources[--count]={};
        pthread_mutex_unlock(&lock);
    }
    return result;
}

// Removes an installed app through the system installer. Save data is left alone.
int uninstall_app(const char *title_id) {
    if (!initialized) {
        int result=sceAppInstUtilInitialize();
        if (result) return result;
        initialized=true;
    }
    return sceAppInstUtilAppUnInstall(title_id);
}
#endif
