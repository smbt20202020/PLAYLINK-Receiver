#include "core/AccessControl.hpp"

namespace playlink::core {

AccessControl::AccessControl(const std::string& initialAdminPassword)
    : passwordHash_(ComputeHash(initialAdminPassword)),
      adminUnlocked_(false) {}

SessionRole AccessControl::CurrentRole() const {
    return adminUnlocked_ ? SessionRole::Administrator : SessionRole::Operator;
}

bool AccessControl::IsAdminUnlocked() const {
    return adminUnlocked_;
}

bool AccessControl::UnlockAdmin(const std::string& password) {
    if (password.empty()) {
        return false;
    }
    if (ComputeHash(password) == passwordHash_) {
        adminUnlocked_ = true;
        return true;
    }
    return false;
}

void AccessControl::LockToOperator() {
    adminUnlocked_ = false;
}

bool AccessControl::ChangeAdminPassword(const std::string& currentPassword, const std::string& newPassword) {
    if (newPassword.size() < 6) {
        return false;
    }
    if (ComputeHash(currentPassword) != passwordHash_) {
        return false;
    }
    passwordHash_ = ComputeHash(newPassword);
    return true;
}

std::uint64_t AccessControl::ComputeHash(const std::string& value) {
    std::uint64_t hash = 14695981039346656037ULL;
    for (unsigned char ch : value) {
        hash ^= static_cast<std::uint64_t>(ch);
        hash *= 1099511628211ULL;
    }
    return hash;
}

} // namespace playlink::core
