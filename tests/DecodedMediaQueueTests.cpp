#include "pipeline/DecodedMediaQueue.hpp"
int main(){
 using namespace playlink::decode; playlink::pipeline::DecodedMediaQueue q;
 DecodedFrame v; v.pixels={1}; v.ptsSamples=10;
 DecodedAudioFrame a; a.samples={0.1F,0.2F}; a.sampleCount=1; a.ptsSamples=20;
 q.PushVideo(std::move(v)); q.PushAudio(std::move(a));
 DecodedFrame ov; DecodedAudioFrame oa; bool audio=false;
 if(!q.TryPop(ov,oa,audio)||audio||ov.ptsSamples!=10) return 1;
 if(!q.TryPop(ov,oa,audio)||!audio||oa.ptsSamples!=20) return 2;
 if(!q.Empty()) return 3;
 q.PushVideo(DecodedFrame{}); q.PushAudio(DecodedAudioFrame{});
 if(!q.Empty()) return 4;
 return 0;
}