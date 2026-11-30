#pragma once

#include <string>

namespace playlink::core {

class SecretVault {
public:
    static bool ProtectString(const std::string& plainText, std::string& outCipherHex, std::string& outError);
    static bool UnprotectString(const std::string& cipherHex, std::string& outPlainText, std::string& outError);
};

} // namespace playlink::core
