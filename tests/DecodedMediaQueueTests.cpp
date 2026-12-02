#include "pipeline/DecodedMediaQueue.hpp"

#include <utility>

int main() {
    using namespace playlink::decode;
    playlink::pipeline::DecodedMediaQueue queue;

    const auto makeVideo = [](int64_t pts) {
        DecodedFrame frame;
        frame.pixels = {1, 2, 3, 4};
        frame.ptsSamples = pts;
        return frame;
    };
    const auto makeAudio = [](int64_t pts) {
        DecodedAudioFrame frame;
        frame.samples = {0.1F, 0.2F, 0.3F, 0.4F};
        frame.sampleCount = 2;
        frame.ptsSamples = pts;
        return frame;
    };

    queue.PushVideo(makeVideo(100));
    queue.PushAudio(makeAudio(200));
    queue.PushVideo(makeVideo(300));
    queue.PushAudio(makeAudio(400));

    DecodedFrame video;
    DecodedAudioFrame audio;
    bool isAudio = false;

    if (!queue.TryPop(video, audio, isAudio) || isAudio || video.ptsSamples != 100) return 1;
    if (!queue.TryPop(video, audio, isAudio) || !isAudio || audio.ptsSamples != 200) return 2;
    if (!queue.TryPop(video, audio, isAudio) || isAudio || video.ptsSamples != 300) return 3;
    if (!queue.TryPop(video, audio, isAudio) || !isAudio || audio.ptsSamples != 400) return 4;
    if (!queue.Empty()) return 5;

    // Empty decoded results must not create phantom entries.
    queue.PushVideo(DecodedFrame{});
    queue.PushAudio(DecodedAudioFrame{});
    if (!queue.Empty()) return 6;

    // Clearing at reconnect must discard both media types.
    queue.PushVideo(makeVideo(500));
    queue.PushAudio(makeAudio(600));
    queue.Clear();
    if (!queue.Empty()) return 7;
    if (queue.TryPop(video, audio, isAudio)) return 8;

    return 0;
}
