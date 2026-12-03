#include "DialogUtils.h"

#include "Compiler/CompilerDefines.h"
#include "Compiler/WildcardFileFinder.h"
#include "Widgets/SelectionDialog.h"
#include "NewProject/ProjectManager/project.h"

#include <set>

namespace FOEDAG {

std::optional<QString> DialogUtils::execUserSelectionOfActiveProfile(const std::set<std::string>& profiles)
{
    if (profiles.empty()) return QString{}; // default profile, when no multiple report is enabled
    SelectionDialog dialog("Select profile", profiles, nullptr);
    dialog.setObjectName("profileSelectionDialog");
    if (dialog.exec() != QDialog::Accepted) return std::nullopt;
    return dialog.selectedText();
}

} // namespace FOEDAG