#include "protocol.hpp"
#include "db.hpp"
#include <sys/epoll.h>
#include <sys/socket.h>
#include <netinet/in.h>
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
using namespace wire;
class Pool{std::mutex m;std::condition_variable cv;std::queue<std::function<void()>> q;bool stop=false;std::vector<std::thread> workers;public:explicit Pool(size_t n){while(n--)workers.emplace_back([this]{for(;;){std::function<void()>f;{std::unique_lock l(m);cv.wait(l,[&]{return stop||!q.empty();});if(stop&&q.empty())return;f=std::move(q.front());q.pop();}f();}});}~Pool(){{std::lock_guard l(m);stop=true;}cv.notify_all();for(auto&t:workers)t.join();}void push(std::function<void()>f){{std::lock_guard l(m);q.push(std::move(f));}cv.notify_one();}};
static void reply(int fd,Type t,const std::string&v){try{send_all(fd,frame(t,v));}catch(...){}close(fd);}
int main(int argc,char**argv){int port=argc>1?std::atoi(argv[1]):9090;int listen_fd=socket(AF_INET,SOCK_STREAM|SOCK_CLOEXEC,0);int one=1;setsockopt(listen_fd,SOL_SOCKET,SO_REUSEADDR,&one,sizeof one);sockaddr_in addr{AF_INET,htons(port),htonl(INADDR_ANY)};if(bind(listen_fd,(sockaddr*)&addr,sizeof addr)||listen(listen_fd,64)){perror("bind/listen");return 1;}int ep=epoll_create1(EPOLL_CLOEXEC);epoll_event in{EPOLLIN,{.fd=listen_fd}};epoll_ctl(ep,EPOLL_CTL_ADD,listen_fd,&in);Pool pool(2);std::cout<<"face_server listening on "<<port<<"\n";for(;;){epoll_event events[32];int n=epoll_wait(ep,events,32,-1);for(int i=0;i<n;i++){if(events[i].data.fd==listen_fd){int c=accept4(listen_fd,nullptr,nullptr,SOCK_CLOEXEC);if(c>=0){epoll_event ce{EPOLLIN,{.fd=c}};epoll_ctl(ep,EPOLL_CTL_ADD,c,&ce);}}else{int c=events[i].data.fd;char h[8];size_t got=0;while(got<sizeof h){auto z=recv(c,h+got,sizeof h-got,0);if(z<=0)break;got+=z;}if(got<sizeof h){close(c);continue;}std::uint32_t nlen;memcpy(&nlen,h+4,4);nlen=ntohl(nlen);if(nlen>1000){reply(c,FAIL,"bad TLV length");continue;}std::string v(nlen,'\0');got=0;while(got<nlen){auto z=recv(c,v.data()+got,nlen-got,0);if(z<=0)break;got+=z;}Type type=static_cast<Type>(ntohl(*reinterpret_cast<std::uint32_t*>(h)));if(type==IMAGE_REGISTER||type==IMAGE_UPLOAD)pool.push([c,v]{reply(c,SUCCESS,"long command accepted: "+std::to_string(v.size()));});else if(type==PING)reply(c,SUCCESS,"pong");else reply(c,SUCCESS,"short command accepted: "+v);}}}}
