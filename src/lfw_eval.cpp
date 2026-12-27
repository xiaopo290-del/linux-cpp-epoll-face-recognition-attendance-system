#include "vision.hpp"
#include <fstream>
#include <iostream>
#include <sstream>
#include <iomanip>
#include <map>
#include <optional>
#include <sys/file.h>
#include <fcntl.h>
#include <unistd.h>
#include <filesystem>
#include <stdexcept>
using namespace std;

static string file(const string& name,int n) {
    if(name.empty() || name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789.-")!=string::npos || name==".." || n<=0)
        throw runtime_error("invalid pair");
    ostringstream s;
    s<<name<<"/"<<name<<"_"<<setw(4)<<setfill('0')<<n<<".jpg";
    return s.str();
}

int main(int argc,char** argv) try {
    if(argc!=6 && argc!=7) throw runtime_error("lfw_eval root pairs.txt shard_index shard_count pairs_per_class_per_fold [shared_scratch]");
    ifstream input(argv[2]);
    int folds,k;
    if(!(input>>folds>>k) || folds!=10 || k!=300) throw runtime_error("expected 10 x 300 header");
    int shard=stoi(argv[3]),count=stoi(argv[4]),take=stoi(argv[5]);
    if(count<1 || shard<0 || shard>=count || take<1 || take>k) throw runtime_error("invalid sample");
    load_models();
    struct Result { int faces=-1; Feature feature{}; };
    map<string,Result> cache;
    auto get=[&](const string& path)->const Result& {
        auto [it,inserted]=cache.try_emplace(path);
        Result& entry=it->second;
        if(!inserted) return entry;
        // Per-run private directory, one flock per photo. Release it before opening the next photo.
        struct Lock { int fd=-1; ~Lock(){if(fd>=0)close(fd);} } lock;
        if(argc==7){
            auto name=filesystem::path(argv[6])/filesystem::path(path).filename();
            lock.fd=open(name.c_str(),O_RDWR|O_CREAT|O_NOFOLLOW|O_CLOEXEC,0600);
            if(lock.fd<0 || flock(lock.fd,LOCK_EX)) throw runtime_error("image cache lock");
            auto n=read(lock.fd,&entry,sizeof entry);
            if(n==sizeof entry) return entry;
            if(n!=0) throw runtime_error("incomplete image cache");
        }
        ifstream f(string(argv[1])+"/"+path,ios::binary);
        if(!f) throw runtime_error("missing "+path);
        vector<unsigned char> bytes(istreambuf_iterator<char>(f),{});
        if(bytes.empty()) throw runtime_error("empty "+path);
        try {entry.feature=extract(bytes);entry.faces=1;}
        catch(const FaceCountError& e){entry.faces=static_cast<int>(e.count);}
        if(lock.fd>=0 && write(lock.fd,&entry,sizeof entry)!=sizeof entry)
            throw runtime_error("image cache write");
        return entry;
    };
    string line;
    getline(input,line);
    int total=0;
    for(int id=0;id<folds*2*k;id++){
        if(!getline(input,line)) throw runtime_error("truncated pairs");
        bool same=id%(2*k)<k;
        int pos=id%k;
        if(pos>=take || (id/k*take+pos)%count!=shard) continue;
        string a,b,extra;
        int i,j;
        istringstream in(line);
        if(!(in>>a>>i)) throw runtime_error("bad label");
        if(same) b=a; else in>>b;
        if(!(in>>j) || (in>>extra)) throw runtime_error("bad indices");
        auto& x=get(file(a,i));
        auto& y=get(file(b,j));
        cout<<id<<','<<id/(2*k)+1<<','<<same<<',';
        if(x.faces==1 && y.faces==1) {
            const float d=euclidean128(x.feature,y.feature),c=cosine(x.feature,y.feature,false);
            cout<<setprecision(9)<<d<<','<<c<<','<<(d<=0.6f)<<','<<(c>0.6f)<<",ok";
        } else cout<<",,,,"<<((x.faces==0 || y.faces==0)?"zero_face":"multi_face");
        cout<<','<<x.faces<<','<<y.faces<<endl;
        ++total;
    }
    if(total==0) throw runtime_error("empty evaluation");
    return 0;
} catch(const exception& e) { cerr<<e.what()<<endl; return 1; }
