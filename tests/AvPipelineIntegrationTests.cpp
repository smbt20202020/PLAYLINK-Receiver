#include "pipeline/VideoIngestPipeline.hpp"
#include "decode/MediaPresentationScheduler.hpp"

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace {

struct FixtureSource {
    std::vector<uint8_t> bytes;
    std::size_t offset = 0;

    int Read(uint8_t* destination, int capacity, std::string& error) {
        error.clear();
        if (destination == nullptr || capacity <= 0 || bytes.empty()) {
            error = "Invalid integration fixture read request.";
            return -1;
        }
        if (offset >= bytes.size()) {
            error = "Integration fixture reached its end.";
            return -1;
        }
        const std::size_t count = (std::min)(
            static_cast<std::size_t>(capacity), bytes.size() - offset);
        std::memcpy(destination, bytes.data() + offset, count);
        offset += count;
        return static_cast<int>(count);
    }
};

bool LoadFixture(std::vector<uint8_t>& bytes) {
    gzFile file = gzopen(PLAYLINK_TEST_FIXTURE_PATH, "rb");
    if (file == nullptr) {
        std::cerr << "Could not open the compressed MPEG-TS integration fixture.\n";
        return false;
    }
    std::array<uint8_t, 8192> buffer{};
    for (;;) {
        const int count = gzread(file, buffer.data(), static_cast<unsigned int>(buffer.size()));
        if (count == 0) break;
        if (count < 0) {
            int zlibError = Z_OK;
            const char* message = gzerror(file, &zlibError);
            std::cerr << "Could not decompress integration fixture: "
                      << (message ? message : "unknown zlib error") << "\n";
            gzclose(file);
            return false;
        }
        bytes.insert(bytes.end(), buffer.begin(), buffer.begin() + count);
    }
    if (gzclose(file) != Z_OK || bytes.empty()) {
        std::cerr << "Integration fixture is empty or could not be closed cleanly.\n";
        return false;
    }
    return true;
}

bool RunPass(playlink::pipeline::VideoIngestPipeline& pipeline,
             const std::shared_ptr<FixtureSource>& source,
             int requiredVideoFrames, int requiredAudioFrames,
             int64_t& firstVideoPts, int64_t& firstAudioPts) {
    source->offset = 0;
    std::string error;
    if (!pipeline.Open("fixture-channel", error)) {
        std::cerr << "Pipeline open failed: " << error << "\n";
        return false;
    }
    if (!pipeline.HasAudioTrack()) {
        std::cerr << "The MPEG-TS demuxer did not discover the audio track.\n";
        pipeline.Close();
        return false;
    }

    int videoCount = 0;
    int audioCount = 0;
    int64_t lastVideoPts = (std::numeric_limits<int64_t>::min)();
    int64_t lastAudioPts = (std::numeric_limits<int64_t>::min)();
    int64_t lastAudioEndPts = (std::numeric_limits<int64_t>::min)();
    firstVideoPts = (std::numeric_limits<int64_t>::min)();
    firstAudioPts = (std::numeric_limits<int64_t>::min)();

    for (int iteration = 0;
         iteration < 2000 &&
         (videoCount < requiredVideoFrames || audioCount < requiredAudioFrames);
         ++iteration) {
        playlink::decode::DecodedFrame video;
        playlink::decode::DecodedAudioFrame audio;
        bool isAudio = false;
        error.clear();
        if (!pipeline.ReadNextMediaFrame(video, audio, isAudio, error)) {
            std::cerr << "Pipeline stopped before both tracks met their frame targets: "
                      << error << "\n";
            pipeline.Close();
            return false;
        }

        if (isAudio) {
            if (audio.sampleRate != 48000 || audio.channels != 2 ||
                audio.sampleCount <= 0 ||
                audio.samples.size() != static_cast<std::size_t>(audio.sampleCount) * 2U ||
                audio.ptsSamples == (std::numeric_limits<int64_t>::min)()) {
                std::cerr << "Decoded audio frame has invalid PCM data or PTS.\n";
                pipeline.Close();
                return false;
            }
            if (lastAudioPts != (std::numeric_limits<int64_t>::min)() &&
                audio.ptsSamples < lastAudioPts) {
                std::cerr << "Decoded audio PTS moved backwards.\\n";
                pipeline.Close();
                return false;
            }
            // The render queue consumes PCM in FIFO order after startup. Verify
            // that each decoded block begins where the preceding block ended;
            // otherwise FIFO playback would hide gaps or overlaps in the media clock.
            if (lastAudioEndPts != (std::numeric_limits<int64_t>::min)()) {
                const long double continuityError =
                    static_cast<long double>(audio.ptsSamples) -
                    static_cast<long double>(lastAudioEndPts);
                if (continuityError < -2.0L || continuityError > 2.0L) {
                    std::cerr << "Decoded audio PTS discontinuity: "
                              << static_cast<double>(continuityError)
                              << " samples between consecutive PCM blocks.\\n";
                    pipeline.Close();
                    return false;
                }
            }
            if (audio.ptsSamples >
                (std::numeric_limits<int64_t>::max)() -
                    static_cast<int64_t>(audio.sampleCount)) {
                std::cerr << "Decoded audio end timestamp overflowed.\\n";
                pipeline.Close();
                return false;
            }
            if (firstAudioPts == (std::numeric_limits<int64_t>::min)())
                firstAudioPts = audio.ptsSamples;
            lastAudioPts = audio.ptsSamples;
            lastAudioEndPts = audio.ptsSamples + audio.sampleCount;
            ++audioCount;
        } else {
            if (video.pixels.empty() || video.width != 64 || video.height != 64 ||
                video.ptsSamples == (std::numeric_limits<int64_t>::min)()) {
                std::cerr << "Decoded video frame has invalid pixels, dimensions, or PTS.\n";
                pipeline.Close();
                return false;
            }
            if (lastVideoPts != (std::numeric_limits<int64_t>::min)() &&
                video.ptsSamples <= lastVideoPts) {
                std::cerr << "Decoded video PTS did not increase.\n";
                pipeline.Close();
                return false;
            }
            if (firstVideoPts == (std::numeric_limits<int64_t>::min)())
                firstVideoPts = video.ptsSamples;
            lastVideoPts = video.ptsSamples;
            ++videoCount;
        }
    }

    if (videoCount < requiredVideoFrames || audioCount < requiredAudioFrames) {
        std::cerr << "Insufficient decoded frames. Video=" << videoCount
                  << ", audio=" << audioCount << "\n";
        pipeline.Close();
        return false;
    }
    if (std::llabs(firstVideoPts - firstAudioPts) > 24000) {
        std::cerr << "First decoded audio/video PTS values differ by more than 500 ms.\n";
        pipeline.Close();
        return false;
    }
    pipeline.Close();
    return true;
}

} // namespace

int main() {
    std::vector<uint8_t> fixture;
    if (!LoadFixture(fixture)) return 1;

    auto source = std::make_shared<FixtureSource>();
    source->bytes = std::move(fixture);
    playlink::pipeline::VideoIngestPipeline pipeline(
        [source](uint8_t* buffer, int capacity, std::string& error) {
            return source->Read(buffer, capacity, error);
        });

    int64_t firstVideoPts = 0;
    int64_t firstAudioPts = 0;
    if (!RunPass(pipeline, source, 4, 8, firstVideoPts, firstAudioPts)) return 2;

    // Feed timestamps produced by the real MPEG-TS demuxer and FFmpeg
    // decoders into the same A/V presentation clock used by the receiver.
    playlink::decode::MediaPresentationScheduler scheduler(true, true, 250000000);
    playlink::decode::MediaSchedulePlan plan;
    if (!scheduler.Observe(playlink::decode::ScheduledMediaKind::Video, firstVideoPts) ||
        !scheduler.Observe(playlink::decode::ScheduledMediaKind::Audio, firstAudioPts) ||
        !scheduler.TryStart(1000000000, plan)) {
        std::cerr << "The presentation scheduler rejected decoded A/V timestamps.\\n";
        return 4;
    }
    const int64_t expectedAnchor = (std::min)(firstVideoPts, firstAudioPts);
    if (plan.mediaAnchorSamples != expectedAnchor ||
        plan.monotonicAnchorNs != 1250000000) {
        std::cerr << "The presentation scheduler produced an invalid A/V anchor.\\n";
        return 5;
    }
    int64_t videoDeadline = 0;
    int64_t audioDeadline = 0;
    if (!scheduler.DeadlineFor(firstVideoPts, videoDeadline) ||
        !scheduler.DeadlineFor(firstAudioPts, audioDeadline) ||
        videoDeadline < plan.monotonicAnchorNs ||
        audioDeadline < plan.monotonicAnchorNs) {
        std::cerr << "The presentation scheduler produced an invalid decoded-frame deadline.\\n";
        return 6;
    }

    // Reopening the same pipeline models demuxer/decoder reset after reconnect.
    if (!RunPass(pipeline, source, 20, 80, firstVideoPts, firstAudioPts)) return 3;

    std::cout << "A/V MPEG-TS demux, decode, timestamp, presentation-clock, and reopen integration tests passed.\n";
    return 0;
}
