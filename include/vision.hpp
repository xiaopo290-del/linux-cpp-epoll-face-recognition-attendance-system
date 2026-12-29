#pragma once
#include <array>
#include <string>
#include <vector>
#include <stdexcept>
struct FaceCountError : std::runtime_error {
    size_t count;
    explicit FaceCountError(size_t n):std::runtime_error("upload an image with exactly one frontal face"),count(n){}
};
using Embedding=std::array<float,128>;
struct Feature {
    std::array<float,136> points{};
    Embedding embedding{};
};
std::string model_path(const char* filename);
void load_models();
bool is_serial_net_mode();
float euclidean128(const Embedding& a,const Embedding& b);
float cosine128(const Embedding& a,const Embedding& b);
Feature extract(const std::vector<unsigned char>& bytes);
float cosine(const Feature& a, const Feature& b, bool landmarks);
float euclidean128(const Feature& a, const Feature& b);
