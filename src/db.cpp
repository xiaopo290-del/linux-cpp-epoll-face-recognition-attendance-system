#include "db.hpp"
#include <mysql/mysql.h>
#include <sys/random.h>
#include <crypt.h>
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
    [[noreturn]] void fail(){
        if(mysql_errno(c.get())==1062) throw runtime_error("用户名已存在");
        cerr<<"mysql error "<<mysql_errno(c.get())<<endl;
        throw runtime_error("数据库操作失败");
    }
    Rows exec(const string& sql){
        if(mysql_query(c.get(),sql.c_str())) fail();
        unique_ptr<MYSQL_RES,decltype(&mysql_free_result)> res(mysql_store_result(c.get()),mysql_free_result);
        Rows rows;
        if(!res && mysql_field_count(c.get())) fail();
        if(res) while(auto row=mysql_fetch_row(res.get()))
            rows.emplace_back(row,row+mysql_num_fields(res.get()));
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
    if(p.empty() || p.size()>100 || p.find(char(0))!=string::npos) throw runtime_error("密码长度应为 1 到 100 字节");
    crypt_data data{};
    auto h=crypt_r(p.c_str(),("$6$"+salt+"$").c_str(),&data);
    if(!h || h[0]=='*') throw runtime_error("密码处理失败");
    return h;
}
int create(Db& db,const string& name,const string& p,bool admin){
    check_username(name);
    auto salt=random_hex(8),hash=hash_pass(p,salt);
    db.exec("INSERT INTO user_info(username,salt,encrypted_password,is_admin) VALUES("+
        Db::val(name)+","+Db::val(salt)+","+Db::val(hash)+","+(admin?"1":"0")+")");
    return mysql_insert_id(db.c.get());
}
string path_of(int id){return ".state/f/"+to_string(id)+".bin";}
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
    if(rows.empty() || hash_pass(pass,rows[0][1])!=rows[0][2]) throw runtime_error("登录失败");
    return {stoi(rows[0][0]),name,rows[0][3]=="1"};
}
Record enroll(const string& name,const string& pass,const Feature& f){
    Db db;
    db.exec("START TRANSACTION");
    int id=create(db,name,pass,false);
    auto path=path_of(id);
    filesystem::create_directories(".state/f");
    static_assert(sizeof(Feature)==264*sizeof(float));
    try {
        ofstream out(path,ios::binary);
        out.write(reinterpret_cast<const char*>(&f),sizeof f);
        out.close();
        if(!out) throw runtime_error("特征文件写入失败");
        db.exec("INSERT INTO face_features(user_id,feature_path) VALUES("+to_string(id)+","+Db::val(path)+")");
        db.exec("COMMIT");
    } catch(...) {
        // 断开连接时 MySQL 自动回滚未提交的事务。保留结果不明的文件以便核查。
        throw;
    }
    return {{id,name,false},f};
}
vector<Record> preload(){
    Db db;
    auto rows=db.exec("SELECT u.id,u.username,f.feature_path FROM face_features f JOIN user_info u ON u.id=f.user_id WHERE is_admin=0 ORDER BY u.id");
    vector<Record> records;
    for(auto& r:rows){
        int id=stoi(r[0]);
        if(r[2]!=path_of(id)) throw runtime_error("用户特征路径异常");
        Feature f{};
        ifstream in(r[2],ios::binary);
        if(!in.read(reinterpret_cast<char*>(&f),sizeof f) || in.peek()!=EOF) throw runtime_error("用户特征文件损坏");
        records.push_back({{id,r[1],false},f});
    }
    return records;
}
int punch(int id){
    Db db;
    db.exec("INSERT INTO attendance(user_id) VALUES("+to_string(id)+")");
    return mysql_insert_id(db.c.get());
}
string history(int id){
    Db db;
    string where=id?" WHERE a.user_id="+to_string(id):"";
    auto rows=db.exec("SELECT a.id,u.username,a.check_time FROM attendance a JOIN user_info u ON a.user_id=u.id"+where+" ORDER BY a.id DESC LIMIT 10");
    string s="id username check_time";
    for(auto& row:rows) s+="\n"+row[0]+" "+row[1]+" "+row[2];
    return s;
}
string edit_time(const string& value){
    auto sep=value.find(' ');
    if(sep==string::npos || !sep || value.substr(0,sep).find_first_not_of("0123456789")!=string::npos || value.size()!=sep+20)
        throw runtime_error("格式为 记录编号 YYYY-MM-DD HH:MM:SS");
    Db db;
    db.exec("UPDATE attendance SET check_time="+Db::val(value.substr(sep+1))+" WHERE id="+to_string(stoi(value.substr(0,sep))));
    if(!mysql_affected_rows(db.c.get())) throw runtime_error("没有变更记录");
    return "updated";
}
