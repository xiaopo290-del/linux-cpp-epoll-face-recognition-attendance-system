#include "vision.hpp"
#include <fstream>
#include <iostream>
Feature read_image(const char* file) {
    std::ifstream in(file,std::ios::binary);
    if(!in) throw std::runtime_error("failed to read image file");
    return extract(std::vector<unsigned char>(std::istreambuf_iterator<char>(in),{}));
}
int main(int argc,char** argv) try {
    if(argc!=3) throw std::runtime_error("usage: face_extract <image1> <image2>");
    load_models(); auto a=read_image(argv[1]), b=read_image(argv[2]);
    std::cout<<"cosine136="<<cosine(a,b,true)
             <<" cosine128="<<cosine(a,b,false)
             <<" euclidean128="<<euclidean128(a,b)<<std::endl;
    std::cout<<(euclidean128(a,b)<=0.6f?"dlib_threshold_match":"dlib_threshold_reject")<<std::endl;
} catch(const std::exception& e) { std::cerr<<e.what()<<std::endl; return 1; }
