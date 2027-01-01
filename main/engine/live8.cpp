#define LT_CONTROL_IMPLEMENTATION
#include "lt_control.h"
#undef LT_CONTROL_IMPLEMENTATION
#include "live8.h"
#ifdef CH8_C3_STAGED
#include "c3_arena.h"
#endif
// StormCoast addition. Internal bridge to the completed portable decoder.
// Replace Han and pause markers with their exclusive frame ends, zero for a
// character joined to the next one. Never publish a partial alignment.
#ifndef CH8_C3_STAGED
bool ch8_han_frames(void* arena,int samples,uint16_t* marks,int count);
#endif
namespace {
using Byte=unsigned char;
static bool token(unsigned c){
    return (c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||
        c=='_'||c=='-'||c=='\''||c=='+'||c=='.';
}
static bool letter(unsigned c){return (c>='A'&&c<='Z')||(c>='a'&&c<='z');}
static bool space(unsigned c){return c==' '||c=='\r'||c=='\n'||c=='\t'||c==0x3000;}
static int min2(int a,int b){return a<b?a:b;}
// Only scan one bounded span. We do not need the remaining paragraph in a new buffer.
struct Chunk {
    static void* operator new(size_t,void* dst)noexcept{return dst;}
    uint16_t cp[144],end[144];int count;bool missing;
    int scan(const char* data,size_t n){
        const Byte* t=(const Byte*)data;
        size_t i=0;count=0;bool zh=false,en=false;
        while(i<n&&count<143){
            unsigned v=t[i++];
            if(v>=128){
                if(v<194||v>244)return -2;
                int len=v<224?1:v<240?2:3;
                v&=unsigned(127>>(len+1));
                if(n-i<size_t(len))return -2;
                for(int j=0;j<len;j++){
                    unsigned low=t[i++];if((low&192)!=128)return -2;
                    v=(v<<6)|(low&63);
                }
                if((len==2&&v<2048)||(len==3&&v<65536)||(v>=0xd800&&v<=0xdfff)||v>0x10ffff)return -2;
            }
            if(!v)return -2;
            if(v>=0xff01&&v<=0xff5e)v-=0xfee0;
            zh|=v>=0x4e00&&v<=0x9fff;
            en|=letter(v);
            cp[count]=uint16_t(v<65536?v:65535);
            end[count++]=uint16_t(i);
            if(v==10||v==13)break;
        }
        missing=i<n&&(count>0&&cp[count-1]!=10&&cp[count-1]!=13);
        return (zh||!en)?78:142;
    }
    int cut(int cap)const{
        if(count<=cap&&!missing)return count;
        int n=min2(cap,count),strong=0,soft=0;
        for(int i=0;i<n;i++){
            unsigned v=cp[i];
            if(v==0x3002||v=='!'||v=='?'||v==';'||v==10||v==13||
                (v=='.'&&i>1&&i+1<count&&space(cp[i+1])&&!(cp[i-1]>='A'&&cp[i-1]<='Z')))strong=i+1;
            if(v==','||v==0x3001||(v==':'&&(i+1==count||cp[i+1]<'0'||cp[i+1]>'9')))soft=i+1;
        }
        if(strong)return strong;
        if(soft>n/4)n=soft;
        if(n<count&&token(cp[n-1])&&token(cp[n])){
            int j=n;while(j&&token(cp[j-1]))j--;
            if(j)n=j;
        }
        return n;
    }
#ifndef CH8_C3_STAGED
    // StormCoast addition. The scanner already knows the exact UTF-8 ends.
    // Reuse its storage only after this chunk has been rendered successfully.
    void report(int n,void* arena,int samples,int parts,const Ch8Utterance& base,
                Ch8ProgressSink progress,void* user){
        size_t length=end[n-1];
        int marks=0;
        for(int i=0;i<n;i++){
            unsigned c=cp[i];
            // Number and unit expansion or language mixing can change the
            // correspondence between source characters and model tokens.
            if(letter(c)||(c>='0'&&c<='9')||c==0xb0||c==0x2103||c==0x2109){
                marks=0;
                break;
            }
            if(c>=0x4e00&&c<=0x9fff){
                cp[marks]=cp[i];end[marks++]=end[i];
            }else if(marks && !space(c) && c!=0xfeff){
                // han.inc emits a single break between runs. Remember the
                // last punctuation byte even for a sequence like "……".
                if(cp[marks-1])cp[marks++]=0;
                end[marks-1]=end[i];
            }
        }
        // Trailing punctuation is covered by the final audio endpoint.
        if(marks && !cp[marks-1])--marks;
        if(marks && parts==1 && ch8_han_frames(arena,samples,cp,marks)){
            for(int i=0;i<marks;i++)if(cp[i])
                progress(user,base.consumed+end[i],base.samples+uint64_t(cp[i])*200);
            if(end[marks-1]==length)return;
        }
        progress(user,base.consumed+length,base.samples+samples);
    }
#endif
    bool quiet(int n)const{
        for(int i=0;i<n;i++){
            unsigned c=cp[i];
            if(c>=128&&!space(c)&&c!=0x3002&&c!=0x3001&&c!=0x2026&&c!=0xfeff)return false;
            if(letter(c)||(c>='0'&&c<='9'))return false;
        }
        return true;
    }
};
static_assert(CH8_PLAN_MAX%8==0,"8 byte arena alignment");
#ifdef CH8_C3_FLOW
// Only needed while producing P8. The decoder may overwrite it afterwards.
static_assert(alignof(Chunk)<=8 && __has_trivial_destructor(Chunk));
constexpr size_t scan_bytes=(sizeof(Chunk)+7u)&~size_t(7);
#else
constexpr size_t scan_bytes=0;
#endif
}
size_t ch8_voice_bytes(void){
    const size_t t=CH8_PLAN_MAX+scan_bytes+ch8_text_bytes(),s=ch8_stream_bytes();
    return s>t?s:t;
}
#ifdef CH8_C3_FLOW
// Both memory and UART input must see exactly the same tags and word expansion.
#include "flow_text.inc"
#else
static int say_utf8(const Ch8Voice* v,const char* text,size_t size,int style,
                    void* scratch,size_t bytes,Ch8PcmSink output,void* user,Ch8Utterance* stat,
                    Ch8ProgressSink progress){
#ifdef CH8_C3_STAGED
    (void)progress;
#endif
    Ch8Utterance local={};
    Ch8Utterance& run=stat?*stat:local;run={};
    if(!text||!v||!v->acoustic||!v->vocoder||!v->lexicon||!scratch||!output||
       (uintptr_t(scratch)&7)||(uintptr_t(v->acoustic)&3)||(uintptr_t(v->vocoder)&3)||
       style<0||style>3||bytes<ch8_voice_bytes())return -1;
    Byte* temp=(Byte*)scratch+CH8_PLAN_MAX;
    const size_t room=bytes-CH8_PLAN_MAX;
#ifdef CH8_C3_STAGED
    ch8_stage_begin();
#endif
    while(run.consumed<size){
        const char* part=text+run.consumed;
        Chunk c;int cap=c.scan(part,size-run.consumed);
        if(cap<0)return cap;
        for(;;){
            int points=c.cut(cap);
            if(points<=0)return -4;
            size_t length=c.end[points-1];
            if(c.quiet(points)){run.consumed+=length;break;}
            Ch8TextStat meta={};
            int num=ch8_text_plan(v->lexicon,v->lexicon_size,part,length,style,temp,room,scratch,CH8_PLAN_MAX,&meta);
            if(num==-4&&points>1){cap=points/2;continue;}
            if(num<0)return num;
#ifdef CH8_C3_STAGED
            constexpr auto synth=ch8_stage_plan;
#else
            constexpr auto synth=ch8_stream;
#endif
            int result=synth(v->acoustic,v->acoustic_size,v->vocoder,v->vocoder_size,
                                  scratch,size_t(num),scratch,bytes,output,user);
            if(result<0)return result-10;
#ifndef CH8_C3_STAGED
            if(progress)c.report(points,scratch,result,meta.parts,run,progress,user);
#endif
            run.samples+=result;run.chunks++;run.phones+=meta.phones;
            run.parts+=meta.parts;run.spelled+=meta.spelled;run.consumed+=length;
            break;
        }
    }
#ifdef CH8_C3_STAGED
    if(run.chunks)return ch8_stage_end();
#endif
    return run.chunks?0:-5;
}

int ch8_say_utf8(const Ch8Voice* v,const char* text,size_t size,int style,
                 void* scratch,size_t bytes,Ch8PcmSink output,void* user,Ch8Utterance* stat){
    return say_utf8(v,text,size,style,scratch,bytes,output,user,stat,nullptr);
}
#ifndef CH8_C3_STAGED
int ch8_say_utf8_progress(const Ch8Voice* v,const char* text,size_t size,int style,
                          void* scratch,size_t bytes,Ch8PcmSink output,void* user,
                          Ch8Utterance* stat,Ch8ProgressSink progress){
    return say_utf8(v,text,size,style,scratch,bytes,output,user,stat,progress);
}
#endif
#endif
