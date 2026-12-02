#include "pipeline/DecodedMediaQueue.hpp"
#include <cstddef>

int main() {
    using namespace playlink::decode;
    using playlink::pipeline::DecodedMediaQueue;
    const auto video = [](int64_t pts, std::size_t bytes = 4) {
        DecodedFrame f; f.pixels.resize(bytes, 1); f.ptsSamples = pts; return f;
    };
    const auto audio = [](int64_t pts, std::size_t samples = 4) {
        DecodedAudioFrame f; f.samples.resize(samples, 0.1F);
        f.sampleCount = static_cast<int>(samples / 2); f.ptsSamples = pts; return f;
    };

    DecodedMediaQueue q;
    if (!q.PushVideo(video(100)) || !q.PushAudio(audio(200)) ||
        !q.PushVideo(video(300)) || !q.PushAudio(audio(400))) return 1;
    if (q.Size() != 4 || q.QueuedBytes() != 48) return 2;
    DecodedFrame v; DecodedAudioFrame a; bool isAudio = false;
    if (!q.TryPop(v,a,isAudio) || isAudio || v.ptsSamples != 100) return 3;
    if (!q.TryPop(v,a,isAudio) || !isAudio || a.ptsSamples != 200) return 4;
    if (!q.TryPop(v,a,isAudio) || isAudio || v.ptsSamples != 300) return 5;
    if (!q.TryPop(v,a,isAudio) || !isAudio || a.ptsSamples != 400) return 6;
    if (!q.Empty() || q.QueuedBytes() != 0) return 7;
    if (!q.PushVideo(DecodedFrame{}) || !q.PushAudio(DecodedAudioFrame{}) || !q.Empty()) return 8;

    DecodedMediaQueue itemLimited(1,64);
    if (!itemLimited.PushVideo(video(500)) || itemLimited.PushAudio(audio(600))) return 9;
    if (itemLimited.Size()!=1 || itemLimited.QueuedBytes()!=4) return 10;
    DecodedMediaQueue byteLimited(8,8);
    if (!byteLimited.PushVideo(video(700,8)) || byteLimited.PushVideo(video(800,1))) return 11;
    if (byteLimited.Size()!=1 || byteLimited.QueuedBytes()!=8) return 12;
    DecodedMediaQueue audioLimited(8,16);
    if (!audioLimited.PushAudio(audio(900,4)) || audioLimited.PushAudio(audio(1000,1))) return 13;
    if (audioLimited.QueuedBytes()!=16) return 14;
    DecodedMediaQueue disabled(0,64);
    if (disabled.PushVideo(video(1100))) return 15;
    itemLimited.Clear();
    if (!itemLimited.Empty() || itemLimited.QueuedBytes()!=0 ||
        !itemLimited.PushAudio(audio(1200))) return 16;
    q.PushVideo(video(1300)); q.PushAudio(audio(1400)); q.Clear();
    if (!q.Empty() || q.QueuedBytes()!=0 || q.TryPop(v,a,isAudio)) return 17;
    return 0;
}
