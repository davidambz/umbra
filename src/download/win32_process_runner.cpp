// Umbra
// Copyright (C) 2026 David Ambrozio
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

#include "download/win32_process_runner.h"

#include <windows.h>

#include <string>
#include <thread>
#include <vector>

#include "download/yt_dlp_command.h"

namespace umbra {

namespace {

std::wstring utf8ToWide(const std::string& text) {
    if (text.empty()) return L"";
    const int length =
        MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring wide(length, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), wide.data(),
                        length);
    return wide;
}

std::string wideToUtf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int length = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                                           nullptr, 0, nullptr, nullptr);
    std::string narrow(length, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), narrow.data(),
                        length, nullptr, nullptr);
    return narrow;
}

// This process's environment plus PYTHONUTF8=1, so yt-dlp (a Python
// program) writes its output — titles, error messages — as UTF-8 rather
// than the console code page.
std::vector<wchar_t> childEnvironment() {
    std::vector<wchar_t> block;
    if (wchar_t* current = GetEnvironmentStringsW()) {
        for (const wchar_t* entry = current; *entry != L'\0'; entry += wcslen(entry) + 1) {
            if (_wcsnicmp(entry, L"PYTHONUTF8=", 11) == 0) {
                continue;
            }
            block.insert(block.end(), entry, entry + wcslen(entry) + 1);
        }
        FreeEnvironmentStringsW(current);
    }
    const std::wstring utf8Flag = L"PYTHONUTF8=1";
    block.insert(block.end(), utf8Flag.begin(), utf8Flag.end());
    block.push_back(L'\0');
    block.push_back(L'\0');
    return block;
}

class ScopedHandle {
   public:
    explicit ScopedHandle(HANDLE handle = nullptr) : handle_(handle) {}
    ~ScopedHandle() { reset(); }
    ScopedHandle(const ScopedHandle&) = delete;
    ScopedHandle& operator=(const ScopedHandle&) = delete;
    void reset(HANDLE handle = nullptr) {
        if (handle_ != nullptr && handle_ != INVALID_HANDLE_VALUE) {
            CloseHandle(handle_);
        }
        handle_ = handle;
    }
    HANDLE get() const { return handle_; }
    HANDLE* address() { return &handle_; }

   private:
    HANDLE handle_;
};

}  // namespace

std::optional<int> Win32ProcessRunner::run(const std::filesystem::path& program,
                                           const std::vector<std::string>& args,
                                           const std::function<void(const std::string&)>& onLine,
                                           const std::function<bool()>& cancelled) {
    SECURITY_ATTRIBUTES inheritable{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    ScopedHandle readEnd;
    ScopedHandle writeEnd;
    if (!CreatePipe(readEnd.address(), writeEnd.address(), &inheritable, 0) ||
        !SetHandleInformation(readEnd.get(), HANDLE_FLAG_INHERIT, 0)) {
        return std::nullopt;
    }
    ScopedHandle nullInput(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                       &inheritable, OPEN_EXISTING, 0, nullptr));

    ScopedHandle job(CreateJobObjectW(nullptr, nullptr));
    if (job.get() == nullptr) {
        return std::nullopt;
    }
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits));

    std::vector<std::string> commandArgs;
    commandArgs.reserve(args.size() + 1);
    commandArgs.push_back(wideToUtf8(program.wstring()));
    commandArgs.insert(commandArgs.end(), args.begin(), args.end());
    std::wstring commandLine = utf8ToWide(buildWindowsCommandLine(commandArgs));
    std::vector<wchar_t> environment = childEnvironment();

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = nullInput.get();
    startup.hStdOutput = writeEnd.get();
    startup.hStdError = writeEnd.get();
    PROCESS_INFORMATION process{};
    // Suspended until it's in the job, so nothing it starts can escape it.
    if (!CreateProcessW(program.wstring().c_str(), commandLine.data(), nullptr, nullptr, TRUE,
                        CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT,
                        environment.data(), program.parent_path().wstring().c_str(), &startup,
                        &process)) {
        return std::nullopt;
    }
    ScopedHandle processHandle(process.hProcess);
    ScopedHandle threadHandle(process.hThread);
    if (!AssignProcessToJobObject(job.get(), process.hProcess)) {
        TerminateProcess(process.hProcess, 1);
        return std::nullopt;
    }
    ResumeThread(process.hThread);
    // Only the child holds the write end now, so reading hits end-of-file
    // once it (and anything that inherited its output) has exited.
    writeEnd.reset();

    std::thread reader([&]() {
        std::string pending;
        char chunk[4096];
        DWORD read = 0;
        while (ReadFile(readEnd.get(), chunk, sizeof(chunk), &read, nullptr) && read > 0) {
            pending.append(chunk, read);
            size_t newline = 0;
            while ((newline = pending.find('\n')) != std::string::npos) {
                std::string line = pending.substr(0, newline);
                pending.erase(0, newline + 1);
                if (!line.empty() && line.back() == '\r') {
                    line.pop_back();
                }
                onLine(line);
            }
        }
        if (!pending.empty()) {
            onLine(pending);
        }
    });

    bool killed = false;
    while (WaitForSingleObject(process.hProcess, 100) == WAIT_TIMEOUT) {
        if (cancelled()) {
            TerminateJobObject(job.get(), 1);
            killed = true;
        }
    }
    // Anything yt-dlp left running would keep the pipe open (and the
    // reader blocked) forever.
    TerminateJobObject(job.get(), 1);
    reader.join();

    DWORD exitCode = 1;
    GetExitCodeProcess(process.hProcess, &exitCode);
    return killed ? 1 : static_cast<int>(exitCode);
}

}  // namespace umbra
