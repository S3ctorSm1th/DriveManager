// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the actual loopback handler with a sparse source larger than 4 GiB.
// Build: c++ -std=c++20 -DDM_PACKAGE_INSTALL=1 -I native/src tests/install_stream_test.cpp native/src/fileio.cpp
#include <cassert>
#include <cstdlib>
#include <string>
#include "../native/src/package_install.cpp"

static int fixture=-1;
static std::string install_uri;
extern "C" int sceAppInstUtilInitialize() { return 0; }
extern "C" int sceAppInstUtilAppUnInstall(const char *) { return 0; }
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
    const off_t offset=static_cast<off_t>(1)<<32;
    assert(pwrite(fixture,"TEST",4,offset)==4);
    assert(submit_package(path,"test")==0);
    assert(install_uri=="http://127.0.0.1:"+std::to_string(port)+"/package/0.pkg");
    auto head=request("HEAD","");
    assert(head.starts_with("HTTP/1.1 200") && head.find("Content-Length: 4294967300")!=std::string::npos && head.ends_with("\r\n\r\n"));
    auto part=request("GET","Range: bytes=4294967296-\r\n");
    assert(part.starts_with("HTTP/1.1 206") && part.ends_with("\r\n\r\nTEST"));
    assert(request("GET","Range: bytes=-2\r\n").ends_with("\r\n\r\nST"));
    assert(request("GET","Range: bytes=4294967300-\r\n").starts_with("HTTP/1.1 416"));
    assert(ftruncate(fixture,0)==0);
    assert(request("GET","").starts_with("HTTP/1.1 409"));
    unlink(path);
    assert(submit_package(path,"gone")!=0);
    puts("PASS installer submission, HEAD, 64-bit range, suffix, invalid range and changed source");
}
