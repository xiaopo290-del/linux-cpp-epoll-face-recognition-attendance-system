#pragma once
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
#include <poll.h>
#include <chrono>
#include <charconv>
#include <cerrno>
#include <cstring>
#include <cstdint>
#include <cstdlib>
#include <stdexcept>
#include <string>
namespace wire {
struct Fd {
    int value;
    explicit Fd(int fd):value(fd){}
    Fd(const Fd&)=delete;
    Fd& operator=(const Fd&)=delete;
    ~Fd(){ if(value>=0) close(value); }
};
inline std::string host_address() {
    const char* host=std::getenv("FACE_HOST");
    return host && *host ? host : "127.0.0.1";
}
inline int port_number(const std::string& s) {
    int p=0;
    auto result=std::from_chars(s.data(),s.data()+s.size(),p);
    if(result.ec!=std::errc{} || result.ptr!=s.data()+s.size() || p<1 || p>65535)
        throw std::runtime_error("invalid port");
    return p;
}
enum Type {
    SUCCESS, FAIL, REGISTER_USERNAME, REGISTER_PASSWORD, LOGIN_USERNAME, LOGIN_PASSWORD,
    IMAGE_REGISTER_TOKEN, IMAGE_REGISTER, IMAGE_UPLOAD_TOKEN, IMAGE_UPLOAD, NORMAL_QUERY,
    ROOT_QUERY, ROOT_EDIT, PING
};
struct Train { int32_t type; int32_t length; char value[1000]; };
static_assert(sizeof(int32_t)==4);
constexpr size_t limit=4*1024*1024;
inline std::string frame(int type, const std::string& payload) {
    if (payload.size()>1000) throw std::runtime_error("frame payload exceeds 1000 bytes");
    const uint32_t header[]={htonl(static_cast<uint32_t>(type)),
                             htonl(static_cast<uint32_t>(payload.size()))};
    return std::string(reinterpret_cast<const char*>(header),sizeof header)+payload;
}
inline bool parse(std::string& in,Train& t) {
    uint32_t head[2];
    if (in.size()<sizeof head) return false;
    memcpy(head,in.data(),sizeof head);
    const uint32_t length=ntohl(head[1]);
    if (length>sizeof t.value) throw std::runtime_error("invalid TLV length");
    t.type=static_cast<int32_t>(ntohl(head[0]));
    t.length=static_cast<int32_t>(length);
    if (in.size()<sizeof head+length) return false;
    memcpy(t.value,in.data()+sizeof head,length);
    in.erase(0,sizeof head+length);
    return true;
}
inline void send_all(int fd,const std::string& s,int wait_ms=5000) {
    using namespace std::chrono;
    auto end=steady_clock::now()+milliseconds(wait_ms);
    for(size_t n=0;n<s.size();) {
        auto remaining=duration_cast<milliseconds>(end-steady_clock::now()).count();
        if(remaining<=0) throw std::runtime_error("send timeout");
        auto r=send(fd,s.data()+n,s.size()-n,MSG_NOSIGNAL|MSG_DONTWAIT);
        if(r<0 && (errno==EAGAIN || errno==EWOULDBLOCK)){
            pollfd p{fd,POLLOUT,0};
            int ready=poll(&p,1,static_cast<int>(remaining));
            if(ready<0 && errno==EINTR) continue;
            if(!ready) throw std::runtime_error("send timeout");
            if(ready<0 || !(p.revents&POLLOUT)) throw std::runtime_error("send failed");
            continue;
        }
        if(r<0 && errno==EINTR) continue;
        if(r<=0) throw std::runtime_error("send failed");
        n+=r;
    }
}
inline Train receive(int fd,std::string& in) {
    Train t{};
    while(!parse(in,t)) {
        char buf[16384];
        auto n=recv(fd,buf,sizeof buf,0);
        if(n<0 && errno==EINTR) continue;
        if(n<=0) throw std::runtime_error("connection closed or timed out");
        in.append(buf,n);
    }
    return t;
}
inline void timeout(int fd,int seconds) {
    timeval tv{seconds,0};
    setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof tv);
    setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&tv,sizeof tv);
}
}
