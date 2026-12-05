// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the actual loopback handler with a sparse source larger than 4 GiB.
#include <cassert>
#include <cstdlib>
#include <string>
#include "../native/src/package_install.cpp"

static int fixture=-1;
static std::string install_uri;
extern "C" int usbntfs_path(const char *) { return 1; }
extern "C" int usbntfs_stat(const char *,struct stat *st) { return fstat(fixture,st); }
extern "C" int usbntfs_fstat(int fd,struct stat *st) { return fstat(fd,st); }
extern "C" int usbntfs_open(const char *,int) { return dup(fixture); }
extern "C" int usbntfs_close(int fd) { return close(fd); }
extern "C" ssize_t usbntfs_pread(int fd,void *buf,size_t size,off_t off) { return pread(fd,buf,size,off); }
extern "C" int sceAppInstUtilInitialize() { return 0; }
extern "C" int sceAppInstUtilInstallByPackage(const Metadata *meta,PackageInfo *,Playgo *) {
    install_uri=meta->uri;
    return 0;
}

static std::string request(const std::string &verb,const std::string &range) {
    int fd=socket(AF_INET,SOCK_STREAM,0);
    assert(fd>=0);
    sockaddr_in addr{};
    addr.sin_family=AF_INET;
    addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    addr.sin_port=htons(port);
    assert(connect(fd,reinterpret_cast<sockaddr*>(&addr),sizeof(addr))==0);
    auto msg=verb+" /package/0.pkg HTTP/1.1\r\n"+range+"\r\n";
    assert(send_all(fd,msg.data(),msg.size()));
    std::string response;
    char buf[2048];
    ssize_t count;
    while ((count=recv(fd,buf,sizeof(buf),0))>0) response.append(buf,count);
    close(fd);
    return response;
}

int main() {
    char path[]="/tmp/dm-stream-XXXXXX";
    fixture=mkstemp(path);
    assert(fixture>=0);
    unlink(path);
    const off_t offset=static_cast<off_t>(1)<<32;
    assert(pwrite(fixture,"TEST",4,offset)==4);
    assert(submit_ntfs_package("/mnt/ntfs0p1/test.pkg","test")==0);
    assert(install_uri=="http://127.0.0.1:"+std::to_string(port)+"/package/0.pkg");
    auto head=request("HEAD","");
    assert(head.starts_with("HTTP/1.1 200") && head.find("Content-Length: 4294967300")!=std::string::npos && head.ends_with("\r\n\r\n"));
    auto part=request("GET","Range: bytes=4294967296-\r\n");
    assert(part.starts_with("HTTP/1.1 206") && part.ends_with("\r\n\r\nTEST"));
    assert(request("GET","Range: bytes=-2\r\n").ends_with("\r\n\r\nST"));
    assert(request("GET","Range: bytes=4294967300-\r\n").starts_with("HTTP/1.1 416"));
    assert(ftruncate(fixture,0)==0);
    assert(request("GET","").starts_with("HTTP/1.1 409"));
    puts("PASS installer submission, HEAD, 64-bit range, suffix, invalid range and changed source");
}
