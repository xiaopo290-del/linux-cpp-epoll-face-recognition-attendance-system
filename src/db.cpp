#include "db.hpp"
#include <mysql/mysql.h>
#include <sys/random.h>
#include <crypt.h>
#include <openssl/crypto.h>
#include <cmath>
#include <charconv>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <cstdlib>
#include <fstream>
#include <filesystem>
#include <memory>
#include <iostream>
#include <stdexcept>
#include <algorithm>
using namespace std;
using Rows=vector<vector<string>>;

namespace {
struct Db {
    unique_ptr<MYSQL,decltype(&mysql_close)> c{mysql_init(nullptr),mysql_close};
    Db(){
        if(!c || !getenv("FACE_PASS") || !getenv("FACE_SOCKET"))
            throw runtime_error("请先启动项目数据库并加载 env.sh");
        unsigned seconds=5;
        mysql_options(c.get(),MYSQL_OPT_CONNECT_TIMEOUT,&seconds);
        mysql_options(c.get(),MYSQL_OPT_READ_TIMEOUT,&seconds);
        mysql_options(c.get(),MYSQL_OPT_WRITE_TIMEOUT,&seconds);
        if(!mysql_real_connect(c.get(),"localhost",getenv("FACE_USER"),getenv("FACE_PASS"),
                              getenv("FACE_DB"),0,getenv("FACE_SOCKET"),0)) fail();
        exec("SET SESSION innodb_lock_wait_timeout=4");
    }
    [[noreturn]] void fail(bool creating=false){
        if(creating && mysql_errno(c.get())==1062 && strstr(mysql_error(c.get()),"username")) throw runtime_error("用户名已存在");
        cerr<<"mysql error "<<mysql_errno(c.get())<<endl;
        throw runtime_error("数据库操作失败");
    }
    Rows exec(const string& sql,bool creating=false){
        if(mysql_query(c.get(),sql.c_str())) fail(creating);
        unique_ptr<MYSQL_RES,decltype(&mysql_free_result)> res(mysql_store_result(c.get()),mysql_free_result);
        Rows rows;
        if(!res && mysql_field_count(c.get())) fail();
        if(res) while(auto row=mysql_fetch_row(res.get()))
        {
            rows.emplace_back();
            for(unsigned i=0;i<mysql_num_fields(res.get());++i)
                rows.back().emplace_back(row[i]?row[i]:"");
        }
        return rows;
    }
    // 用十六进制字面量绑定外部字节，SQL 结构由固定字符串及整数构成。
    static string val(const string& v){
        string s="X'";
        for(unsigned char x:v){s+="0123456789abcdef"[x>>4];s+="0123456789abcdef"[x&15];}
        return s+"'";
    }
};
string hash_pass(const string& p,const string& salt){
    check_password(p);
    crypt_data data{};
    auto h=crypt_r(p.c_str(),("$6$"+salt+"$").c_str(),&data);
    if(!h || h[0]=='*') throw runtime_error("密码处理失败");
    return h;
}
Id create(Db& db,const string& name,const string& p,bool admin){
    check_username(name);
    auto salt=random_hex(8),hash=hash_pass(p,salt);
    db.exec("INSERT INTO user_info(username,salt,encrypted_password,is_admin) VALUES("+
        Db::val(name)+","+Db::val(salt)+","+Db::val(hash)+","+(admin?"1":"0")+")",true);
    return mysql_insert_id(db.c.get());
}
string path_of(Id id){return ".state/f/"+to_string(id)+".bin";}
}
void check_password(const string& p){
    if(p.empty() || p.size()>100 || p.find(char(0))!=string::npos)
        throw runtime_error("密码长度应为 1 到 100 字节");
}
void check_available(const string& name){
    Db db;
    if(!db.exec("SELECT id FROM user_info WHERE username="+Db::val(name)).empty())
        throw runtime_error("用户名已存在");
}
void check_username(const string& name){
    if(name.empty() || name.size()>50 || name.find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_-")!=string::npos)
        throw runtime_error("用户名应为 1 至 50 位字母、数字、下划线或短横线");
}
string random_hex(size_t bytes){
    string s;
    for(size_t i=0;i<bytes;i++){
        unsigned char b;
        if(getrandom(&b,1,0)!=1) throw runtime_error("随机数生成失败");
        s+="0123456789abcdef"[b>>4];s+="0123456789abcdef"[b&15];
    }
    return s;
}
void make_admin(const string& name,const string& pass){
    Db db; create(db,name,pass,true);
}
User login(const string& name,const string& pass){
    check_username(name);
    Db db;
    auto rows=db.exec("SELECT id,salt,encrypted_password,is_admin FROM user_info WHERE username="+Db::val(name));
    // Always execute a SHA-512 crypt and compare fixed-size buffers, including unknown users.
    string supplied=hash_pass(pass,rows.empty()?"0000000000000000":rows[0][1]);
    string expected=rows.empty()?string():rows[0][2];
    supplied.resize(121,'\0');expected.resize(121,'\0');
    if(CRYPTO_memcmp(supplied.data(),expected.data(),121)!=0 || rows.empty()) throw runtime_error("登录失败");
    return {stoull(rows[0][0]),name,rows[0][3]=="1"};
}
Record enroll(const string& name,const string& pass,const Feature& f){
    Db db;
    db.exec("START TRANSACTION");
    Id id=create(db,name,pass,false);
    auto path=path_of(id);
    filesystem::create_directories(".state/f");
    static_assert(sizeof(Feature)==264*sizeof(float));
    string tmp=path+".tmp.XXXXXX";
    int fd=mkstemp(tmp.data());
    if(fd<0) throw runtime_error("特征临时文件创建失败");
    bool published=false,committing=false;
    try {
        for(size_t sent=0;sent<sizeof f;){
            auto n=write(fd,reinterpret_cast<const char*>(&f)+sent,sizeof f-sent);
            if(n<0 && errno==EINTR) continue;
            if(n<=0) throw runtime_error("特征文件写入失败");
            sent+=n;
        }
        if(fsync(fd)) throw runtime_error("特征文件同步失败");
        int rc=close(fd);fd=-1;
        if(rc || rename(tmp.c_str(),path.c_str())) throw runtime_error("特征文件发布失败");
        published=true;
        int dir=open(".state/f",O_RDONLY|O_DIRECTORY|O_CLOEXEC);
        if(dir<0) throw runtime_error("特征目录打开失败");
        rc=fsync(dir);close(dir);
        if(rc) throw runtime_error("特征目录同步失败");
        db.exec("INSERT INTO face_features(user_id,feature_path) VALUES("+to_string(id)+","+Db::val(path)+")");
        committing=true;
        db.exec("COMMIT");
    } catch(...) {
        if(fd>=0) close(fd);
        if(!published) unlink(tmp.c_str());
        else if(!committing || (mysql_errno(db.c.get())>0 && mysql_errno(db.c.get())<2000)) {
            if(unlink(path.c_str())) cerr<<"feature cleanup failed id="<<id<<endl;
        } else cerr<<"commit outcome uncertain, reconcile feature id="<<id<<endl;
        // Connection teardown rolls back any uncommitted transaction.
        throw;
    }
    return {{id,name,false},f.embedding};
}
Records preload(){
    Db db;
    auto rows=db.exec("SELECT u.id,u.username,f.feature_path FROM face_features f JOIN user_info u ON u.id=f.user_id WHERE is_admin=0 ORDER BY u.id");
    Records records;
    for(auto& r:rows){
        Id id=stoull(r[0]);
        if(r[2]!=path_of(id)){cerr<<"skip feature path id="<<id<<endl;continue;}
        Feature f{};
        ifstream in(r[2],ios::binary);
        if(!in.read(reinterpret_cast<char*>(&f),sizeof f) || in.peek()!=EOF ||
           !all_of(f.embedding.begin(),f.embedding.end(),[](float v){return isfinite(v);}) ||
           !all_of(f.points.begin(),f.points.end(),[](float v){return isfinite(v);}) ||
           all_of(f.embedding.begin(),f.embedding.end(),[](float v){return v==0;})){
            cerr<<"skip missing or corrupt feature id="<<id<<endl;continue;
        }
        records.emplace(id,Record{{id,r[1],false},f.embedding});
    }
    return records;
}
Id punch(Id id){
    Db db;
    db.exec("INSERT INTO attendance(user_id) VALUES("+to_string(id)+")");
    return mysql_insert_id(db.c.get());
}
string history(Id id){
    Db db;
    string where=id?" WHERE a.user_id="+to_string(id):"";
    auto rows=db.exec("SELECT a.id,u.username,a.check_time FROM attendance a JOIN user_info u ON a.user_id=u.id"+where+" ORDER BY a.id DESC LIMIT 10");
    string s="id username check_time";
    for(auto& row:rows) s+="\n"+row[0]+" "+row[1]+" "+row[2];
    return s;
}
string edit_time(const string& value){
    const auto sep=value.find(' ');
    const char* bad="格式为 记录编号 YYYY-MM-DD HH:MM:SS";
    if(sep==string::npos || !sep || value.size()!=sep+20) throw runtime_error(bad);
    Id id=0;
    auto parsed=from_chars(value.data(),value.data()+sep,id);
    if(parsed.ec!=errc{} || parsed.ptr!=value.data()+sep || id==0) throw runtime_error(bad);
    string stamp=value.substr(sep+1),mask="0000-00-00 00:00:00";
    for(size_t i=0;i<mask.size();++i)
        if(mask[i]=='0' ? (stamp[i]<'0' || stamp[i]>'9') : stamp[i]!=mask[i]) throw runtime_error(bad);
    auto num=[&](int i){return stoi(stamp.substr(i,2));};
    int y=stoi(stamp.substr(0,4)),m=num(5),day=num(8);
    int days[]={0,31,28,31,30,31,30,31,31,30,31,30,31};
    if(y%4==0 && (y%100!=0 || y%400==0)) days[2]++;
    if(y<1970 || y>2038 || m<1 || m>12 || day<1 || day>days[m] || num(11)>23 || num(14)>59 || num(17)>59)
        throw runtime_error("非法日期时间");
    Db db;
    db.exec("START TRANSACTION");
    auto rows=db.exec("SELECT check_time FROM attendance WHERE id="+to_string(id)+" FOR UPDATE");
    if(rows.empty()) throw runtime_error("记录不存在");
    bool same=rows[0][0]==stamp;
    if(!same) db.exec("UPDATE attendance SET check_time="+Db::val(stamp)+" WHERE id="+to_string(id));
    db.exec("COMMIT");
    return same?"unchanged":"updated";
}
