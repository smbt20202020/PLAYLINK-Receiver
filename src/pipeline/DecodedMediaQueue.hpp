#pragma once
#include "decode/AudioDecoder.hpp"
#include "decode/FrameDecoder.hpp"
#include <deque>
#include <utility>
#include <variant>
namespace playlink::pipeline {
class DecodedMediaQueue {
public:
 void PushVideo(decode::DecodedFrame f) { if(!f.pixels.empty()) q_.emplace_back(std::move(f)); }
 void PushAudio(decode::DecodedAudioFrame f) { if(f.sampleCount>0&&!f.samples.empty()) q_.emplace_back(std::move(f)); }
 bool TryPop(decode::DecodedFrame& v,decode::DecodedAudioFrame& a,bool& audio) {
  v={}; a={}; audio=false; if(q_.empty()) return false;
  if(auto* p=std::get_if<decode::DecodedFrame>(&q_.front())) v=std::move(*p);
  else { a=std::move(std::get<decode::DecodedAudioFrame>(q_.front())); audio=true; }
  q_.pop_front(); return true;
 }
 void Clear() noexcept { q_.clear(); }
 bool Empty() const noexcept { return q_.empty(); }
private: std::deque<std::variant<decode::DecodedFrame,decode::DecodedAudioFrame>> q_;
};
}