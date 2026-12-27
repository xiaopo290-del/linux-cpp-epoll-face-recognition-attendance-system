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
inline int port_number(const std::string& s) {
    int p=0;
    auto result=std::from_chars(s.data(),s.data()+s.size(),p);
    if(result.ec!=std::errc{} || result.ptr!=s.data()+s.size() || p<1 || p>65535)
        throw std::runtime_error("端口错误");
    return p;
}
enum Type {
    SUCCESS, FAIL, REGISTER_USERNAME, REGISTER_PASSWORD, LOGIN_USERNAME, LOGIN_PASSWORD,
    IMAGE_REGISTER_TOKEN, IMAGE_REGISTER, IMAGE_UPLOAD_TOKEN, IMAGE_UPLOAD, NORMAL_QUERY,
    ROOT_QUERY, ROOT_EDIT, PING
};
struct Train { int type; int length; char value[1000]; };
static_assert(sizeof(int)==4);
constexpr size_t limit=4*1024*1024;
inline std::string frame(int type, const std::string& payload) {
    if (payload.size()>1000) throw std::runtime_error("单帧超长");
    uint32_t header[]={htonl(type),htonl(payload.size())};
    return std::string(reinterpret_cast<char*>(header),8)+payload;
}
// 可能只有半个包，也可能一次收到多个包。只消费一个完整包。
inline bool parse(std::string& in,Train& t) {
    if (in.size()<8) return false;
    uint32_t head[2];
    memcpy(head,in.data(),8);
    if (ntohl(head[1])>1000) throw std::runtime_error("非法 TLV 长度");
    t.type=ntohl(head[0]); t.length=ntohl(head[1]);
    if (in.size()<8u+t.length) return false;
    memcpy(t.value,in.data()+8,t.length);
    in.erase(0,8+t.length);
    return true;
}
inline void send_all(int fd,const std::string& s,int wait_ms=5000) {
    using namespace std::chrono;
    auto end=steady_clock::now()+milliseconds(wait_ms);
    for(size_t n=0;n<s.size();) {
        auto remaining=duration_cast<milliseconds>(end-steady_clock::now()).count();
        if(remaining<=0) throw std::runtime_error("发送超时");
        auto r=send(fd,s.data()+n,s.size()-n,MSG_NOSIGNAL|MSG_DONTWAIT);
        if(r<0 && (errno==EAGAIN || errno==EWOULDBLOCK)){
            pollfd p{fd,POLLOUT,0};
            int ready=poll(&p,1,static_cast<int>(remaining));
            if(ready<0 && errno==EINTR) continue;
            if(!ready) throw std::runtime_error("发送超时");
            if(ready<0 || !(p.revents&POLLOUT)) throw std::runtime_error("发送失败");
            continue;
        }
        if(r<0 && errno==EINTR) continue;
        if(r<=0) throw std::runtime_error("发送失败");
        n+=r;
    }
}
inline Train receive(int fd,std::string& in) {
    Train t{};
    while(!parse(in,t)) {
        char buf[16384];
        auto n=recv(fd,buf,sizeof buf,0);
        if(n<0 && errno==EINTR) continue;
        if(n<=0) throw std::runtime_error("连接中断或超时");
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
