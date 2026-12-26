#include "vision.hpp"
#include <fstream>
#include <iostream>
#include <sstream>
#include <iomanip>
#include <map>
#include <optional>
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
    if(argc!=6) throw runtime_error("lfw_eval root pairs.txt shard_index shard_count pairs_per_class_per_fold");
    ifstream input(argv[2]);
    int folds,k;
    if(!(input>>folds>>k) || folds!=10 || k!=300) throw runtime_error("expected 10 x 300 header");
    int shard=stoi(argv[3]),count=stoi(argv[4]),take=stoi(argv[5]);
    if(count<1 || shard<0 || shard>=count || take<1 || take>k) throw runtime_error("invalid sample");
    load_models();
    map<string,optional<Feature>> cache;
    auto get=[&](string path)->const optional<Feature>& {
        auto it=cache.find(path);
        if(it!=cache.end()) return it->second;
        ifstream f(string(argv[1])+"/"+path,ios::binary);
        if(!f) throw runtime_error("missing "+path);
        vector<unsigned char> bytes(istreambuf_iterator<char>(f),{});
        if(bytes.empty()) throw runtime_error("empty "+path);
        auto& entry=cache[path];
        try {entry=extract(bytes);}
        catch(const runtime_error& e) {
            if(string(e.what())!="请上传恰好一张清晰正脸") throw;
        }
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
        if(x && y) {
            const float d=euclidean128(*x,*y),c=cosine(*x,*y,false);
            cout<<setprecision(9)<<d<<','<<c<<','<<(d<=0.6f)<<','<<(c>0.6f)<<",ok";
        } else cout<<",,,,face_count";
        cout<<endl;
        ++total;
    }
    if(total==0) throw runtime_error("empty evaluation");
    return 0;
} catch(const exception& e) { cerr<<e.what()<<endl; return 1; }
