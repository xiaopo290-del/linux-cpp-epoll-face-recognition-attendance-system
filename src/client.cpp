#include "protocol.hpp"
#include <arpa/inet.h>
#include <cstdlib>
#include <iostream>
#include <sys/socket.h>
#include <unistd.h>
using namespace wire;int main(int argc,char**argv){const char*h=argc>1?argv[1]:"127.0.0.1";int port=argc>2?std::atoi(argv[2]):9090;int s=socket(AF_INET,SOCK_STREAM,0);sockaddr_in a{AF_INET,htons(port)};if(inet_pton(AF_INET,h,&a.sin_addr)!=1||connect(s,(sockaddr*)&a,sizeof a)){perror("connect");return 2;}auto out=frame(PING,"hello");send(s,out.data(),out.size(),0);char b[1008];size_t got=0;while(got<sizeof b){auto n=recv(s,b+got,sizeof b-got,0);if(n<=0)return 3;got+=n;}std::uint32_t type;std::memcpy(&type,b,4);std::uint32_t len;std::memcpy(&len,b+4,4);std::cout<<"type="<<ntohl(type)<<" value="<<std::string(b+8,b+8+ntohl(len))<<"\n";return ntohl(type)==SUCCESS?0:4;}
