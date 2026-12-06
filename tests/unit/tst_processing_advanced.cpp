// SPDX-License-Identifier: GPL-3.0-or-later
#include "processing/hdr.h"
#include "processing/cube_lut.h"
#include "processing/motion.h"
#include "processing/viewport_snapshot.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <random>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>
using namespace ft::processing;
namespace {
void require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
void near(double a, double b, double tolerance) { require(std::abs(a-b) <= tolerance, "numeric mismatch"); }
template<class F> void rejects(F f) {
    try { f(); } catch (const std::invalid_argument&) { return; }
    throw std::runtime_error("invalid input accepted");
}
void hdr()
{
    near(pqToNits(0),0,0); near(pqToNits(1),10000,1e-7);
    near(nitsToPq(100),0.5080784215,1e-9);
    near(nitsToPq(1000),0.7518270962,1e-9);
    near(sceneToHlg(1.0/12),0.5,1e-12);
    near(hlgToScene(0.5),1.0/12,1e-12);
    near(sceneToHlg(1),1,1e-7);
    for (int i=0;i<=10000;++i) {
        const double x=i/10000.0;
        near(pqToNits(nitsToPq(10000*x)),10000*x,1e-7);
        near(hlgToScene(sceneToHlg(x)),x,1e-7);
        if (i) require(nitsToPq(10000*x)>nitsToPq(10000*(i-1)/10000.0),"PQ monotonic");
    }
    rejects([]{ (void)pqToNits(1.01); }); rejects([]{ (void)nitsToPq(-1); });
    rejects([]{ (void)sceneToHlg(std::numeric_limits<double>::quiet_NaN()); });
    rejects([]{ (void)hlgToScene(-0.1); });
}
const std::string rows="0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n1 1 1\n";
void cube()
{
    auto lut = parseCubeLut("\xef\xbb\xbf# comment\r\nTITLE \"test # title\"\r\nDOMAIN_MIN -1 0 10\nDOMAIN_MAX 1 4 20\nLUT_3D_SIZE 2\n"+rows);
    require(lut.edge()==2,"LUT edge");
    auto v=lut.sample({0,1,17.5}); near(v[0],0.5,1e-12); near(v[1],0.25,1e-12); near(v[2],0.75,1e-12);
    require(lut.sample({-5,20,10})==Rgb{0,1,0},"domain clamp");
    auto affine=parseCubeLut("LUT_3D_SIZE +2\n"+rows);
    std::mt19937 rng(10); std::uniform_real_distribution<double> dist(0,1);
    for(int i=0;i<1000;++i){Rgb in{dist(rng),dist(rng),dist(rng)}; auto out=affine.sample(in); for(int c=0;c<3;++c)near(in[c],out[c],1e-12);}
    for(const auto& s:std::vector<std::string>{"", "LUT_3D_SIZE 1\n", "LUT_3D_SIZE 130\n", "LUT_1D_SIZE 2\n", "LUT_3D_SIZE 2\n0 0 0\n", "LUT_3D_SIZE 2\n"+rows+"0 0 0\n", "LUT_3D_SIZE 2\nDOMAIN_MIN 1 0 0\n"+rows, "LUT_3D_SIZE 2\nDOMAIN_MAX inf 1 1\n"+rows, "LUT_3D_SIZE 2\nLUT_3D_SIZE 2\n"+rows, "LUT_3D_SIZE 2\n"+rows+"TITLE \"x\"\n", "LUT_3D_SIZE +-2\n", "LUT_3D_SIZE 2\nNaN 0 0\n"}) rejects([&]{(void)parseCubeLut(s);});
}
void motion()
{
    constexpr int w=72,h=60,pitch=80;
    std::vector<std::uint8_t> a(pitch*h),b(pitch*h);
    std::mt19937 rng(22);
    for(auto& v:a)v=static_cast<std::uint8_t>(rng()%256);
    auto view=[](const auto& v){return GrayView{v,w,h,pitch};};
    for(int dy=-5;dy<=5;++dy)for(int dx=-5;dx<=5;++dx){
        std::fill(b.begin(),b.end(),0);
        for(int y=0;y<h;++y)for(int x=0;x<w;++x)
            if(x+dx>=0 && x+dx<w && y+dy>=0 && y+dy<h)b[(y+dy)*pitch+x+dx]=a[y*pitch+x];
        const auto m=matchBlock(view(a),view(b),20,20,12,6);
        require(m && m->dx==dx && m->dy==dy && m->meanError==0,"translation recovery");
    }
    std::fill(b.begin(),b.end(),127);
    require(!matchBlock(view(b),view(b),20,20,12,6),"flat rejection");
    require(!matchBlock(view(a),view(b),20,20,12,6),"occlusion rejection");
    for(int y=0;y<h;++y)for(int x=0;x<w;++x)b[y*pitch+x]=static_cast<std::uint8_t>((x%2)*255);
    require(!matchBlock(view(b),view(b),20,20,12,6),"periodic ambiguity");
    const auto edge=matchBlock(view(a),view(a),0,0,12,6); require(edge && edge->dx==0 && edge->dy==0,"edge search");
    rejects([&]{(void)matchBlock({a,w,h,1},view(b),20,20,12,6);});
    rejects([&]{(void)matchBlock(view(a),view(b),-1,20,12,6);});
    rejects([&]{(void)matchBlock(view(a),view(b),20,20,12,33);});
}
struct Clip { std::string id; std::int64_t start,duration; };
struct Track { std::string id; std::vector<Clip> clips; };
struct Timeline { std::vector<Track> data; const auto& tracks() const {return data;} };
void viewport()
{
    Timeline t{{{"a",{{"a1",0,10},{"a2",15,10}}},{"b",{{"b1",5,20}}}}};
    ViewportSnapshot<std::string> snapshot(t);
    auto v=snapshot.visible(10,15); require(v.size()==1 && v[0].clipId=="b1","half-open viewport");
    t.data[0].clips[0].start=100; t.data[0].clips[0].duration=1;
    require(snapshot.visible(0,1).size()==1,"snapshot ownership");
    ViewportSnapshot<std::string> updated(t); require(updated.visible(0,1).empty(),"rebuild after edit");
    require(snapshot.visible(5,5).empty(),"empty viewport");
    t.data[0].clips[0].duration=std::numeric_limits<std::int64_t>::max();
    rejects([&]{(void)ViewportSnapshot<std::string>(t);});
    Timeline large; std::mt19937 rng(23);
    std::vector<ViewportClip<std::string>> all;
    for(std::size_t i=0;i<12;++i){Track track{std::to_string(i),{}};std::int64_t start=0;
        for(std::size_t j=0;j<800;++j){start+=rng()%10;const std::int64_t len=1+rng()%20;
            auto id=track.id+":"+std::to_string(j);track.clips.push_back({id,start,len});all.push_back({track.id,id,i,j,start,start+len});start+=len;}
        large.data.push_back(std::move(track));}
    ViewportSnapshot<std::string> index(large);
    for(int q=0;q<1000;++q){std::int64_t start=rng()%12000,end=start+1+rng()%100;
        std::vector<ViewportClip<std::string>> expected;
        for(const auto& c:all)if(c.start<end && c.end>start)expected.push_back(c);
        std::sort(expected.begin(),expected.end(),[](const auto& a,const auto& b){return std::tie(a.start,a.end,a.trackOrder,a.clipOrder)<std::tie(b.start,b.end,b.trackOrder,b.clipOrder);});
        require(index.visible(start,end)==expected,"viewport reference equality");}
}
}
int main(){try{hdr();std::cout<<"HDR passed\n";cube();std::cout<<"Cube passed\n";motion();std::cout<<"Motion passed\n";viewport();std::cout<<"Viewport passed\n";}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
