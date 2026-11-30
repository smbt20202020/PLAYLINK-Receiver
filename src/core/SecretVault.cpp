#include "core/SecretVault.hpp"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <vector>

#ifdef PLAYLINK_PLATFORM_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>
#endif

namespace playlink::core {

namespace {

std::string BytesToHex(const unsigned char* data, std::size_t size) {
    static const char* kHexDigits = "0123456789ABCDEF";
    std::string hex;
    hex.reserve(size * 2);
    for (std::size_t i = 0; i < size; ++i) {
        unsigned char byte = data[i];
        hex.push_back(kHexDigits[(byte >> 4) & 0x0F]);
        hex.push_back(kHexDigits[byte & 0x0F]);
    }
    return hex;
}

bool HexToBytes(const std::string& hex, std::vector<unsigned char>& outBytes) {
    if (hex.size() % 2 != 0) {
        return false;
    }
    outBytes.clear();
    outBytes.reserve(hex.size() / 2);
    for (std::size_t i = 0; i < hex.size(); i += 2) {
        char hi = hex[i];
        char lo = hex[i + 1];
        if (!std::isxdigit(static_cast<unsigned char>(hi)) ||
            !std::isxdigit(static_cast<unsigned char>(lo))) {
            return false;
        }
        char buf[3] = { hi, lo, '\0' };
        unsigned long val = std::strtoul(buf, nullptr, 16);
        outBytes.push_back(static_cast<unsigned char>(val & 0xFF));
    }
    return true;
}

} // namespace

bool SecretVault::ProtectString(const std::string& plainText, std::string& outCipherHex, std::string& outError) {
    outCipherHex.clear();
    outError.clear();

    if (plainText.empty()) {
        return true;
    }

#ifdef PLAYLINK_PLATFORM_WINDOWS
    DATA_BLOB inputBlob;
    inputBlob.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(plainText.data()));
    inputBlob.cbData = static_cast<DWORD>(plainText.size());

    DATA_BLOB outputBlob;
    ZeroMemory(&outputBlob, sizeof(outputBlob));

    if (!CryptProtectData(&inputBlob, L"PLAYLINK_RECEIVER_SECRET", nullptr, nullptr, nullptr, 0, &outputBlob)) {
        outError = "Windows DPAPI CryptProtectData failed.";
        return false;
    }

    outCipherHex = BytesToHex(outputBlob.pbData, outputBlob.cbData);
    LocalFree(outputBlob.pbData);
    return true;
#else
    outError = "DPAPI is only supported on Windows.";
    return false;
#endif
}

bool SecretVault::UnprotectString(const std::string& cipherHex, std::string& outPlainText, std::string& outError) {
    outPlainText.clear();
    outError.clear();

    if (cipherHex.empty()) {
        return true;
    }

#ifdef PLAYLINK_PLATFORM_WINDOWS
    std::vector<unsigned char> cipherBytes;
    if (!HexToBytes(cipherHex, cipherBytes) || cipherBytes.empty()) {
        outError = "Invalid encrypted secret format.";
        return false;
    }

    DATA_BLOB inputBlob;
    inputBlob.pbData = cipherBytes.data();
    inputBlob.cbData = static_cast<DWORD>(cipherBytes.size());

    DATA_BLOB outputBlob;
    ZeroMemory(&outputBlob, sizeof(outputBlob));

    if (!CryptUnprotectData(&inputBlob, nullptr, nullptr, nullptr, nullptr, 0, &outputBlob)) {
        outError = "Windows DPAPI CryptUnprotectData failed.";
        return false;
    }

    outPlainText.assign(reinterpret_cast<const char*>(outputBlob.pbData), outputBlob.cbData);
    LocalFree(outputBlob.pbData);
    return true;
#else
    outError = "DPAPI is only supported on Windows.";
    return false;
#endif
}

} // namespace playlink::core
