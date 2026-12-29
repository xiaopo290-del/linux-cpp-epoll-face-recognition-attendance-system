#include "vision.hpp"
#include <dlib/dnn.h>
#include <dlib/image_processing/frontal_face_detector.h>
#include <dlib/image_processing.h>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <mutex>
#include <cmath>
#include <filesystem>
#include <cstdlib>
#include <cstdint>
#include <cstring>

namespace {
using namespace dlib;
#include "resnet.inc"
shape_predictor predictor;

anet_type load_resnet() {
    anet_type net;
    dlib::deserialize(model_path("resnet.dat")) >> net;
    return net;
}

anet_type& shared_net() {
    static anet_type net=load_resnet();
    return net;
}
}

std::string model_path(const char* filename) {
    namespace fs=std::filesystem;
    if(auto dir=std::getenv("FACE_MODELS")) return (fs::path(dir)/filename).string();
    auto exe=fs::read_symlink("/proc/self/exe");
    return (exe.parent_path().parent_path()/"models"/filename).string();
}

bool is_serial_net_mode() {
    static const bool serial=[] {
        const char* value=std::getenv("FACE_SERIAL_NET");
        return value && std::strcmp(value,"1")==0;
    }();
    return serial;
}

static void check_header(const std::vector<unsigned char>& b) {
    auto check=[](uint64_t w,uint64_t h){
        if(!w || !h || w>8192 || h>8192 || w*h>16000000)
            throw std::runtime_error("image dimensions exceed limit (8192 per side, 16M pixels)");
    };
    auto u16=[&](size_t p){return (unsigned(b[p])<<8)|b[p+1];};
    if(b.size()>=33 && !std::memcmp(b.data(),"\x89PNG\r\n\x1a\n",8) &&
       u16(8)==0 && u16(10)==13 && !std::memcmp(&b[12],"IHDR",4)) {
        check((u16(16)<<16)|u16(18),(u16(20)<<16)|u16(22));
        return;
    }
    if(b.size()>4 && u16(0)==0xffd8){
        size_t p=2;
        while(p<b.size() && b[p]==0xff){
            while(p<b.size() && b[p]==0xff) ++p;
            if(p==b.size()) break;
            unsigned marker=b[p++];
            if(marker==0xda || marker==0xd9 || p+2>b.size()) break;
            unsigned size=u16(p);
            if(size<2 || size>b.size()-p) break;
            if(marker>=0xc0 && marker<=0xcf && marker!=0xc4 && marker!=0xc8 && marker!=0xcc){
                if(size<8) break;
                check(u16(p+5),u16(p+3));
                return;
            }
            p+=size;
        }
    }
    throw std::runtime_error("image decode failed; use JPEG or PNG");
}

void load_models() {
    cv::setNumThreads(0);
    dlib::deserialize(model_path("shape.dat")) >> predictor;
    if(is_serial_net_mode()) {
        (void)shared_net();
    } else {
        // Validate model files at startup; worker threads load thread-local instances lazily.
        (void)load_resnet();
    }
}

Feature extract(const std::vector<unsigned char>& bytes) {
    check_header(bytes);
    cv::Mat rgb=cv::imdecode(bytes,cv::IMREAD_COLOR);
    if(rgb.empty()) throw std::runtime_error("image decode failed");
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
    if(faces.size()!=1) throw FaceCountError(faces.size());
    auto shape=predictor(img,faces.front());
    if(shape.num_parts()!=68) throw std::runtime_error("68-point shape model required");
    Feature out;
    for(int i=0;i<68;i++){
        out.points[2*i]=shape.part(i).x();
        out.points[2*i+1]=shape.part(i).y();
    }
    dlib::matrix<dlib::rgb_pixel> chip;
    dlib::extract_image_chip(img,dlib::get_face_chip_details(shape,150,0.25),chip);
    auto infer=[&](anet_type& net) {
        const auto& v=net(chip);
        for(int i=0;i<128;i++) out.embedding[i]=v(i);
    };
    if(is_serial_net_mode()) {
        static std::mutex serial_mutex;
        std::lock_guard<std::mutex> guard(serial_mutex);
        infer(shared_net());
    } else {
        thread_local anet_type net=load_resnet();
        infer(net);
    }
    return out;
}

float euclidean128(const Embedding& a,const Embedding& b) {
    double sum=0;
    for(size_t i=0;i<a.size();++i){double d=a[i]-b[i];sum+=d*d;}
    return static_cast<float>(std::sqrt(sum));
}
float euclidean128(const Feature& a,const Feature& b){return euclidean128(a.embedding,b.embedding);}
static float cosine_n(const float* p,const float* q,int n){
    double dot=0,aa=0,bb=0;
    for(int i=0;i<n;i++) {
        dot+=p[i]*q[i]; aa+=p[i]*p[i]; bb+=q[i]*q[i];
    }
    if(aa*bb<=0) throw std::runtime_error("invalid feature vector");
    return dot/std::sqrt(aa*bb);
}
float cosine128(const Embedding& a,const Embedding& b){return cosine_n(a.data(),b.data(),128);}
float cosine(const Feature& a,const Feature& b,bool landmarks){
    return landmarks?cosine_n(a.points.data(),b.points.data(),136):cosine128(a.embedding,b.embedding);
}
