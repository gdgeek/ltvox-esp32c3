// StormCoast addition. Link with the portable renderer and the bundled models.
#include "live8.h"
#include "lt_control.h"
#include "tri_voice.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

extern "C" const uint8_t ch8_acoustic[], ch8_acoustic_end[], ch8_vocoder[], ch8_vocoder_end[],
                         ch8_lex[], ch8_lex_end[];
static const Ch8Voice voice={
    ch8_acoustic,size_t(ch8_acoustic_end-ch8_acoustic),
    ch8_vocoder,size_t(ch8_vocoder_end-ch8_vocoder),
    ch8_lex,size_t(ch8_lex_end-ch8_lex)
};

struct Capture {
    std::vector<int16_t> pcm;
    std::vector<size_t> ends;
    std::vector<uint64_t> samples;
};
static int audio(void* user,const int16_t* pcm,int count){
    auto& c=*static_cast<Capture*>(user);
    c.pcm.insert(c.pcm.end(),pcm,pcm+count);
    return 0;
}
static void mark(void* user,size_t end,uint64_t samples){
    auto& c=*static_cast<Capture*>(user);
    assert(end && (c.ends.empty() || end>c.ends.back()));
    assert(samples && samples%200==0 && samples<=c.pcm.size());
    assert(c.samples.empty() || samples>c.samples.back());
    c.ends.push_back(end);
    c.samples.push_back(samples);
}
static Capture verify(const char* text){
    std::vector<uint64_t> scratch((ch8_voice_bytes()+7)/8);
    Capture original,timed;
    Ch8Utterance stats{};
    lt_ctrl_begin(1);
    int rc=ch8_say_utf8(&voice,text,strlen(text),1,scratch.data(),scratch.size()*8,
                        audio,&original,nullptr);
    assert(!rc);
    lt_ctrl_begin(1);
    rc=ch8_say_utf8_progress(&voice,text,strlen(text),1,scratch.data(),scratch.size()*8,
                              audio,&timed,&stats,mark);
    assert(!rc && timed.pcm==original.pcm && stats.samples==timed.pcm.size());
    assert(!timed.ends.empty() && timed.ends.back()==strlen(text));
    printf("%s",text);
    for(size_t i=0;i<timed.ends.size();i++)printf(" %zu@%llu",timed.ends[i],(unsigned long long)timed.samples[i]);
    puts("");
    return timed;
}

int main(){
    for(int speaker=1;speaker<=3;speaker++){
        assert(!ch8_voice_select(speaker));
        auto line=verify("海风，停了。");
        assert((line.ends==std::vector<size_t>{3,6,9,12,15,18}));
        assert(line.samples.back()==line.pcm.size());
        if(speaker==2){
            assert((line.samples==std::vector<uint64_t>{4400,9600,12800,15800,18600,21000}));
            auto preview=verify("一道闪电照亮了海面，远处的灯塔又亮了。");
            assert(preview.ends.size()==19 && preview.ends[9]==30);
            assert(preview.samples[8]==26800 && preview.samples[9]==30200 && preview.samples[10]==32800);
            auto dots=verify("花儿……  开了。");
            assert((dots.ends==std::vector<size_t>{6,12,17,20,23}));
            auto space=verify("海 风");
            assert((space.ends==std::vector<size_t>{3,7}));
            auto list=verify("海风、星光，浪花。");
            assert((list.ends==std::vector<size_t>{3,6,9,12,15,18,21,24,27}));
        }
        auto bare=verify("听海");
        assert((bare.ends==std::vector<size_t>{3,6}));
        assert(bare.samples.back()<bare.pcm.size());
        auto compound=verify("花儿开了。");
        assert((compound.ends==std::vector<size_t>{6,9,12,15}));
        auto mixed=verify("3瓶药水。\n去海边。");
        assert((mixed.ends==std::vector<size_t>{14,17,20,23,26}));
        auto bilingual=verify("你好，world。");
        assert(bilingual.ends.size()==1 && bilingual.samples[0]==bilingual.pcm.size());
    }
    // Each character here is three UTF-8 bytes. Check every Han character
    // individually, including the first syllable following a chunk boundary.
    for(auto text:{
        "你立在高高的海崖上，脚下是波涛翻涌的大海。灰绿的矮草被风雨压得紧贴泥土。",
        "你沿着石阶走到海崖下的旧码头看见一艘系着蓝色缆绳的小船正在暗流里绕着木桩缓缓打转而船尾还亮着一盏灯",
        "海风忽然停了。你沿着石阶走到海崖下的旧码头，船尾还亮着一盏灯。"
        "灰绿的矮草被风雨压得紧贴泥土，远处隐约传来一阵钟声。"
        "你翻开一本被海水打湿的航海日志，最后一页只写着两行字。"
        "潮水退到第三块礁石的时候，沿着灯塔的影子向北走。听见钟声就停下，千万别回头。"
    }){
        auto c=verify(text);
        size_t i=0;
        for(size_t offset=0;offset<strlen(text);offset+=3){
            bool punctuation=!strncmp(text+offset,"，",3) || !strncmp(text+offset,"。",3);
            if(i<c.ends.size() && c.ends[i]==offset+3)++i;
            else assert(punctuation);
        }
        assert(i==c.ends.size());
    }
    std::vector<uint64_t> scratch((ch8_voice_bytes()+7)/8);
    Capture cancelled;
    const char* text="风起了。";
    int rc=ch8_say_utf8_progress(&voice,text,strlen(text),1,scratch.data(),scratch.size()*8,
                                 [](void*,const int16_t*,int){return 1;},&cancelled,nullptr,mark);
    assert(rc==-15 && cancelled.ends.empty());
    puts("Reading progress PASS");
}
