#include "surface_compiler.h"

#include <crt_externs.h>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <iterator>
#include <system_error>

#include "engine/project.h"

namespace project_shader {
namespace fs = std::filesystem;

const fs::path& include_directory() {
    static const fs::path dir = SHADER_INCLUDE;
    return dir;
}

void compile(const fs::path& source, const fs::path& output, const fs::path& diagnostics) {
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
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0) return;
    if (!diagnostics.empty()) {
        const auto message = engine::project::read_file(diagnostics);
        if (!message.empty()) throw std::runtime_error(message);
    }
    throw std::runtime_error("Cannot compile " + source.string());
}
}  // namespace project_shader
