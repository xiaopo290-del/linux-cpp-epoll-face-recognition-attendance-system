#pragma once
#include <array>
#include <string>
#include <vector>
struct Feature {
    std::array<float,136> points{};
    std::array<float,128> embedding{};
};
void load_models();
Feature extract(const std::vector<unsigned char>& bytes);
float cosine(const Feature& a, const Feature& b, bool landmarks);
float euclidean128(const Feature& a, const Feature& b);
