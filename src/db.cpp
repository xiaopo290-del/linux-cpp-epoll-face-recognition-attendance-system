#include "db.hpp"
#include <mysql/mysql.h>
#include <crypt.h>
#include <random>
#include <sstream>
namespace {MYSQL* conn=nullptr;}
bool db_init(const std::string&host,const std::string&user,const std::string&pass,const std::string&name){conn=mysql_init(nullptr);return conn&&mysql_real_connect(conn,host.c_str(),user.c_str(),pass.c_str(),name.c_str(),0,nullptr,0);}
bool db_create_user(const std::string&u,const std::string&p,const std::string&salt){if(!conn)return false;std::string setting="$6$"+salt+"$";const char*h=crypt(p.c_str(),setting.c_str());if(!h)return false;std::string q="INSERT INTO user_info(username,salt,encrypted_password) VALUES('"+u+"','"+salt+"','"+h+"')";return mysql_query(conn,q.c_str())==0;}
bool db_check_user(const std::string&u,const std::string&p){if(!conn)return false;std::string q="SELECT salt,encrypted_password FROM user_info WHERE username='"+u+"'";if(mysql_query(conn,q.c_str()))return false;auto*r=mysql_store_result(conn);if(!r)return false;auto*row=mysql_fetch_row(r);bool ok=false;if(row){std::string h=crypt(p.c_str(),(std::string("$6$")+row[0]+"$").c_str());ok=!h.empty()&&h==row[1];}mysql_free_result(r);return ok;}
