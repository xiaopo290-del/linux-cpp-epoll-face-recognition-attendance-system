// Force kernel backpressure on local sockets, independent of how small a real reply is.
#include "protocol.hpp"
#include <thread>
#include <iostream>
#include <fcntl.h>
using namespace wire;
int main() try {
    int pair[2];
    if(socketpair(AF_UNIX,SOCK_STREAM|SOCK_NONBLOCK,0,pair)) return 2;
    Fd sender(pair[0]),reader(pair[1]);
    int small=4096;
    if(setsockopt(sender.value,SOL_SOCKET,SO_SNDBUF,&small,sizeof small)) return 3;
    std::string bytes(262144,'a');
    bool timed_out=false;
    try {send_all(sender.value,bytes,80);}
    catch(const std::runtime_error& e){timed_out=std::string(e.what())=="send timeout";}
    if(!timed_out) return 4;
    char buf[8192];
    while(recv(reader.value,buf,sizeof buf,0)>0){}
    if(fcntl(reader.value,F_SETFL,0)) return 5;
    timeout(reader.value,5);
    std::string received;
    std::thread drain([&]{
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
        while(received.size()<bytes.size()){
            auto n=recv(reader.value,buf,sizeof buf,0);
            if(n<=0) return;
            received.append(buf,n);
        }
    });
    try {send_all(sender.value,bytes);} catch(...){drain.join();throw;}
    drain.join();
    if(received!=bytes) return 6;
    std::cout<<"poll timeout + delayed drain: 262144 bytes OK"<<std::endl;
    return 0;
} catch(const std::exception& e){std::cerr<<e.what()<<std::endl;return 1;}
