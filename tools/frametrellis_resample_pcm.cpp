// SPDX-License-Identifier: GPL-3.0-or-later
// Diagnostic streaming PCM converter: raw little-endian IEEE float32, interleaved.
#include "processing/audio_stream.h"
#include <array>
#include <bit>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
using namespace ft::processing;
namespace {
static_assert(sizeof(float)==4&&std::numeric_limits<float>::is_iec559);
unsigned number(std::string_view s)
{
    unsigned result=0;auto [end,ec]=std::from_chars(s.data(),s.data()+s.size(),result);
    if(ec!=std::errc{}||end!=s.data()+s.size())throw std::invalid_argument("invalid number");
    return result;
}
void write(std::span<const float> pcm)
{
    std::vector<unsigned char> bytes(pcm.size()*4);
    for(std::size_t i=0;i<pcm.size();++i){const auto word=std::bit_cast<std::uint32_t>(pcm[i]);
        for(unsigned b=0;b<4;++b)bytes[4*i+b]=static_cast<unsigned char>(word>>(8*b));}
    if(!bytes.empty()&&!std::cout.write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size())))
        throw std::runtime_error("output write failed");
}
}
int main(int argc,char** argv)
{
    if(argc!=5){std::cerr<<"Usage: frametrellis_resample_pcm INPUT.f32le CHANNELS INPUT_RATE OUTPUT_RATE > OUTPUT.f32le\n";return 2;}
    try{
#ifdef _WIN32
        if(_setmode(_fileno(stdout),_O_BINARY)==-1)throw std::runtime_error("cannot set binary output");
#endif
        const auto channels=number(argv[2]);
        AudioResampleStream stream(channels,number(argv[3]),number(argv[4]));
        std::ifstream input(argv[1],std::ios::binary);
        if(!input)throw std::runtime_error("cannot open input");
        std::vector<unsigned char> bytes(4096*channels*4);
        std::vector<float> pcm(bytes.size()/4);
        while(true){
            input.read(reinterpret_cast<char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));
            const auto count=static_cast<std::size_t>(input.gcount());
            if(input.bad()||(!input&& !input.eof()))throw std::runtime_error("input read failure");
            if(count%(4*channels))throw std::invalid_argument("incomplete PCM frame");
            for(std::size_t i=0;i<count/4;++i){std::uint32_t word=0;
                for(unsigned b=0;b<4;++b)word|=static_cast<std::uint32_t>(bytes[4*i+b])<<(8*b);
                pcm[i]=std::bit_cast<float>(word);}
            write(stream.push(std::span<const float>(pcm).first(count/4)));
            if(input.eof())break;
        }
        write(stream.finish());std::cout.flush();
        if(!std::cout)throw std::runtime_error("output flush failed");
        std::cerr<<"input_frames="<<stream.inputFrames()<<" output_frames="<<stream.outputFrames()<<'\n';
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
