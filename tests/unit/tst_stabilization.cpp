// SPDX-License-Identifier: GPL-3.0-or-later
#include "processing/stabilization.h"
#include "processing/warp.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <random>
#include <stdexcept>
using namespace ft::processing;
namespace {
void require(bool ok,const char* m){if(!ok)throw std::runtime_error(m);}
void near(double a,double b,double eps=1e-8){require(std::abs(a-b)<=eps,"numeric mismatch");}
template<class F> void rejects(F f){try{f();}catch(const std::invalid_argument&){return;}throw std::runtime_error("invalid input accepted");}
void model()
{
    std::mt19937 rng(102); std::uniform_real_distribution<double> pos(-1000,1000),noise(-0.2,0.2);
    for(int trial=0;trial<80;++trial){
        const double angle=(trial-40)*0.004,scale=0.9+0.003*trial;
        Similarity truth{scale*std::cos(angle),scale*std::sin(angle),{20.0-trial,-10.0+trial}};
        std::vector<Correspondence> points;
        for(int i=0;i<90;++i){Point2 p{pos(rng),pos(rng)};auto q=truth.map(p);
            if(i<60){q.x+=noise(rng);q.y+=noise(rng);}else q={pos(rng),pos(rng)};
            points.push_back({p,q});}
        std::shuffle(points.begin(),points.end(),rng);
        const auto fit=fitSimilarity(points);require(fit && fit->inliers==60,"robust consensus");
        near(fit->transform.a,truth.a,0.0002);near(fit->transform.b,truth.b,0.0002);
        near(fit->transform.translation.x,truth.translation.x,0.07);
        near(fit->transform.translation.y,truth.translation.y,0.07);
        require(fit->rmsError<0.3,"fit residual");
        auto p=truth.inverse().map(truth.map({300,-200}));near(p.x,300);near(p.y,-200);
        auto repeat=fitSimilarity(points);require(repeat && repeat->transform.a==fit->transform.a,"deterministic fit");
    }
    std::vector<Correspondence> identical(10,{{0,0},{5,5}});
    require(!fitSimilarity(identical),"degenerate geometry");
    std::vector<Correspondence> mismatch;
    for(int i=0;i<20;++i)mismatch.push_back({{pos(rng),pos(rng)},{pos(rng),pos(rng)}});
    require(!fitSimilarity(mismatch),"reject incoherent motion");
    identical[0].source.x=std::numeric_limits<double>::quiet_NaN();rejects([&]{(void)fitSimilarity(identical);});
    rejects([]{(void)Similarity{0,0,{}}.inverse();});
    rejects([]{FitOptions o;o.trials=0;(void)fitSimilarity({},o);});
}
void tracking()
{
    constexpr int w=192,h=144,stride=208;
    std::vector<std::uint8_t> a(stride*h),b(stride*h);
    std::mt19937 rng(33);for(auto& v:a)v=static_cast<std::uint8_t>(rng()%256);
    auto view=[](const auto& v){return GrayView{v,w,h,stride};};
    for(int dx=-8;dx<=8;dx+=4)for(int dy=-8;dy<=8;dy+=4){
        std::fill(b.begin(),b.end(),0);
        for(int y=0;y<h;++y)for(int x=0;x<w;++x)
            if(x+dx>=0&&x+dx<w&&y+dy>=0&&y+dy<h)b[(y+dy)*stride+x+dx]=a[y*stride+x];
        // Simulate a large moving foreground/occlusion.
        for(int y=20;y<75;++y)for(int x=15;x<70;++x)b[y*stride+x]=static_cast<std::uint8_t>(rng()%256);
        GridOptions o;o.spacing=20;o.radius=9;o.maxPoints=100;
        auto points=trackGrid(view(a),view(b),o);require(points.size()>=15 && points.size()<=100,"grid coverage");
        auto f=fitSimilarity(points);require(f.has_value(),"global motion");
        near(f->transform.translation.x,dx);near(f->transform.translation.y,dy);
        near(f->transform.a,1);near(f->transform.b,0);
    }
    std::fill(b.begin(),b.end(),0);require(trackGrid(view(a),view(b)).empty(),"occlusion rejection");
    GridOptions o;o.maxPoints=1;require(trackGrid(view(a),view(a),o).size()<=1,"grid cap");
    rejects([&]{(void)trackGrid({a,w,h,1},view(b));});
}
void subpixelTracking()
{
    constexpr int w=160,h=128,stride=168;
    std::vector<std::uint8_t> a(stride*h),b(stride*h);
    // Analytic continuous texture gives an independent fractional ground truth,
    // rather than generating the target with the matcher's own interpolator.
    auto texture=[](double x,double y){
        return 128+28*std::sin(0.38*x+0.11*y)+27*std::cos(0.16*x-0.43*y)
            +24*std::sin(0.49*x-0.29*y)+18*std::cos(0.31*x+0.51*y);};
    auto make=[&](auto& frame,double dx,double dy){
        for(int y=0;y<h;++y)for(int x=0;x<w;++x)
            frame[y*stride+x]=static_cast<std::uint8_t>(std::lround(texture(x-dx,y-dy)));};
    make(a,0,0);
    const auto view=[](const auto& f){return GrayView{f,w,h,stride};};
    double sumInteger=0,sumFractional=0,maxFractional=0;int count=0;
    for(double dx:{-3.75,-1.35,0.20,1.65,3.40})for(double dy:{-2.65,-0.30,0.25,2.40}){
        make(b,dx,dy);
        for(int y:{24,55,85})for(int x:{24,61,95}){
            const auto coarse=matchBlock(view(a),view(b),x,y,20,5,0.02,0.0,0.15);
            const auto refined=matchBlockSubpixel(view(a),view(b),x,y,20,5);
            require(coarse&&refined,"fractional match missing");
            const double c=std::hypot(coarse->dx-dx,coarse->dy-dy),r=std::hypot(refined->dx-dx,refined->dy-dy);
            sumInteger+=c*c;sumFractional+=r*r;maxFractional=std::max(maxFractional,r);++count;
        }
        GridOptions o;o.block=20;o.radius=5;o.spacing=24;o.maxPoints=32;o.subpixel=true;
        const auto points=trackGrid(view(a),view(b),o);
        const auto fit=fitSimilarity(points);
        require(fit.has_value(),"fractional grid consensus");
        near(fit->transform.translation.x,dx,0.18);near(fit->transform.translation.y,dy,0.18);
    }
    require(sumFractional<sumInteger*0.1&&maxFractional<0.20,"subpixel precision");
    std::cout<<count<<" fractional block matches; RMS integer="<<std::sqrt(sumInteger/count)
             <<" fractional="<<std::sqrt(sumFractional/count)<<" max="<<maxFractional<<" pixels\n";
    std::fill(b.begin(),b.end(),100);require(!matchBlockSubpixel(view(b),view(a),20,20,12,5),"flat block rejection");
    rejects([&]{(void)matchBlockSubpixel(view(a),view(b),20,20,12,33);});
    // Boundary pixel interpolation must not access stride padding or past the final row.
    make(b,0,0);auto edge=matchBlockSubpixel(view(a),view(b),w-20,h-20,20,5);
    require(edge&&edge->dx==0&&edge->dy==0,"edge identity");
}
void cropGeometry()
{
    const Point2 center{319.5,179.5};
    const std::vector<Similarity> translation{{1,0,{20,0}}};
    const auto exact=safeStabilizationZoom(translation,640,360);
    require(exact.has_value(),"translation crop");near(*exact,319.5/(319.5-20));
    std::mt19937 rng(67);std::uniform_real_distribution<double> angle(-0.15,0.15),move(-30,30),scale(0.9,1.1);
    int verified=0;
    for(int trial=0;trial<100;++trial){
        std::vector<Similarity> corrections;
        for(int i=0;i<12;++i){
            const double a=angle(rng),k=scale(rng);Similarity transform{k*std::cos(a),k*std::sin(a),{}};
            auto q=transform.map(center);transform.translation={center.x-q.x+move(rng),center.y-q.y+move(rng)};
            corrections.push_back(transform);
        }
        auto z=safeStabilizationZoom(corrections,640,360);
        require(z&&*z>=1&&*z<=2,"finite crop");
        auto valid=[&](double zoom){
            for(const auto& t:corrections){auto inverse=t.then(centeredZoom(zoom,center)).inverse();
                for(Point2 corner: {Point2{0,0},Point2{639,0},Point2{0,359},Point2{639,359}}){
                    auto p=inverse.map(corner);
                    if(p.x< -1e-8||p.x>639+1e-8||p.y< -1e-8||p.y>359+1e-8)return false;
                }}return true;};
        require(valid(*z),"all source corners covered");
        if(*z>1.000001)require(!valid(*z-1e-6),"minimal centered zoom");
        verified+=static_cast<int>(corrections.size())*4;
    }
    require(!safeStabilizationZoom(translation,640,360,1.01),"zoom cap");
    const std::vector<Similarity> outside{{1,0,{700,0}}};
    require(!safeStabilizationZoom(outside,640,360),"outside center");
    rejects([]{(void)safeStabilizationZoom({},0,360);});
    rejects([&]{(void)centeredZoom(0,center);});
    std::cout<<verified<<" randomized crop corner constraints verified\n";
}
void smoothing()
{
    std::vector<std::optional<Point2>> d(1000);std::mt19937 rng(44);
    for(std::size_t i=1;i<d.size();++i)if(i%71)d[i]=Point2{static_cast<double>(static_cast<int>(rng()%21)-10),static_cast<double>(static_cast<int>(rng()%21)-10)};
    for(std::size_t r:{0u,1u,6u,1000u}){
        auto result=translationCorrections(d,r);
        std::vector<Point2> path(d.size());std::size_t lo=0;
        while(lo<d.size()){
            std::size_t hi=lo+1;while(hi<d.size()&&d[hi]){path[hi]={path[hi-1].x+d[hi]->x,path[hi-1].y+d[hi]->y};++hi;}
            for(std::size_t i=lo;i<hi;++i){const auto a=i-lo>r?i-r:lo,b=std::min(hi,i+r+1);Point2 avg{};
                for(std::size_t j=a;j<b;++j){avg.x+=path[j].x;avg.y+=path[j].y;}
                near(result[i].x,avg.x/(b-a)-path[i].x);near(result[i].y,avg.y/(b-a)-path[i].y);}
            lo=hi;
        }
    }
    std::vector<std::optional<Point2>> jitter{std::nullopt,Point2{4,0},Point2{-4,0},Point2{4,0},std::nullopt,Point2{100,0}};
    auto c=translationCorrections(jitter,1);near(c[1].x,-8.0/3);near(c[2].x,8.0/3);near(c[4].x,50);
    rejects([&]{(void)translationCorrections(jitter,1001);});
    rejects([]{std::vector<std::optional<Point2>> bad{Point2{1,1}};(void)translationCorrections(bad,1);});
}
void similarityPath()
{
    const Point2 pivot{100,70};
    auto make=[&](double angle,double logScale,Point2 center){
        const double scale=std::exp(logScale);Similarity s{scale*std::cos(angle),scale*std::sin(angle),{}};
        auto q=s.map(pivot);s.translation={center.x-q.x,center.y-q.y};return s;};
    std::vector<std::optional<Similarity>> deltas(100);
    std::vector<Similarity> paths(100);
    // Unwrapped angle crosses pi; positive and negative scale jitter surrounds a slow zoom.
    std::vector<double> angles(100),logs(100);std::vector<Point2> centers(100);
    for(std::size_t i=0;i<deltas.size();++i){
        const auto local=i%50;const double sign=local%2?1.0:-1.0;
        angles[i]=local?0.09*local+sign*0.01:0;
        logs[i]=local?0.002*local+sign*0.015:0;
        centers[i]=local?Point2{pivot.x+local*0.3+sign*3,pivot.y-local*0.2-sign*2}:pivot;
        paths[i]=make(angles[i],logs[i],centers[i]);
        if(local)deltas[i]=paths[i-1].inverse().then(paths[i]);
    }
    for(std::size_t r:{0u,1u,4u,1000u}){
        auto correction=similarityCorrections(deltas,r,pivot);
        for(std::size_t i=0;i<deltas.size();++i){
            const auto start=i/50*50,end=start+50,lo=i-start>r?i-r:start,hi=std::min(end,i+r+1);
            double angle=0,log=0;Point2 center{};
            for(std::size_t j=lo;j<hi;++j){angle+=angles[j];log+=logs[j];center.x+=centers[j].x;center.y+=centers[j].y;}
            const double count=hi-lo;auto smooth=make(angle/count,log/count,{center.x/count,center.y/count});
            for(Point2 p: {Point2{0,0},pivot,Point2{190,130}}){auto a=correction[i].map(paths[i].map(p)),b=smooth.map(p);near(a.x,b.x,1e-6);near(a.y,b.y,1e-6);}
        }
    }
    std::vector<std::optional<Similarity>> bad{std::nullopt,Similarity{0,0,{}}};
    rejects([&]{(void)similarityCorrections(bad,1,pivot);});
    bad.resize(20,Similarity{2,0,{}});bad[1]=Similarity{2,0,{}};
    rejects([&]{(void)similarityCorrections(bad,1,pivot);});
}
void warp()
{
    const LinearPixel red{1,0,0,1},blue{0,0,2,1},zero{};
    std::vector<LinearPixel> src{red,blue,zero,blue,red,zero};
    LinearImageView v{src,2,2,3};
    auto id=warpLinear(v,2,2,{});require(id==std::vector<LinearPixel>{red,blue,blue,red},"identity stride");
    auto t=warpLinear(v,3,2,{1,0,{1,0}});require(t[0]==zero&&t[1]==red&&t[2]==blue,"translation");
    auto half=warpLinear(v,2,2,{1,0,{0.5,0}});near(half[0][0],0.5);near(half[0][3],0.5);near(half[1][0],0.5);near(half[1][2],1);
    auto clamp=warpLinear(v,2,2,{1,0,{0.5,0}},{BorderMode::Clamp,1});require(clamp[0]==red,"clamp border");
    auto rot=warpLinear(v,2,2,{0,1,{1,0}});require(rot==std::vector<LinearPixel>{blue,red,red,blue},"quarter turn");
    std::mt19937 rng(55);std::vector<LinearPixel> pixels(129*73);
    for(auto& p:pixels)p={static_cast<float>(rng()%100)/80,-0.1f,2,1};
    LinearImageView f{pixels,129,73,129};Similarity s{0.94,0.1,{5,8}};
    auto single=warpLinear(f,180,100,s);for(unsigned n:{2u,3u,8u,32u})
        require(single==warpLinear(f,180,100,s,{BorderMode::Transparent,n}),"parallel deterministic");
    rejects([&]{(void)warpLinear(f,0,1,s);});rejects([&]{(void)warpLinear(f,32768,32768,s);});
    rejects([&]{(void)warpLinear(f,2,2,s,{BorderMode::Clamp,33});});
    pixels[1][3]=0;rejects([&]{(void)warpLinear(f,2,2,s);});
}
}
int main(){try{model();std::cout<<"80 noisy similarity fits passed\n";tracking();std::cout<<"25 occluded frame translations passed\n";subpixelTracking();cropGeometry();smoothing();std::cout<<"4000 smoothing oracle comparisons passed\n";similarityPath();std::cout<<"1200 similarity path point comparisons passed\n";warp();std::cout<<"warp and parallel parity passed\n";}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
