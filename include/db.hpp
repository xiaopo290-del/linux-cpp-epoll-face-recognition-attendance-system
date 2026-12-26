#pragma once
#include "vision.hpp"
#include <string>
#include <vector>
struct User { int id; std::string name; bool admin; };
struct Record { User user; Feature feature; };
std::string random_hex(size_t bytes);
void check_username(const std::string& name);
void make_admin(const std::string& name,const std::string& pass);
User login(const std::string& name,const std::string& pass);
Record enroll(const std::string& name,const std::string& pass,const Feature& feature);
std::vector<Record> preload();
int punch(int user_id);
std::string history(int user_id);
std::string edit_time(const std::string& value);
