#include "protocol.hpp"
#include <opencv2/videoio.hpp>
#include <opencv2/highgui.hpp>
#include <opencv2/imgcodecs.hpp>
#include <iostream>
#include <fstream>
#include <memory>
#include <cstdlib>
#include <termios.h>
using namespace std;
using namespace wire;

string image_data(const string& path) {
    if(path=="camera"){
        cv::VideoCapture cam(0);
        if(!cam.isOpened()) throw runtime_error("camera unavailable; provide an image file");
        cv::Mat img;
        for(;;){
            if(!cam.read(img) || img.empty()) throw runtime_error("camera capture failed");
            cv::imshow("Space = capture, Esc = cancel",img);
            int key=cv::waitKey(30);
            if(key==27) throw runtime_error("capture cancelled");
            if(key==32) break;
        }
        vector<unsigned char> out;
        if(!cv::imencode(".jpg",img,out) || out.empty()) throw runtime_error("image encoding failed");
        return string(out.begin(),out.end());
    }
    ifstream in(path,ios::binary|ios::ate);
    if(!in) throw runtime_error("image path does not exist");
    auto size=in.tellg();
    if(size<=0 || size>streamoff(limit)) throw runtime_error("image must be between 1 byte and 4 MiB");
    string bytes(static_cast<size_t>(size),'\0');
    in.seekg(0);
    if(!in.read(bytes.data(),size)) throw runtime_error("failed to read image file");
    return bytes;
}
int main(int argc,char** argv) try {
    if(argc==2 && (string(argv[1])=="--version" || string(argv[1])=="-v")){
        cout<<"face_client "<<FACE_VERSION<<endl;
        return 0;
    }
    string cmd=argc>1?argv[1]:"ping";
    string host=host_address();
    int port=getenv("FACE_PORT")?port_number(getenv("FACE_PORT")):9090;
    bool login=cmd=="punch"||cmd=="mine"||cmd=="all"||cmd=="edit";
    bool reg=cmd=="register",scan=cmd=="scan";
    bool img=reg || cmd=="punch" || scan;
    if((!login && !img && cmd!="ping") || ((login||reg) && argc<3) ||
       (img && argc<(scan?3:4)) || (cmd=="edit" && argc!=5))
        throw runtime_error("usage: ping | register <user> <image> | punch <user> <image> | scan <image> | mine <user> | all <admin> | edit <admin> <id> 'YYYY-MM-DD HH:MM:SS'");
    string bytes,pass;
    if(img){
        bytes=image_data(argv[scan?2:3]);
        if(bytes.empty() || bytes.size()>limit) throw runtime_error("image must be between 1 byte and 4 MiB");
    }
    if(login || reg){
        if(isatty(STDIN_FILENO)){
            termios old{};
            if(tcgetattr(STDIN_FILENO,&old)) throw runtime_error("failed to read terminal settings");
            auto hidden=old;
            hidden.c_lflag&=~ECHO;
            if(tcsetattr(STDIN_FILENO,TCSAFLUSH,&hidden)) throw runtime_error("failed to disable terminal echo");
            struct Restore {
                termios mode;
                ~Restore(){tcsetattr(STDIN_FILENO,TCSANOW,&mode);cerr<<endl;}
            } restore{old};
            cerr<<"Password: ";
            if(!getline(cin,pass)) throw runtime_error("failed to read password");
        } else getline(cin,pass);
    }
    int fd=socket(AF_INET,SOCK_STREAM|SOCK_CLOEXEC,0);
    if(fd<0) throw runtime_error("failed to create socket");
    Fd socket_owner(fd);
    sockaddr_in a{};a.sin_family=AF_INET;a.sin_port=htons(port);
    if(inet_pton(AF_INET,host.c_str(),&a.sin_addr)!=1 || connect(fd,(sockaddr*)&a,sizeof a))
        throw runtime_error("connection failed; check server status and port");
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
        string batch=frame(type,key);
        batch.reserve(65536);
        for(size_t i=0;i<bytes.size();i+=1000){
            batch+=frame(type,bytes.substr(i,1000));
            if(batch.size()>=64000){send_all(fd,batch);batch.clear();}
        }
        batch+=frame(type,"");
        send_all(fd,batch);
    } else if(cmd=="mine") send_all(fd,frame(NORMAL_QUERY,""));
    else if(cmd=="all") send_all(fd,frame(ROOT_QUERY,""));
    else if(cmd=="edit") send_all(fd,frame(ROOT_EDIT,string(argv[3])+" "+argv[4]));
    cout<<read_reply()<<endl;
    return 0;
} catch(const exception& e) {cerr<<e.what()<<endl;return 1;}
