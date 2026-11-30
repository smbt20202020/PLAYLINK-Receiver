#pragma once

#include <cstdint>
#include <string>

namespace playlink::core {

enum class SessionRole {
    Operator,
    Administrator
};

class AccessControl {
public:
    explicit AccessControl(const std::string& initialAdminPassword);

    SessionRole CurrentRole() const;
    bool IsAdminUnlocked() const;

    bool UnlockAdmin(const std::string& password);
    void LockToOperator();
    bool ChangeAdminPassword(const std::string& currentPassword, const std::string& newPassword);

private:
    static std::uint64_t ComputeHash(const std::string& value);

    std::uint64_t passwordHash_ = 0;
    bool adminUnlocked_ = false;
};

} // namespace playlink::core
