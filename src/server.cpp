#include "protocol.hpp"
#include "db.hpp"
#include <sys/epoll.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <mutex>
#include <condition_variable>
#include <queue>
#include <thread>
#include <vector>
#include <unordered_map>
#include <string>
using namespace wire;
class Pool {
    std::mutex m; std::condition_variable cv; std::queue<std::function<void()>> q; bool stop=false; std::vector<std::thread> workers;
public:
    explicit Pool(size_t n){ while(n--) workers.emplace_back([this]{ for(;;){ std::function<void()> f; { std::unique_lock<std::mutex> l(m); cv.wait(l,[this]{return stop||!q.empty();}); if(stop&&q.empty()) return; f=std::move(q.front()); q.pop(); } f(); } }); }
    ~Pool(){ {std::lock_guard<std::mutex> l(m); stop=true;} cv.notify_all(); for(auto& t:workers) t.join(); }
    void push(std::function<void()> f){ {std::lock_guard<std::mutex> l(m); if(stop) throw std::runtime_error("pool stopped"); q.push(std::move(f));} cv.notify_one(); }
};
static bool set_nonblock(int fd){int flags=fcntl(fd,F_GETFL,0);return flags>=0&&fcntl(fd,F_SETFL,flags|O_NONBLOCK)==0;}
static void close_epoll(int ep,int fd){epoll_ctl(ep,EPOLL_CTL_DEL,fd,nullptr);close(fd);}
static void reply_and_close(int ep,int fd,Type type,const std::string& value){try{send_all(fd,frame(type,value));}catch(...){}close_epoll(ep,fd);}
static void reply_worker_fd(int fd,Type type,const std::string& value){try{send_all(fd,frame(type,value));}catch(...){}close(fd);}
int main(int argc,char**argv){
    int port=argc>1?std::atoi(argv[1]):9090; int listen_fd=socket(AF_INET,SOCK_STREAM|SOCK_CLOEXEC,0); if(listen_fd<0){perror("socket");return 1;}
    int one=1; setsockopt(listen_fd,SOL_SOCKET,SO_REUSEADDR,&one,sizeof one); sockaddr_in addr{}; addr.sin_family=AF_INET; addr.sin_port=htons(port); addr.sin_addr.s_addr=htonl(INADDR_ANY);
    if(bind(listen_fd,(sockaddr*)&addr,sizeof addr)||listen(listen_fd,64)){perror("bind/listen");return 1;} set_nonblock(listen_fd);
    int ep=epoll_create1(EPOLL_CLOEXEC); epoll_event in{}; in.events=EPOLLIN; in.data.fd=listen_fd; epoll_ctl(ep,EPOLL_CTL_ADD,listen_fd,&in); Pool pool(2); std::unordered_map<int,std::string> buffers;
    std::cout<<"face_server listening on "<<port<<"\n";
    for(;;){ epoll_event events[32]; int n=epoll_wait(ep,events,32,-1); if(n<0){if(errno==EINTR)continue;perror("epoll_wait");break;}
        for(int i=0;i<n;i++){ int fd=events[i].data.fd;
            if(fd==listen_fd){ for(;;){int c=accept4(listen_fd,nullptr,nullptr,SOCK_CLOEXEC|SOCK_NONBLOCK);if(c<0){if(errno==EAGAIN||errno==EWOULDBLOCK)break;continue;}epoll_event ce{};ce.events=EPOLLIN|EPOLLRDHUP;ce.data.fd=c;epoll_ctl(ep,EPOLL_CTL_ADD,c,&ce);buffers.emplace(c,std::string{});} continue; }
            if(events[i].events&(EPOLLERR|EPOLLHUP|EPOLLRDHUP)){buffers.erase(fd);close_epoll(ep,fd);continue;}
            char chunk[16384]; for(;;){ssize_t got=recv(fd,chunk,sizeof chunk,0);if(got>0){auto& b=buffers[fd];b.append(chunk,static_cast<size_t>(got));}
                else if(got==0){buffers.erase(fd);close_epoll(ep,fd);break;}
                else if(errno==EINTR)continue; else if(errno==EAGAIN||errno==EWOULDBLOCK)break; else{buffers.erase(fd);close_epoll(ep,fd);break;}
            }
            if(!buffers.count(fd))continue;
            Train t{}; try { if(!parse(buffers[fd],t)) continue; } catch(...){buffers.erase(fd);reply_and_close(ep,fd,FAIL,"bad TLV");continue;}
            std::string value(t.value,t.value+t.length); Type type=static_cast<Type>(t.type);
            if(type==IMAGE_REGISTER||type==IMAGE_UPLOAD){std::string payload=std::move(value);int worker_fd=dup(fd);buffers.erase(fd);close_epoll(ep,fd);if(worker_fd<0)continue;try{pool.push([worker_fd,payload=std::move(payload)]{reply_worker_fd(worker_fd,SUCCESS,"long command accepted: "+std::to_string(payload.size()));});}catch(...){close(worker_fd);} }
            else if(type==PING) reply_and_close(ep,fd,SUCCESS,"pong");
            else reply_and_close(ep,fd,SUCCESS,"short command accepted: "+value);
        }
    }
    close(listen_fd); close(ep); return 0;
}
