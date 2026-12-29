#pragma once
#include "vision.hpp"
#include <string>
#include <vector>
#include <cstdint>
#include <unordered_map>
using Id=std::uint64_t;
struct User { Id id; std::string name; bool admin; };
struct Record { User user; Embedding embedding; };
using Records=std::unordered_map<Id,Record>;
void db_pool_shutdown();
void check_password(const std::string& password);
void check_available(const std::string& name);
std::string random_hex(size_t bytes);
void check_username(const std::string& name);
void make_admin(const std::string& name,const std::string& pass);
User login(const std::string& name,const std::string& pass);
Record enroll(const std::string& name,const std::string& pass,const Feature& feature);
Records preload();
Id punch(Id user_id);
std::string history(Id user_id);
std::string edit_time(const std::string& value);
