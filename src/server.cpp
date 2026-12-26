#include "protocol.hpp"
#include "db.hpp"
#include <sys/epoll.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <fcntl.h>
#include <signal.h>
#include <iostream>
#include <algorithm>
#include <mutex>
#include <thread>
#include <functional>
#include <queue>
#include <condition_variable>
#include <unordered_map>
#include <chrono>

using namespace wire;
using namespace std;
using Clock=chrono::steady_clock;
static volatile sig_atomic_t stopping=0;
static void finish(int){stopping=1;}

class Pool {
    mutex lock;
    condition_variable cv;
    queue<function<void()>> jobs;
    vector<thread> threads;
    bool stop=false;
public:
    Pool(){
        for(int i=0;i<2;i++) threads.emplace_back([this]{
            for(;;){
                function<void()> job;
                {
                    unique_lock<mutex> guard(lock);
                    cv.wait(guard,[this]{return stop || !jobs.empty();});
                    if(jobs.empty()) return;
                    job=move(jobs.front()); jobs.pop();
                }
                // 任务出队即放锁。推理、数据库和网络均不占用队列锁。
                job();
            }
        });
    }
    bool submit(function<void()> job){
        {
            lock_guard<mutex> guard(lock);
            if(stop || jobs.size()>=32) return false;
            jobs.push(move(job));
        }
        cv.notify_one();
        return true;
    }
    ~Pool(){
        {lock_guard<mutex> guard(lock);stop=true;}
        cv.notify_all();
        for(auto& t:threads) t.join();
    }
};

struct Request {
    string input,name,password,token;
    int stage=0;
    User user{0,"",false};
    vector<unsigned char> image;
    Clock::time_point deadline=Clock::now()+chrono::seconds(20);
};
static mutex records_lock;
static vector<Record> records;
static bool document_mode=false;

static string recognize(Request& r){
    auto f=extract(r.image);
    if(r.stage==IMAGE_REGISTER){
        auto record=enroll(r.name,r.password,f);
        {lock_guard<mutex> guard(records_lock); records.push_back(move(record));}
        return "registered "+r.name;
    }
    vector<Record> snapshot;
    {lock_guard<mutex> guard(records_lock);snapshot=records;}
    float best=-1;
    User chosen{0,"",false};
    for(auto& item:snapshot){
        if(r.user.id && item.user.id!=r.user.id) continue;
        float score=document_mode?cosine(f,item.feature,false):-euclidean128(f,item.feature);
        if(score>best){best=score;chosen=item.user;}
    }
    if(!chosen.id || (document_mode?best<=0.6f:best< -0.6f)) throw runtime_error("人脸不匹配");
    int id=punch(chosen.id);
    return "attendance "+to_string(id)+" "+chosen.name+" "+
        (document_mode?"cosine=":"distance=")+to_string(document_mode?best:-best);
}

// 同一条连接内完成认证。仅下发一次 token，首个图片帧必须回传。
static void dispatch(int fd,Request& r,Pool& pool){
    if(!pool.submit([fd,job=make_shared<Request>(move(r))]{
        try {send_all(fd,frame(SUCCESS,recognize(*job)));}
        catch(const exception& e){
            try {send_all(fd,frame(FAIL,string(e.what()).substr(0,900)));} catch(...) {}
        }
        close(fd);
    })){
        try {send_all(fd,frame(FAIL,"队列已满"));} catch(...) {}
        close(fd);
    }
}
enum class Action { more,done,worker };
static Action handle(int fd,Request& r,const Train& t){
    string s(t.value,t.length);
    auto reply=[&](const string& result,Action a=Action::done){
        send_all(fd,frame(SUCCESS,result)); return a;
    };
    auto token=[&](int type){
        r.stage=type; r.token=random_hex(16);
        return reply(r.token,Action::more);
    };
    if(!r.stage){
        if(t.type==PING) return reply("pong");
        if(t.type==IMAGE_UPLOAD_TOKEN && s=="1:N") return token(IMAGE_UPLOAD);
        if(t.type==REGISTER_USERNAME || t.type==LOGIN_USERNAME){
            check_username(s);r.name=s;
            r.stage=t.type==REGISTER_USERNAME?REGISTER_PASSWORD:LOGIN_PASSWORD;
            return Action::more;
        }
    } else if(r.stage==REGISTER_PASSWORD && t.type==r.stage){
        r.password=s; r.stage=IMAGE_REGISTER_TOKEN;
        return Action::more;
    } else if(r.stage==LOGIN_PASSWORD && t.type==r.stage){
        r.user=login(r.name,s);r.stage=NORMAL_QUERY;
        return Action::more;
    } else if(r.stage==NORMAL_QUERY){
        if(t.type==NORMAL_QUERY) return reply(history(r.user.id));
        if(r.user.admin && t.type==ROOT_QUERY) return reply(history(0));
        if(r.user.admin && t.type==ROOT_EDIT) return reply(edit_time(s));
        if(!r.user.admin && t.type==IMAGE_UPLOAD_TOKEN) return token(IMAGE_UPLOAD);
    } else if(r.stage==IMAGE_REGISTER_TOKEN && t.type==r.stage){
        return token(IMAGE_REGISTER);
    } else if((r.stage==IMAGE_REGISTER || r.stage==IMAGE_UPLOAD) && t.type==r.stage){
        if(!r.token.empty()){
            if(s!=r.token) throw runtime_error("token 不匹配");
            r.token.clear(); return Action::more;
        }
        if(s.empty()){
            if(r.image.empty()) throw runtime_error("图片为空");
            return Action::worker;
        }
        if(r.image.size()+s.size()>limit) throw runtime_error("图片超过 4 MiB");
        r.image.insert(r.image.end(),s.begin(),s.end());
        return Action::more;
    }
    throw runtime_error("请求顺序或权限错误");
}

static Action read_frames(int fd,Request& r){
    // 每轮只读一个缓冲区，水平触发会在剩余数据到达时再次唤醒。
    char data[16384];
    auto n=recv(fd,data,sizeof data,0);
    if(n<0 && (errno==EAGAIN || errno==EINTR)) return Action::more;
    if(n<=0) return Action::done;
    r.input.append(data,n);
    Train t{};
    while(parse(r.input,t)){
        auto a=handle(fd,r,t);
        if(a!=Action::more) return a;
    }
    return Action::more;
}
int main(int argc,char** argv) try {
    umask(0077);
    if(argc==3 && string(argv[1])=="--admin"){
        string pass;getline(cin,pass);make_admin(argv[2],pass);return 0;
    }
    document_mode=argc>2 && string(argv[2])=="--pdf-cosine";
    int port=argc>1?stoi(argv[1]):9090;
    if(port<=0 || port>65535) throw runtime_error("端口错误");
    int singleton=open(".state/server.lock",O_CREAT|O_RDWR,0600);
    if(singleton<0 || flock(singleton,LOCK_EX|LOCK_NB)) throw runtime_error("项目目录未初始化或服务已启动");
    signal(SIGINT,finish);signal(SIGTERM,finish);
    load_models();
    records=preload();
    int listener=socket(AF_INET,SOCK_STREAM|SOCK_CLOEXEC|SOCK_NONBLOCK,0);
    int ep=epoll_create1(EPOLL_CLOEXEC);
    int one=1;setsockopt(listener,SOL_SOCKET,SO_REUSEADDR,&one,sizeof one);
    sockaddr_in addr{};
    addr.sin_family=AF_INET;addr.sin_port=htons(port);addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    if(ep<0 || bind(listener,(sockaddr*)&addr,sizeof addr) || listen(listener,128))
        throw runtime_error("监听失败");
    auto watch=[&](int fd){
        epoll_event e{};e.events=EPOLLIN|EPOLLRDHUP;e.data.fd=fd;
        return epoll_ctl(ep,EPOLL_CTL_ADD,fd,&e)==0;
    };
    if(!watch(listener)) throw runtime_error("epoll 初始化失败");
    unordered_map<int,Request> pending;
    Pool pool;
    cout<<"ready 127.0.0.1:"<<port<<" cached="<<records.size()<<" rule="<<(document_mode?"cosine":"euclidean")<<endl;
    while(!stopping){
        epoll_event events[64];
        int n=epoll_wait(ep,events,64,200);
        if(n<0 && errno!=EINTR) throw runtime_error("epoll_wait 失败");
        for(int i=0;i<n;i++){
            int fd=events[i].data.fd;
            if(fd==listener){
                for(int j=0;j<32;j++){
                    int c=accept4(fd,nullptr,nullptr,SOCK_NONBLOCK|SOCK_CLOEXEC);
                    if(c<0) break;
                    if(pending.size()>=256 || !watch(c)){close(c);continue;}
                    pending.try_emplace(c);
                }
                continue;
            }
            auto it=pending.find(fd);
            if(it==pending.end()) continue;
            Action a=Action::done;
            try {a=read_frames(fd,it->second);}
            catch(const exception& e){
                try {send_all(fd,frame(FAIL,string(e.what()).substr(0,900)));} catch(...) {}
            }
            if(a==Action::more) continue;
            // 单一所有权。先移出 epoll 并清掉连接状态，再把唯一的 fd 交给工作线程。
            epoll_ctl(ep,EPOLL_CTL_DEL,fd,nullptr);
            auto node=pending.extract(it);
            if(a==Action::worker) dispatch(fd,node.mapped(),pool);
            else close(fd);
        }
        for(auto it=pending.begin();it!=pending.end();){
            if(Clock::now()<it->second.deadline){++it;continue;}
            close(it->first);it=pending.erase(it);
        }
    }
    for(auto& entry:pending) close(entry.first);
    close(listener);close(ep);
    return 0;
} catch(const exception& e){cerr<<e.what()<<endl;return 1;}
