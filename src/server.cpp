#include "protocol.hpp"
#include "db.hpp"
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <mysql/mysql.h>
#include <atomic>
#include <limits>
#include <memory>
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
static_assert(atomic<bool>::is_always_lock_free);
static atomic<bool> stopping{false};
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
    string input,name,password,token,output;
    int stage=0;
    User user{0,"",false};
    vector<unsigned char> image;
    Clock::time_point created=Clock::now(),progress=created;
    uint64_t seq=0;
    bool waiting=false,closing=false;
};
static mutex records_lock;
static shared_ptr<const Records> records;
static bool document_mode=false;
static atomic<bool> scan_busy{false};

static string recognize(Request& r){
    auto f=extract(r.image);
    if(r.stage==IMAGE_REGISTER){
        auto record=enroll(r.name,r.password,f);
        lock_guard<mutex> guard(records_lock);
        auto updated=make_shared<Records>(*records);
        updated->emplace(record.user.id,move(record));
        records=move(updated);
        return "registered "+r.name;
    }
    shared_ptr<const Records> snapshot;
    {lock_guard<mutex> guard(records_lock);snapshot=records;}
    float best=-numeric_limits<float>::infinity();
    User chosen{0,"",false};
    auto consider=[&](const Record& item){
        float score=document_mode?cosine128(f.embedding,item.embedding):-euclidean128(f.embedding,item.embedding);
        if(score>best || (score==best && item.user.id<chosen.id)) {best=score;chosen=item.user;}
    };
    if(r.user.id){
        auto it=snapshot->find(r.user.id);
        if(it!=snapshot->end()) consider(it->second);
    } else for(const auto& entry:*snapshot) consider(entry.second);
    if(!chosen.id || (document_mode?best<=0.6f:best< -0.6f)) throw runtime_error("人脸不匹配");
    Id id=punch(chosen.id);
    return "attendance "+to_string(id)+" "+chosen.name+" "+
        (document_mode?"cosine=":"distance=")+to_string(document_mode?best:-best);
}

// At most one anonymous scan can be queued or executing.
static bool dispatch(int fd,Request& r,Pool& pool){
    bool scan=r.stage==IMAGE_UPLOAD && !r.user.id;
    if(scan && scan_busy.exchange(true)) return false;
    bool queued=pool.submit([fd,scan,job=make_shared<Request>(move(r))]{
        Fd owned(fd);
        string response;
        try {response=frame(SUCCESS,recognize(*job));}
        catch(const exception& e){response=frame(FAIL,string(e.what()).substr(0,900));}
        try {send_all(fd,response);} catch(const exception& e){cerr<<e.what()<<endl;}
        if(scan) scan_busy=false;
    });
    if(scan && !queued) scan_busy=false;
    return queued;
}

// Control workers only see copied credentials. The reactor owns their sockets.
struct Completion {
    int fd;
    uint64_t seq;
    User user{0,"",false};
    int upload=0;
    string response;
};
struct Mailbox {
    Fd wake{eventfd(0,EFD_NONBLOCK|EFD_CLOEXEC)};
    mutex lock;
    queue<Completion> replies;
    void post(Completion reply){
        {lock_guard<mutex> g(lock);replies.push(move(reply));}
        uint64_t one=1;
        while(write(wake.value,&one,sizeof one)<0 && errno==EINTR){}
    }
    queue<Completion> take(){
        uint64_t n;
        while(read(wake.value,&n,sizeof n)<0 && errno==EINTR){}
        queue<Completion> ready;
        lock_guard<mutex> g(lock);ready.swap(replies);return ready;
    }
};
static void queue_token(Request& r,int type){
    r.stage=type; r.token=random_hex(16);
    r.output+=frame(SUCCESS,r.token);
}
enum class Action { more,done,worker,control };
static Action handle(Request& r,const Train& t){
    string s(t.value,t.length);
    if(!r.stage){
        if(t.type==PING){r.output=frame(SUCCESS,"pong");return Action::done;}
        if(t.type==IMAGE_UPLOAD_TOKEN && s=="1:N"){
            queue_token(r,IMAGE_UPLOAD);return Action::more;
        }
        if(t.type==REGISTER_USERNAME || t.type==LOGIN_USERNAME){
            check_username(s);r.name=s;
            r.stage=t.type==REGISTER_USERNAME?REGISTER_PASSWORD:LOGIN_PASSWORD;
            return Action::more;
        }
    } else if((r.stage==REGISTER_PASSWORD || r.stage==LOGIN_PASSWORD) && t.type==r.stage){
        check_password(s);r.password=s;
        r.stage=t.type==REGISTER_PASSWORD?IMAGE_REGISTER_TOKEN:NORMAL_QUERY;
        return Action::more;
    } else if((r.stage==IMAGE_REGISTER_TOKEN && t.type==r.stage) || r.stage==NORMAL_QUERY){
        return Action::control;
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
static bool submit_control(Pool& pool,Mailbox& box,int fd,Request& r,const Train& t){
    return pool.submit([&box,fd,seq=r.seq,name=r.name,password=r.stage==NORMAL_QUERY?move(r.password):string{},
                        reg=r.stage==IMAGE_REGISTER_TOKEN,type=t.type,value=string(t.value,t.length)]{
        Completion c{}; c.fd=fd;c.seq=seq;
        try {
            if(reg){check_available(name);c.upload=IMAGE_REGISTER;}
            else {
                c.user=login(name,password);
                if(type==NORMAL_QUERY) c.response=frame(SUCCESS,history(c.user.id));
                else if(c.user.admin && type==ROOT_QUERY) c.response=frame(SUCCESS,history(0));
                else if(c.user.admin && type==ROOT_EDIT) c.response=frame(SUCCESS,edit_time(value));
                else if(!c.user.admin && type==IMAGE_UPLOAD_TOKEN) c.upload=IMAGE_UPLOAD;
                else throw runtime_error("请求顺序或权限错误");
            }
        } catch(const exception& e){c.response=frame(FAIL,string(e.what()).substr(0,900));}
        box.post(move(c));
    });
}
static bool flush_output(int fd,Request& r){
    while(!r.output.empty()){
        auto n=send(fd,r.output.data(),r.output.size(),MSG_NOSIGNAL);
        if(n<0 && errno==EINTR) continue;
        if(n<0 && (errno==EAGAIN || errno==EWOULDBLOCK)) return true;
        if(n<=0) return false;
        r.output.erase(0,n);r.progress=Clock::now();
    }
    return !r.closing;
}
struct MysqlRuntime {
    MysqlRuntime(){if(mysql_library_init(0,nullptr,nullptr)) throw runtime_error("mysql_library_init");}
    ~MysqlRuntime(){mysql_library_end();}
};
int main(int argc,char** argv) try {
    umask(0077);
    MysqlRuntime mysql;
    if(argc==3 && string(argv[1])=="--admin"){
        string pass;getline(cin,pass);make_admin(argv[2],pass);return 0;
    }
    document_mode=argc>2 && string(argv[2])=="--pdf-cosine";
    int port=argc>1?port_number(argv[1]):9090;
    if(argc>3 || (argc==3 && !document_mode)) throw runtime_error("参数错误");
    int singleton=open(".state/server.lock",O_CREAT|O_RDWR,0600);
    Fd singleton_owner(singleton);
    if(singleton<0 || flock(singleton,LOCK_EX|LOCK_NB)) throw runtime_error("项目目录未初始化或服务已启动");
    signal(SIGINT,finish);signal(SIGTERM,finish);
    load_models();
    records=make_shared<const Records>(preload());
    int listener=socket(AF_INET,SOCK_STREAM|SOCK_CLOEXEC|SOCK_NONBLOCK,0);
    int ep=epoll_create1(EPOLL_CLOEXEC);
    if(listener<0) throw runtime_error("socket failed");
    int one=1;setsockopt(listener,SOL_SOCKET,SO_REUSEADDR,&one,sizeof one);
    sockaddr_in addr{};
    addr.sin_family=AF_INET;addr.sin_port=htons(port);addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    if(ep<0 || bind(listener,(sockaddr*)&addr,sizeof addr) || listen(listener,128))
        throw runtime_error("监听失败");
    auto watch=[&](int fd){
        epoll_event e{};e.events=EPOLLIN|EPOLLRDHUP;e.data.fd=fd;
        return epoll_ctl(ep,EPOLL_CTL_ADD,fd,&e)==0;
    };
    Mailbox box;
    if(!watch(listener) || !watch(box.wake.value)) throw runtime_error("epoll 初始化失败");
    unordered_map<int,Request> pending;
    auto detach=[&](int fd){epoll_ctl(ep,EPOLL_CTL_DEL,fd,nullptr);};
    auto reject=[&](int fd,const string& msg){
        detach(fd);
        auto reply=frame(FAIL,msg);
        if(send(fd,reply.data(),reply.size(),MSG_NOSIGNAL|MSG_DONTWAIT)!=ssize_t(reply.size()))
            cerr<<"could not send rejection: "<<msg<<endl;
        close(fd);
    };
    uint64_t serial=0;
    {
    Pool pool,control;
    cout<<"ready 127.0.0.1:"<<port<<" cached="<<records->size()<<" rule="<<(document_mode?"cosine":"euclidean")<<endl;
    // A pending connection has at most one outstanding reply. Disable input until drained.
    auto service=[&](int fd,bool can_read){
        auto it=pending.find(fd);
        if(it==pending.end()) return;
        Request& r=it->second;
        if(r.waiting) return;
        auto drop=[&]{detach(fd);pending.erase(it);close(fd);};
        try {
            if(can_read && r.output.empty() && !r.closing){
                char buf[16384];
                auto n=recv(fd,buf,sizeof buf,0);
                if(n==0){drop();return;}
                if(n<0 && errno!=EAGAIN && errno!=EWOULDBLOCK && errno!=EINTR){drop();return;}
                if(n>0){r.input.append(buf,n);r.progress=Clock::now();}
            }
            Train t{};
            for(;;){
                if(!flush_output(fd,r)){drop();return;}
                if(!r.output.empty() || !parse(r.input,t)) break;
                auto action=handle(r,t);
                if(action==Action::done) r.closing=true;
                if(action==Action::control){
                    if(!submit_control(control,box,fd,r,t)) throw runtime_error("认证队列已满");
                    detach(fd);r.waiting=true;return;
                }
                if(action==Action::worker){
                    detach(fd);
                    auto node=pending.extract(it);
                    if(!dispatch(fd,node.mapped(),pool)){
                        // No worker owns this socket. Restore reactor ownership for a buffered rejection.
                        if(!watch(fd)){reject(fd,"队列已满或扫码繁忙");return;}
                        auto& refused=pending.try_emplace(fd).first->second;
                        refused.seq=++serial;refused.closing=true;
                        refused.output=frame(FAIL,"队列已满或扫码繁忙");
                        epoll_event writable{};writable.events=EPOLLOUT;writable.data.fd=fd;
                        if(epoll_ctl(ep,EPOLL_CTL_MOD,fd,&writable)){
                            pending.erase(fd);reject(fd,"队列已满或扫码繁忙");
                        }
                    }
                    return;
                }
            }
        } catch(const exception& e){
            r.closing=true;r.output=frame(FAIL,string(e.what()).substr(0,900));
            if(!flush_output(fd,r)){drop();return;}
        }
        epoll_event e{};e.data.fd=fd;
        e.events=r.output.empty()?(EPOLLIN|EPOLLRDHUP):EPOLLOUT;
        if(epoll_ctl(ep,EPOLL_CTL_MOD,fd,&e)) drop();
    };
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
                    if(pending.size()>=256 || !watch(c)){reject(c,"连接已满");continue;}
                    pending.try_emplace(c).first->second.seq=++serial;
                }
            } else if(fd==box.wake.value){
                auto ready=box.take();
                for(;!ready.empty();ready.pop()){
                    auto& c=ready.front();
                    auto it=pending.find(c.fd);
                    if(it==pending.end() || it->second.seq!=c.seq) continue;
                    Request& r=it->second;
                    r.waiting=false;
                    if(!watch(c.fd)){pending.erase(it);reject(c.fd,"连接恢复失败");continue;}
                    r.user=move(c.user);
                    if(c.upload){
                        try {queue_token(r,c.upload);}
                        catch(const exception&){r.closing=true;r.output=frame(FAIL,"生成令牌失败");}
                    } else {r.closing=true;r.output=move(c.response);}
                    service(c.fd,false);
                }
            } else {
                // LT keeps reporting readable bytes after a peer half-closes.
                service(fd,(events[i].events & (EPOLLIN|EPOLLRDHUP|EPOLLERR|EPOLLHUP))!=0);
            }
        }
        auto now=Clock::now();
        for(auto it=pending.begin();it!=pending.end();){
            auto& r=it->second;
            if(now-r.progress<chrono::seconds(20) && now-r.created<chrono::seconds(120)){++it;continue;}
            int fd=it->first;
            if(r.output.empty()) reject(fd,"连接超时");
            else {detach(fd);close(fd);cerr<<"write timeout"<<endl;}
            it=pending.erase(it);
        }
    }
    }
    for(auto& entry:pending){detach(entry.first);close(entry.first);}
    close(listener);close(ep);
    return 0;
} catch(const exception& e){cerr<<e.what()<<endl;return 1;}
