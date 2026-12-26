#pragma once
#include <string>
bool db_init(const std::string&,const std::string&,const std::string&,const std::string&);
bool db_create_user(const std::string&,const std::string&,const std::string&);
bool db_check_user(const std::string&,const std::string&);
