#include "protocol.hpp"
#include <arpa/inet.h>
#include <cstdlib>
#include <iostream>
#include <sys/socket.h>
#include <unistd.h>
using namespace wire;
int main(int argc,char**argv){
 const char*h=argc>1?argv[1]:"127.0.0.1"; int port=argc>2?std::atoi(argv[2]):9090;
 int s=socket(AF_INET,SOCK_STREAM,0); sockaddr_in a{}; a.sin_family=AF_INET; a.sin_port=htons(port);
 if(inet_pton(AF_INET,h,&a.sin_addr)!=1||connect(s,(sockaddr*)&a,sizeof a)){perror("connect");return 2;}
 auto out=frame(PING,"hello"); if(send(s,out.data(),out.size(),0)!=(ssize_t)out.size()) return 3;
 char hbuf[8]; size_t got=0; while(got<sizeof hbuf){auto n=recv(s,hbuf+got,sizeof hbuf-got,0); if(n<=0)return 4; got+=n;}
 std::uint32_t type,len; std::memcpy(&type,hbuf,4); std::memcpy(&len,hbuf+4,4); len=ntohl(len); if(len>1000)return 5;
 std::string value(len,'\0'); got=0; while(got<len){auto n=recv(s,value.data()+got,len-got,0); if(n<=0)return 6; got+=n;}
 std::cout<<"type="<<ntohl(type)<<" value="<<value<<"\n"; return ntohl(type)==SUCCESS&&value=="pong"?0:7;
}
