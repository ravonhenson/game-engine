#include "platform/dialog.h"

#include "common.h"
#include <shobjidl.h>

namespace platform {
std::optional<std::string> project_directory() {
    Apartment apartment;
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(apartment.status) ||
        FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&dialog)))) return {};
    DWORD options;
    if (FAILED(dialog->GetOptions(&options)) ||
        FAILED(dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM |
                                  FOS_PATHMUSTEXIST))) return {};
    dialog->SetTitle(L"Open a project or choose an empty folder to create a game");
    dialog->SetOkButtonLabel(L"Open or Create");
    ComPtr<IShellItem> folder;
    PWSTR path = nullptr;
    if (FAILED(dialog->Show(GetActiveWindow())) || FAILED(dialog->GetResult(&folder)) ||
        FAILED(folder->GetDisplayName(SIGDN_FILESYSPATH, &path))) return {};
    auto result = utf8(path);
    CoTaskMemFree(path);
    return result;
}

void project_error(const char* error) {
    MessageBoxW(GetActiveWindow(), wide(error).c_str(), L"Could not open the project", MB_ICONERROR);
}
}  // namespace platform
