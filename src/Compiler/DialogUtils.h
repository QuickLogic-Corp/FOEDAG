#pragma once

#include <QString>
#include <optional>
#include <set>

namespace FOEDAG {

class DialogUtils {
public:
    // "" with no profiles to choose from; nothing when the user cancels.
    static std::optional<QString> execUserSelectionOfActiveProfile(const std::set<std::string>& profiles);
};

}  // namespace FOEDAG
