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

uint64_t DecodePesTimestamp(const uint8_t* bytes) {
    return (static_cast<uint64_t>((bytes[0] >> 1) & 0x07) << 30) |
           (static_cast<uint64_t>(bytes[1]) << 22) |
           (static_cast<uint64_t>((bytes[2] >> 1) & 0x7f) << 15) |
           (static_cast<uint64_t>(bytes[3]) << 7) |
           static_cast<uint64_t>((bytes[4] >> 1) & 0x7f);
}

void EncodePesTimestamp(uint8_t* bytes, uint64_t timestamp, uint8_t prefix) {
    constexpr uint64_t kTimestampMask = (1ULL << 33) - 1;
    timestamp &= kTimestampMask;
    bytes[0] = static_cast<uint8_t>((prefix << 4) |
        (((timestamp >> 30) & 0x07) << 1) | 1);
    bytes[1] = static_cast<uint8_t>(timestamp >> 22);
    bytes[2] = static_cast<uint8_t>((((timestamp >> 15) & 0x7f) << 1) | 1);
    bytes[3] = static_cast<uint8_t>(timestamp >> 7);
    bytes[4] = static_cast<uint8_t>(((timestamp & 0x7f) << 1) | 1);
}

void ShiftPcrTimestamp(uint8_t* pcr, int64_t jump90kHz) {
    constexpr uint64_t kTimestampMask = (1ULL << 33) - 1;
    const uint64_t base =
        (static_cast<uint64_t>(pcr[0]) << 25) |
        (static_cast<uint64_t>(pcr[1]) << 17) |
        (static_cast<uint64_t>(pcr[2]) << 9) |
        (static_cast<uint64_t>(pcr[3]) << 1) |
        (static_cast<uint64_t>(pcr[4]) >> 7);
    const uint16_t extension = static_cast<uint16_t>(
        ((static_cast<uint16_t>(pcr[4]) & 0x01) << 8) | pcr[5]);
    const uint64_t shifted = (base + static_cast<uint64_t>(jump90kHz)) & kTimestampMask;
    pcr[0] = static_cast<uint8_t>(shifted >> 25);
    pcr[1] = static_cast<uint8_t>(shifted >> 17);
    pcr[2] = static_cast<uint8_t>(shifted >> 9);
    pcr[3] = static_cast<uint8_t>(shifted >> 1);
    pcr[4] = static_cast<uint8_t>(((shifted & 1) << 7) | 0x7e |
                                  ((extension >> 8) & 0x01));
    pcr[5] = static_cast<uint8_t>(extension & 0xff);
}

// Inject a genuine mid-stream PES timestamp jump while preserving TS packet
// boundaries and continuity counters.
bool InjectTimestampJump(std::vector<uint8_t>& bytes, int64_t jump90kHz,
                         std::size_t& changedPesPackets,
                         std::array<std::size_t, 8192>& changedPidCounts,
                         std::size_t& changedPcrPackets,
                         std::array<std::size_t, 8192>& changedPcrPidCounts) {
    constexpr std::size_t kTransportPacketSize = 188;
    changedPesPackets = 0;
    changedPidCounts.fill(0);
    changedPcrPackets = 0;
    changedPcrPidCounts.fill(0);
    if (bytes.size() < kTransportPacketSize * 4) return false;

    const std::size_t splitOffset =
        ((bytes.size() / 10) / kTransportPacketSize) * kTransportPacketSize;
    for (std::size_t offset = splitOffset;
         offset + kTransportPacketSize <= bytes.size();
         offset += kTransportPacketSize) {
        uint8_t* ts = bytes.data() + offset;
        if (ts[0] != 0x47) return false;
        const bool payloadStart = (ts[1] & 0x40) != 0;
        const uint8_t adaptationControl = static_cast<uint8_t>((ts[3] >> 4) & 0x03);
        if (adaptationControl == 0) return false;

        const std::size_t pid =
            (static_cast<std::size_t>(ts[1] & 0x1f) << 8) | ts[2];
        if ((adaptationControl & 0x02) != 0 && ts[4] >= 7 &&
            (ts[5] & 0x10) != 0) {
            ShiftPcrTimestamp(ts + 6, jump90kHz);
            ++changedPcrPackets;
            ++changedPcrPidCounts[pid];
        }
        if (!payloadStart || (adaptationControl & 0x01) == 0) continue;

        std::size_t payloadOffset = 4;
        if (adaptationControl == 3) payloadOffset += 1 + ts[4];
        if (payloadOffset + 14 > kTransportPacketSize) continue;
        uint8_t* pes = ts + payloadOffset;
        if (pes[0] != 0x00 || pes[1] != 0x00 || pes[2] != 0x01) continue;

        const uint8_t timestampFlags = static_cast<uint8_t>((pes[7] >> 6) & 0x03);
        const std::size_t headerLength = pes[8];
        if ((timestampFlags != 2 && timestampFlags != 3) ||
            headerLength < (timestampFlags == 3 ? 10U : 5U) ||
            payloadOffset + 9 + headerLength > kTransportPacketSize) continue;

        const uint8_t ptsPrefix = timestampFlags == 3 ? 3 : 2;
        EncodePesTimestamp(pes + 9, DecodePesTimestamp(pes + 9) + static_cast<uint64_t>(jump90kHz), ptsPrefix);
        if (timestampFlags == 3) {
            EncodePesTimestamp(pes + 14, DecodePesTimestamp(pes + 14) + static_cast<uint64_t>(jump90kHz), 1);
        }
        ++changedPidCounts[pid];
        ++changedPesPackets;
    }
    return changedPesPackets >= 2;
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
                std::cerr << "Decoded audio PTS moved backwards.\n";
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
                              << " samples between consecutive PCM blocks.\n";
                    pipeline.Close();
                    return false;
                }
            }
            if (audio.ptsSamples >
                (std::numeric_limits<int64_t>::max)() -
                    static_cast<int64_t>(audio.sampleCount)) {
                std::cerr << "Decoded audio end timestamp overflowed.\n";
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
            if (lastVideoPts != (std::numeric_limits<int64_t>::min)()) {
                const int64_t videoDelta = video.ptsSamples - lastVideoPts;
                if (videoDelta <= 0 || videoDelta > 12000) {
                    std::cerr << "Decoded video PTS discontinuity: "
                              << videoDelta << " samples between consecutive frames.\n";
                    pipeline.Close();
                    return false;
                }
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

    // Shift all PES timestamps after the first tenth of the stream by both
    // positive and negative 30-second offsets; verify demux/decode continuity.
    std::vector<uint8_t> unmodifiedFixture = source->bytes;
    for (const int64_t jump90kHz : { 30LL * 90000LL, -30LL * 90000LL }) {
        std::vector<uint8_t> discontinuousFixture = unmodifiedFixture;
        std::size_t changedPesPackets = 0;
        std::array<std::size_t, 8192> changedPidCounts{};
        std::size_t changedPcrPackets = 0;
        std::array<std::size_t, 8192> changedPcrPidCounts{};
        if (!InjectTimestampJump(discontinuousFixture, jump90kHz, changedPesPackets,
                                 changedPidCounts, changedPcrPackets,
                                 changedPcrPidCounts)) {
            std::cerr << "Could not inject a timestamp jump into the MPEG-TS fixture.\n";
            return 7;
        }
        source->bytes = std::move(discontinuousFixture);
        std::cerr << "Testing injected timestamp jump of " << jump90kHz
                  << " ticks across " << changedPesPackets << " PES packets and "
                  << changedPcrPackets << " PCR packets; PES PIDs:";
        for (std::size_t pid = 0; pid < changedPidCounts.size(); ++pid) {
            if (changedPidCounts[pid] != 0)
                std::cerr << " " << pid << "=" << changedPidCounts[pid];
        }
        std::cerr << "; PCR PIDs:";
        for (std::size_t pid = 0; pid < changedPcrPidCounts.size(); ++pid) {
            if (changedPcrPidCounts[pid] != 0)
                std::cerr << " " << pid << "=" << changedPcrPidCounts[pid];
        }
        std::cerr << "\n";
        if (!RunPass(pipeline, source, 20, 80, firstVideoPts, firstAudioPts)) return 8;
    }
    source->bytes = std::move(unmodifiedFixture);

    // Feed timestamps produced by the real MPEG-TS demuxer and FFmpeg
    // decoders into the same A/V presentation clock used by the receiver.
    playlink::decode::MediaPresentationScheduler scheduler(true, true, 250000000);
    playlink::decode::MediaSchedulePlan plan;
    if (!scheduler.Observe(playlink::decode::ScheduledMediaKind::Video, firstVideoPts) ||
        !scheduler.Observe(playlink::decode::ScheduledMediaKind::Audio, firstAudioPts) ||
        !scheduler.TryStart(1000000000, plan)) {
        std::cerr << "The presentation scheduler rejected decoded A/V timestamps.\n";
        return 4;
    }
    const int64_t expectedAnchor = (std::min)(firstVideoPts, firstAudioPts);
    if (plan.mediaAnchorSamples != expectedAnchor ||
        plan.monotonicAnchorNs != 1250000000) {
        std::cerr << "The presentation scheduler produced an invalid A/V anchor.\n";
        return 5;
    }
    int64_t videoDeadline = 0;
    int64_t audioDeadline = 0;
    if (!scheduler.DeadlineFor(firstVideoPts, videoDeadline) ||
        !scheduler.DeadlineFor(firstAudioPts, audioDeadline) ||
        videoDeadline < plan.monotonicAnchorNs ||
        audioDeadline < plan.monotonicAnchorNs) {
        std::cerr << "The presentation scheduler produced an invalid decoded-frame deadline.\n";
        return 6;
    }

    // Reopening the same pipeline models demuxer/decoder reset after reconnect.
    if (!RunPass(pipeline, source, 20, 80, firstVideoPts, firstAudioPts)) return 3;

    std::cout << "A/V MPEG-TS demux, decode, timestamp, presentation-clock, and reopen integration tests passed.\n";
    return 0;
}
