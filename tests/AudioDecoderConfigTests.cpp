#include "decode/AudioDecoder.hpp"

#include <iostream>

int main() {
    playlink::decode::AudioDecoder decoder;
    std::string error;
    playlink::decode::AudioDecoderConfig config;

    if (decoder.Initialize(config, error) || error != "Invalid audio decoder configuration.") {
        std::cerr << "Invalid codec ID was not rejected.\n";
        return 1;
    }
    config.codecId = 86018; // AAC
    config.sampleRate = 0;
    if (decoder.Initialize(config, error) || error != "Invalid audio decoder configuration.") {
        std::cerr << "Invalid sample rate was not rejected.\n";
        return 1;
    }
    config.sampleRate = 48000;
    config.channels = 9;
    if (decoder.Initialize(config, error) || error != "Invalid audio decoder configuration.") {
        std::cerr << "Unsupported channel count was not rejected.\n";
        return 1;
    }
    config.channels = 2;
    config.timeBaseDen = 0;
    if (decoder.Initialize(config, error) || error != "Invalid audio decoder configuration.") {
        std::cerr << "Invalid timestamp time base was not rejected.\n";
        return 1;
    }
    std::cout << "Audio decoder configuration tests passed.\n";
    return 0;
}
