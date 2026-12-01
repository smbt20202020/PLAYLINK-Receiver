#include <iostream>

int main() {
    std::cout << "PLAYLINK RECEIVER - development build diagnostics\n";
#if defined(PLAYLINK_HAS_SRT)
    std::cout << "SRT: native libsrt compiled\n";
#else
    std::cout << "SRT: unavailable (native libsrt not configured)\n";
#endif
#if defined(PLAYLINK_HAS_FFMPEG)
    std::cout << "FFmpeg: compiled\n";
#else
    std::cout << "FFmpeg: unavailable (FFmpeg not configured)\n";
#endif
#if defined(PLAYLINK_HAS_NDI)
    std::cout << "NDI: SDK compiled\n";
#else
    std::cout << "NDI: unavailable (NDI SDK not configured)\n";
#endif
#if defined(PLAYLINK_HAS_DECKLINK)
    std::cout << "DeckLink: SDK compiled\n";
#else
    std::cout << "DeckLink: unavailable (DeckLink SDK not configured)\n";
#endif
    std::cout << "Development diagnostic only: no live video is received or output.\n";
    return 0;
}
