#include "surface_compiler.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <crt_externs.h>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <cerrno>
#include <iterator>
#include <stdexcept>
#include <string>
#include <system_error>

#include "engine/project.h"

namespace project_shader {
namespace fs = std::filesystem;

namespace {
#ifdef _WIN32
struct Handle {
    HANDLE value = nullptr;
    ~Handle() {
        if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value);
    }
};

[[noreturn]] void fail(DWORD error) {
    throw std::system_error(int(error), std::system_category(), "Running glslc");
}

bool run(const fs::path& source, const fs::path& output, const fs::path& diagnostics) {
    // Windows paths cannot contain quotes, so quoting each argument is enough.
    std::wstring command;
    for (const auto& arg : {fs::path(GLSLC), fs::path("-I"), include_directory(), source,
                            fs::path("-o"), output})
        command += (command.empty() ? L"\"" : L" \"") + arg.generic_wstring() + L"\"";

    STARTUPINFOW startup{sizeof(startup)};
    startup.dwFlags    = STARTF_USESTDHANDLES;
    startup.hStdInput  = GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    startup.hStdError  = GetStdHandle(STD_ERROR_HANDLE);
    Handle log;
    if (!diagnostics.empty()) {
        SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
        log.value = CreateFileW(diagnostics.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &inherit,
                                CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (log.value == INVALID_HANDLE_VALUE) fail(GetLastError());
        startup.hStdError = log.value;
    }
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(fs::path(GLSLC).c_str(), command.data(), nullptr, nullptr, TRUE,
                        diagnostics.empty() ? 0 : CREATE_NO_WINDOW, nullptr, nullptr, &startup,
                        &process))
        fail(GetLastError());
    const Handle child{process.hProcess}, thread{process.hThread};
    DWORD status = 1;
    if (WaitForSingleObject(child.value, INFINITE) != WAIT_OBJECT_0 ||
        !GetExitCodeProcess(child.value, &status))
        fail(GetLastError());
    return status == 0;
}
#else
bool run(const fs::path& source, const fs::path& output, const fs::path& diagnostics) {
    // Pass paths as individual arguments so project names can contain spaces and shell syntax.
    std::string command[] = {GLSLC,           "-I", include_directory().string(),
                             source.string(), "-o", output.string()};
    char* args[std::size(command) + 1]{};
    for (std::size_t i = 0; i < std::size(command); ++i)
        args[i] = command[i].data();
    auto check = [](int error) {
        if (error) throw std::system_error(error, std::generic_category(), "Running glslc");
    };
    posix_spawn_file_actions_t actions;
    check(posix_spawn_file_actions_init(&actions));
    pid_t child{};
    int result = 0;
    if (!diagnostics.empty())
        result = posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, diagnostics.c_str(),
                                                  O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (!result) result = posix_spawn(&child, args[0], &actions, nullptr, args, *_NSGetEnviron());
    posix_spawn_file_actions_destroy(&actions);
    check(result);
    int status{};
    while (waitpid(child, &status, 0) < 0)
        if (errno != EINTR) check(errno);
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}
#endif
}  // namespace

const fs::path& include_directory() {
    static const fs::path dir = SHADER_INCLUDE;
    return dir;
}

void compile(const fs::path& source, const fs::path& output, const fs::path& diagnostics) {
    if (run(source, output, diagnostics)) return;
    if (!diagnostics.empty()) {
        auto message = engine::project::read_file(diagnostics);
        std::erase(message, '\r');  // glslc writes CRLF on Windows.
        if (!message.empty()) throw std::runtime_error(message);
    }
    throw std::runtime_error("Cannot compile " + source.string());
}
}  // namespace project_shader
