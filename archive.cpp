#include "inventory.h"
#include <cerrno>
#include <charconv>
#include <cstdlib>
#include <iostream>
#include <random>
#include <stdexcept>
#include <system_error>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;
namespace {

struct Scratch {
    fs::path dir;
    Scratch() {
        std::random_device random;
        dir = fs::temp_directory_path() / ("rb-inventory-" + std::to_string(random()) +
                                          "-" + std::to_string(random()));
#ifdef _WIN32
        if (!fs::create_directory(dir))
#else
        if (mkdir(dir.c_str(), 0700) != 0)
#endif
            throw std::runtime_error("cannot create temporary directory");
    }
    ~Scratch() {
        std::error_code ec;
        fs::remove_all(dir, ec);
        if (ec) std::cerr << "Cannot clean up " << dir.u8string() << ": " << ec.message() << '\n';
    }
};

// Only the absolute archive path is passed to 7-Zip. Member names never become
// output paths or shell arguments, even for links and traversal entries.
void sevenZip(const fs::path& input, const fs::path& output, bool list, std::string type = "-t*") {
    auto path = fs::absolute(input);
    const char* missing = "7-Zip required for archives. Install 7z or 7zz.";
#ifdef _WIN32
    fs::path exe;
    for (auto var : {L"ProgramFiles", L"ProgramFiles(x86)"}) {
        if (auto root = _wgetenv(var)) {
            auto candidate = fs::path(root) / "7-Zip" / "7z.exe";
            if (fs::is_regular_file(candidate)) { exe = candidate; break; }
        }
    }
    if (exe.empty()) {
        wchar_t found[MAX_PATH];
        auto paths = _wgetenv(L"PATH");
        DWORD len = paths ? SearchPathW(paths, L"7z.exe", nullptr, MAX_PATH, found, nullptr) : 0;
        if (!len || len >= MAX_PATH)
            throw std::runtime_error(missing);
        exe = found;
    }
    std::wstring command = L"\"" + exe.wstring() + (list ? L"\" l -slt -ba" : L"\" x -so");
    command += L" " + std::wstring(type.begin(), type.end()) +
               L" -bd -sccUTF-8 -pNO_PASSWORD -spd -- \"" + path.wstring() + L"\"";
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE out = CreateFileW(output.c_str(), GENERIC_WRITE, 0, &sa, CREATE_NEW,
                             FILE_ATTRIBUTE_TEMPORARY, nullptr);
    if (out == INVALID_HANDLE_VALUE) throw std::runtime_error("cannot create temporary output");
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = out;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION process{};
    BOOL started = CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE,
                                  0, nullptr, nullptr, &si, &process);
    CloseHandle(out);
    if (!started) throw std::runtime_error(missing);
    CloseHandle(process.hThread);
    DWORD code = 1;
    WaitForSingleObject(process.hProcess, INFINITE);
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hProcess);
#else
    pid_t child = fork();
    if (child < 0) throw std::system_error(errno, std::generic_category(), "fork");
    if (child == 0) {
        int fd = open(output.c_str(), O_CREAT | O_EXCL | O_WRONLY, 0600);
        if (fd < 0 || dup2(fd, STDOUT_FILENO) < 0) _exit(126);
        if (fd != STDOUT_FILENO) close(fd);
        for (auto exe : {"7z", "7zz"}) {
            execlp(exe, exe, list ? "l" : "x", list ? "-slt" : "-so",
                   list ? "-ba" : "-y", type.c_str(), "-bd", "-sccUTF-8",
                   "-pNO_PASSWORD", "-spd", "--", path.c_str(), (char*)nullptr);
        }
        _exit(127);
    }
    int status;
    while (waitpid(child, &status, 0) < 0)
        if (errno != EINTR) throw std::system_error(errno, std::generic_category(), "waitpid");
    int code = WIFEXITED(status) ? WEXITSTATUS(status) : 1;
    if (code == 127) throw std::runtime_error(missing);
#endif
    if (code) throw std::runtime_error(std::string("7-Zip ") + (list ? "listing" : "extraction") +
                                       " failed (exit " + std::to_string(code) + ")");
}

struct Member {
    std::string name;
    uint64_t size;
};

std::vector<Member> members(const fs::path& listing, uint64_t& total) {
    if (fs::file_size(listing) > 64 * 1024 * 1024)
        throw std::runtime_error("archive listing exceeds 64 MiB");
    std::ifstream in(listing);
    if (!in) throw std::runtime_error("cannot read archive listing");
    std::vector<Member> files;
    std::string line, name;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.compare(0, 7, "Path = ") == 0) {
            if (!name.empty()) throw std::runtime_error("missing member size");
            name = line.substr(7);
        } else if (line.compare(0, 7, "Size = ") == 0) {
            uint64_t size;
            auto end = line.data() + line.size();
            auto parsed = std::from_chars(line.data() + 7, end, size);
            if (name.empty() || parsed.ec != std::errc{} || parsed.ptr != end ||
                size > UINT64_MAX - total) throw std::runtime_error("invalid archive listing");
            // Report empty entries too so cleanup can retain partially imported archives.
            files.push_back({name, size});
            total += size;
            name.clear();
        } else if (line == "Encrypted = +") {
            throw std::runtime_error("encrypted archive member");
        }
    }
    if (in.bad() || !name.empty()) throw std::runtime_error("incomplete archive listing");
    return files;
}
}

bool scanArchive(const fs::path& path, const MemberReader& visit,
                 const std::function<void()> &beforeRead) {
    auto ext = path.extension().u8string();
    for (char& c : ext) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    std::string wrapper;
    if (ext == ".gz" || ext == ".tgz") wrapper = "-tgzip";
    else if (ext == ".xz" || ext == ".txz") wrapper = "-txz";
    else if (ext == ".bz2" || ext == ".tbz2") wrapper = "-tbzip2";
    else if (ext != ".rar" && ext != ".zip" && ext != ".7z" && ext != ".tar") return false;

    if (beforeRead) beforeRead();
    Scratch scratch;
    auto input = path;
    if (!wrapper.empty()) {
        input = scratch.dir / "unwrapped.tar";
        sevenZip(path, input, false, wrapper);
        auto stem = path.stem();
        if (ext[1] != 't' && stem.extension() != ".tar" && stem.extension() != ".TAR") {
            std::ifstream in(input, std::ios::binary);
            visit(in, 0, fs::file_size(input), stem.u8string());
            return true;
        }
    }

    auto listing = scratch.dir / "listing";
    auto data = scratch.dir / "data";
    sevenZip(input, listing, true);
    uint64_t total = 0;
    auto files = members(listing, total);
    if (!total) return true;
    if (total > fs::space(scratch.dir).available)
        throw std::runtime_error("insufficient temporary space for archive");

    // A single output stream avoids re-decompressing each preceding solid RAR member.
    sevenZip(input, data, false);
    if (fs::file_size(data) != total) throw std::runtime_error("archive length mismatch");
    std::ifstream in(data, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read temporary data");
    uint64_t offset = 0;
    for (const auto& member : files) {
        visit(in, offset, member.size, member.name);
        offset += member.size;
    }
    return true;
}
