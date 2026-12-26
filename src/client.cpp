#include "protocol.hpp"
#include <opencv2/videoio.hpp>
#include <opencv2/highgui.hpp>
#include <opencv2/imgcodecs.hpp>
#include <iostream>
#include <fstream>
#include <memory>
#include <cstdlib>
using namespace std;
using namespace wire;

string image_data(const string& path) {
    if(path=="camera"){
        cv::VideoCapture cam(0);
        if(!cam.isOpened()) throw runtime_error("未发现摄像头，请使用图片文件");
        cv::Mat img;
        for(;;){
            if(!cam.read(img)) throw runtime_error("采集失败");
            cv::imshow("Space = capture, Esc = cancel",img);
            int key=cv::waitKey(30);
            if(key==27) throw runtime_error("已取消");
            if(key==32) break;
        }
        vector<unsigned char> out;
        cv::imencode(".jpg",img,out);
        return string(out.begin(),out.end());
    }
    ifstream in(path,ios::binary);
    if(!in) throw runtime_error("图片路径不存在");
    return string(istreambuf_iterator<char>(in),{});
}
int main(int argc,char** argv) try {
    string cmd=argc>1?argv[1]:"ping";
    string host="127.0.0.1";
    int port=getenv("FACE_PORT")?stoi(getenv("FACE_PORT")):9090;
    if(cmd=="127.0.0.1" && argc==3){port=stoi(argv[2]);cmd="ping";}
    bool login=cmd=="punch"||cmd=="mine"||cmd=="all"||cmd=="edit";
    bool reg=cmd=="register",scan=cmd=="scan";
    bool img=reg || cmd=="punch" || scan;
    if((!login && !img && cmd!="ping") || ((login||reg) && argc<3) ||
       (img && argc<(scan?3:4)) || (cmd=="edit" && argc!=5))
        throw runtime_error("用法：ping | register 用户 图片 | punch 用户 图片 | scan 图片 | mine 用户 | all 管理员 | edit 管理员 编号 'YYYY-MM-DD HH:MM:SS'");
    string bytes,pass;
    if(img){
        bytes=image_data(argv[scan?2:3]);
        if(bytes.empty() || bytes.size()>limit) throw runtime_error("需要 1 字节至 4 MiB 图片");
    }
    if(login || reg){
        if(isatty(STDIN_FILENO)){
            auto p=getpass("请输入项目密码：");
            if(!p) throw runtime_error("无法读取密码");
            pass=p;
        } else getline(cin,pass);
    }
    int fd=socket(AF_INET,SOCK_STREAM|SOCK_CLOEXEC,0);
    sockaddr_in a{};a.sin_family=AF_INET;a.sin_port=htons(port);
    if(inet_pton(AF_INET,host.c_str(),&a.sin_addr)!=1 || connect(fd,(sockaddr*)&a,sizeof a))
        throw runtime_error("连接失败，请检查服务端和端口");
    timeout(fd,35);
    string in;
    auto read_reply=[&]{
        Train t=receive(fd,in);
        string text(t.value,t.length);
        if(t.type!=SUCCESS) throw runtime_error(text);
        return text;
    };
    if(cmd=="ping") send_all(fd,frame(PING,"hello"));
    if(login || reg) send_all(fd,frame(reg?REGISTER_USERNAME:LOGIN_USERNAME,argv[2])+
                              frame(reg?REGISTER_PASSWORD:LOGIN_PASSWORD,pass));
    if(img){
        int type=reg?IMAGE_REGISTER:IMAGE_UPLOAD;
        send_all(fd,frame(type-1,scan?"1:N":""));
        auto key=read_reply();
        send_all(fd,frame(type,key));
        for(size_t i=0;i<bytes.size();i+=1000) send_all(fd,frame(type,bytes.substr(i,1000)));
        send_all(fd,frame(type,""));
    } else if(cmd=="mine") send_all(fd,frame(NORMAL_QUERY,""));
    else if(cmd=="all") send_all(fd,frame(ROOT_QUERY,""));
    else if(cmd=="edit") send_all(fd,frame(ROOT_EDIT,string(argv[3])+" "+argv[4]));
    cout<<read_reply()<<endl;
    close(fd);
    return 0;
} catch(const exception& e) {cerr<<e.what()<<endl;return 1;}
