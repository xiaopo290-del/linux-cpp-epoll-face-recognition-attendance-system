#include "vision.hpp"
#include <dlib/dnn.h>
#include <dlib/image_processing/frontal_face_detector.h>
#include <dlib/image_processing.h>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <mutex>
#include <cmath>

namespace {
using namespace dlib;
// 网络层来自 dlib 官方公共领域示例 dnn_face_recognition_ex.cpp
#include "resnet.inc"
shape_predictor predictor;
anet_type net;
std::mutex net_lock;
}

void load_models() {
    dlib::deserialize("models/shape.dat") >> predictor;
    dlib::deserialize("models/resnet.dat") >> net;
}

Feature extract(const std::vector<unsigned char>& bytes) {
    cv::Mat rgb=cv::imdecode(bytes,cv::IMREAD_COLOR);
    if(rgb.empty()) throw std::runtime_error("图片解码失败");
    double scale=900.0/std::max(rgb.cols,rgb.rows);
    if(scale<1) cv::resize(rgb,rgb,{},scale,scale,cv::INTER_AREA);
    cv::Mat gray;
    cv::cvtColor(rgb,gray,cv::COLOR_BGR2GRAY);
    cv::equalizeHist(gray,gray);
    cv::cvtColor(rgb,rgb,cv::COLOR_BGR2RGB);
    dlib::array2d<unsigned char> mono(rgb.rows,rgb.cols);
    dlib::matrix<dlib::rgb_pixel> img(rgb.rows,rgb.cols);
    for(int y=0;y<rgb.rows;y++) for(int x=0;x<rgb.cols;x++) {
        mono[y][x]=gray.at<unsigned char>(y,x);
        auto c=rgb.at<cv::Vec3b>(y,x);
        img(y,x)=dlib::rgb_pixel(c[0],c[1],c[2]);
    }
    thread_local auto detector=dlib::get_frontal_face_detector();
    auto faces=detector(mono);
    if(faces.size()!=1) throw std::runtime_error("请上传恰好一张清晰正脸");
    auto shape=predictor(img,faces.front());
    if(shape.num_parts()!=68) throw std::runtime_error("需要 68 点模型");
    Feature out;
    for(int i=0;i<68;i++){
        out.points[2*i]=shape.part(i).x();
        out.points[2*i+1]=shape.part(i).y();
    }
    dlib::matrix<dlib::rgb_pixel> chip;
    dlib::extract_image_chip(img,dlib::get_face_chip_details(shape,150,0.25),chip);
    // net 会复用内部缓冲区。解码和检测并行，推理阶段加锁。
    std::lock_guard<std::mutex> guard(net_lock);
    auto v=net(chip);
    for(int i=0;i<128;i++) out.embedding[i]=v(i);
    return out;
}

float euclidean128(const Feature& a,const Feature& b) { double sum=0; for(size_t i=0;i<a.embedding.size();i++){double d=a.embedding[i]-b.embedding[i];sum+=d*d;} return static_cast<float>(std::sqrt(sum)); }

float cosine(const Feature& a,const Feature& b,bool landmarks) {
    const float* p=landmarks?a.points.data():a.embedding.data();
    const float* q=landmarks?b.points.data():b.embedding.data();
    double dot=0,aa=0,bb=0;
    for(int i=0;i<(landmarks?136:128);i++) {
        dot+=p[i]*q[i]; aa+=p[i]*p[i]; bb+=q[i]*q[i];
    }
    if(aa*bb<=0) throw std::runtime_error("无效特征");
    return dot/std::sqrt(aa*bb);
}
