#include "vision.hpp"
#include <dlib/dnn.h>
#include <dlib/image_io.h>
#include <dlib/image_processing/frontal_face_detector.h>
#include <iostream>
#include <cmath>
using namespace dlib;
#include "../include/resnet.inc"
static std::vector<float> encode5(const char* path,shape_predictor& sp,anet_type& net){matrix<rgb_pixel> img;load_image(img,path);auto faces=get_frontal_face_detector()(img);if(faces.size()!=1)throw std::runtime_error("face count");auto sh=sp(img,faces[0]);matrix<rgb_pixel> chip;extract_image_chip(img,get_face_chip_details(sh,150,0.25),chip);auto v=net(chip);std::vector<float> out(128);for(int i=0;i<128;i++)out[i]=v(i);return out;}
int main(int ac,char**av){if(ac!=4)return 2;shape_predictor sp;deserialize(av[3])>>sp;anet_type net;deserialize(model_path("resnet.dat"))>>net;auto a=encode5(av[1],sp,net);auto b=encode5(av[2],sp,net);double dot=0,aa=0,bb=0,dsq=0;for(int i=0;i<128;i++){double delta=double(a[i])-b[i];dsq+=delta*delta;dot+=a[i]*b[i];aa+=a[i]*a[i];bb+=b[i]*b[i];}double c=dot/std::sqrt(aa*bb);std::cout<<"cosine="<<c<<" euclidean="<<std::sqrt(dsq)<<"\n";}
