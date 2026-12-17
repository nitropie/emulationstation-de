//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  PlatformUtil.cpp
//
//  Platform utility functions.
//

#if !defined(_WIN64)
#define MAX_GAME_LOG_OUTPUT 5242880
#endif

#include "utils/PlatformUtil.h"

#include "InputManager.h"
#include "Log.h"
#include "Scripting.h"
#include "Window.h"
#if defined(_WIN64)
#include "utils/StringUtil.h"
#include <SDL2/SDL_opengl.h>
#endif

#include <SDL2/SDL.h>
#include <SDL2/SDL_events.h>

#if !defined(_WIN64)
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <poll.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
#endif

#if defined(__HAIKU__)
#include <sys/time.h>
#endif

#include <array>
#include <fcntl.h>

#define MAX_RUNNING_COMMANDS 8
inline static std::atomic<int> sRunningCommands {0};
inline static std::function<int(const std::string&)> sShutdownCommandRunner;

#if defined(__unix__) || defined(__APPLE__) || defined(__HAIKU__)
namespace
{
    void pumpControllerEvents()
    {
        SDL_Event event {};
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_CONTROLLERDEVICEADDED ||
                event.type == SDL_CONTROLLERDEVICEREMOVED)
                InputManager::getInstance().parseEvent(event);
        }
    }

    void readCommandPipe(FILE* commandPipe, std::string& commandOutput)
    {
        const int fd {::fileno(commandPipe)};
        if (fd < 0)
            return;
        std::array<char, 4096> buffer {};
        while (true) {
            pollfd descriptor {fd, POLLIN, 0};
            const int ready {::poll(&descriptor, 1, 10)};
            bool endOfPipe {false};
            if (ready > 0) {
                if ((descriptor.revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL)) != 0) {
                    ssize_t count {-1};
                    do {
                        count = ::read(fd, buffer.data(), buffer.size());
                    } while (count < 0 && errno == EINTR);
                    if (count > 0) {
                        if (commandOutput.size() < MAX_GAME_LOG_OUTPUT) {
                            const std::size_t remaining {
                                MAX_GAME_LOG_OUTPUT - commandOutput.size()};
                            commandOutput.append(
                                buffer.data(),
                                std::min(static_cast<std::size_t>(count), remaining));
                        }
                    }
                    else if (count == 0) {
                        endOfPipe = true;
                    }
                    else if (errno != EAGAIN && errno != EWOULDBLOCK) {
                        endOfPipe = true;
                    }
                }
            }
            else if (ready < 0 && errno != EINTR) {
                endOfPipe = true;
            }
            if (endOfPipe)
                break;
            pumpControllerEvents();
        }
    }

    int exitCodeFromWaitStatus(const int status)
    {
        if (WIFEXITED(status))
            return WEXITSTATUS(status);
        if (WIFSIGNALED(status))
            return 128 + WTERMSIG(status);
        return 1;
    }

    std::string shellQuoteSingle(const std::string& value)
    {
        std::string quoted {"'"};
        for (const char character : value) {
            if (character == '\'')
                quoted += "'\\''";
            else
                quoted.push_back(character);
        }
        quoted.push_back('\'');
        return quoted;
    }

    std::string capturedStderrDirectory()
    {
        for (const char* variable : {"TMPDIR", "XDG_RUNTIME_DIR"}) {
            const char* value {std::getenv(variable)};
            if (value != nullptr && *value != '\0')
                return value;
        }
        std::error_code ec;
        const std::filesystem::path directory {std::filesystem::temp_directory_path(ec)};
        if (!ec && !directory.empty())
            return directory.string();
        return ".";
    }
} // namespace
#endif

namespace Utils
{
    namespace Platform
    {
        void setShutdownCommandRunnerForTesting(std::function<int(const std::string&)> runner)
        {
            sShutdownCommandRunner = std::move(runner);
        }

        int runRebootCommand()
        {
            if (sShutdownCommandRunner)
                return sShutdownCommandRunner("reboot");
#if defined(__APPLE__)
            return 0;
#elif defined(_WIN64)
            return system("shutdown -r -t 0");
#elif defined(__FreeBSD__)
            return system("shutdown -r now");
#elif defined(__HAIKU__)
            return system("shutdown -r");
#else
            return system("shutdown --reboot now");
#endif
        }

        int runPoweroffCommand()
        {
            if (sShutdownCommandRunner)
                return sShutdownCommandRunner("poweroff");
#if defined(__APPLE__)
            return 0;
#elif defined(_WIN64)
            return system("shutdown -s -t 0");
#elif defined(__FreeBSD__)
            return system("shutdown -p now");
#elif defined(__HAIKU__)
            return system("shutdown");
#else
            return system("shutdown --poweroff now");
#endif
        }

        int runSuspendCommand()
        {
            if (sShutdownCommandRunner)
                return sShutdownCommandRunner("suspend");
#if defined(__APPLE__)
            return 0;
#elif defined(_WIN64)
            return system("rundll32.exe powrprof.dll,SetSuspendState 0,1,0");
#elif defined(__FreeBSD__)
            if (Utils::FileSystem::getPathToBinary("zzz") != "")
                return system("zzz");

            return -1;
#else
            // This should work on all Linux distributions that use systemd.
            if (Utils::FileSystem::getPathToBinary("systemctl") != "")
                return system("systemctl suspend");

            // Fallback to the zzz command on some distributions.
            if (Utils::FileSystem::getPathToBinary("zzz") != "")
                return system("zzz");

            return -1;
#endif
        }

        int runSystemCommand(const std::string& cmdUtf8, bool blocking)
        {
#if defined(_WIN64) || defined(__IOS__)
            return 0;
#else
            if (!blocking) {
                // We need to keep track of how many scripts we have executed so in case a script
                // hangs forever we just don't keep forking processes indefinitely which will
                // completely exhaust the system eventually. The approach is very simple, just
                // refuse to launch any scripts above MAX_RUNNING_COMMANDS and then leave it to
                // the user to figure out why their scripts are hanging.
                if (sRunningCommands >= MAX_RUNNING_COMMANDS) {
                    LOG(LogWarning)
                        << "runSystemCommand: Maximum running commands of " << MAX_RUNNING_COMMANDS
                        << " reached, skipping execution of: " << cmdUtf8;
                    return -1;
                }

                try {
                    std::thread([cmdUtf8]() {
                        ++sRunningCommands;
                        static_cast<void>(system(cmdUtf8.c_str()));
                        --sRunningCommands;
                    }).detach();
                }
                catch (...) {
                    return -1;
                }

                return 0;
            }
            else {
                return system(cmdUtf8.c_str());
            }
#endif
        }

        int runSystemCommand(const std::wstring& cmdUtf16, bool blocking)
        {
#if defined(_WIN64)
            if (!blocking && sRunningCommands >= MAX_RUNNING_COMMANDS) {
                LOG(LogWarning) << "runSystemCommand: Maximum running commands of "
                                << MAX_RUNNING_COMMANDS << " reached, skipping execution of: "
                                << Utils::String::replace(
                                       Utils::String::wideStringToString(cmdUtf16), "/", "\\");
                return -1;
            }

            auto createProcessFunc = [](std::wstring cmdUtf16) {
                STARTUPINFOW si {};
                PROCESS_INFORMATION pi {};

                si.cb = sizeof(si);

                // Always hide the console window.
                si.dwFlags = STARTF_USESHOWWINDOW;
                si.wShowWindow = SW_HIDE;

                bool processReturnValue {true};
                DWORD errorCode {0};

                std::wstring startDirectoryTemp {Utils::String::stringToWideString(
                    Utils::FileSystem::getAppDataDirectory() + "/scripts/")};
                wchar_t* startDirectory {&startDirectoryTemp[0]};

                // clang-format off
            processReturnValue = CreateProcessW(
                nullptr,                         // No application name (use command line).
                const_cast<wchar_t*>(cmdUtf16.c_str()), // Command line.
                nullptr,                         // Process attributes.
                nullptr,                         // Thread attributes.
                FALSE,                           // Handles inheritance.
                0,                               // Creation flags.
                nullptr,                         // Use parent's environment block.
                startDirectory,                  // Starting directory.
                &si,                             // Pointer to the STARTUPINFOW structure.
                &pi);                            // Pointer to the PROCESS_INFORMATION structure.
                // clang-format on

                // We always wait forever for the script to finish its execution.
                WaitForSingleObject(pi.hProcess, INFINITE);

                // If the return value is false, then something failed.
                if (!processReturnValue) {
                    LPWSTR pBuffer {nullptr};

                    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_ALLOCATE_BUFFER,
                                   nullptr, GetLastError(),
                                   MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                                   reinterpret_cast<LPWSTR>(&pBuffer), 0, nullptr);

                    errorCode = GetLastError();

                    if (pBuffer)
                        LocalFree(pBuffer);
                }
                else {
                    // Close process and thread handles.
                    CloseHandle(pi.hProcess);
                    CloseHandle(pi.hThread);
                }

                return errorCode;
            };

            if (!blocking) {
                try {
                    std::thread([createProcessFunc, cmdUtf16]() {
                        ++sRunningCommands;
                        createProcessFunc(cmdUtf16);
                        --sRunningCommands;
                    }).detach();
                }
                catch (...) {
                    return -1;
                }

                return 0;
            }
            else {
                return createProcessFunc(cmdUtf16);
            }
#else
            return 0;
#endif
        }

        int launchGameUnix(const std::string& cmdUtf8,
                           const std::string& startDirectory,
                           bool runInBackground)
        {
#if defined(__unix__) || defined(__APPLE__) || defined(__HAIKU__)
            std::string command {std::string(cmdUtf8) + " 2>&1 &"};

            // Launching games while keeping ES-DE running in the background is very crude as for
            // instance no output from the command is captured and no real error handling is
            // implemented. It should therefore only be used when absolutely necessary.
            if (runInBackground) {
                if (startDirectory != "")
                    command = "cd " + startDirectory + " && " + command;
                LOG(LogDebug)
                    << "Platform::launchGameUnix(): Launching game while keeping ES-DE running "
                       "in the background, no command output will be written to the log file";
#if defined(__IOS__)
                return 0;
#else
                return system(command.c_str());
#endif
            }

            std::string commandOutput;
            if (startDirectory != "")
                command = "cd " + startDirectory + " && " + command;

            FILE* commandPipe {popen(command.c_str(), "r")};
            if (commandPipe == nullptr) {
                LOG(LogError) << "Couldn't open pipe to command";
                return -1;
            }

            // We're not completely suspended when launching a game, instead we'll continue to
            // poll events. As part of this we'll handle adding and removal of controllers, all
            // other events are discarded.
            readCommandPipe(commandPipe, commandOutput);

            const int status {pclose(commandPipe)};
            if (status == -1) {
                LOG(LogError) << "launchGameUnix - cannot close the command pipe: "
                              << std::strerror(errno);
                return -1;
            }
            const int returnValue {exitCodeFromWaitStatus(status)};

            const size_t commandOutputSize {commandOutput.size()};

            // Remove any trailing newline from the command output.
            if (commandOutput.size()) {
                if (commandOutput.back() == '\n')
                    commandOutput.pop_back();
            }

            if (returnValue) {
                LOG(LogError) << "launchGameUnix - return value "
                              << std::to_string(returnValue) + ":";
                if (commandOutput.size())
                    LOG(LogError) << commandOutput;
                else
                    LOG(LogError) << "No error output provided by game or emulator";
            }
            else if (commandOutput.size()) {
                LOG(LogDebug) << "Platform::launchGameUnix():";
                LOG(LogDebug) << "Output from launched game:\n" << commandOutput;
                if (commandOutputSize >= MAX_GAME_LOG_OUTPUT) {
                    LOG(LogWarning) << "Output was capped to " << commandOutputSize << " bytes";
                }
            }

            return returnValue;

#else
            return 0;
#endif
        }

        int launchGameUnixCaptured(const std::string& cmdUtf8,
                                   const std::string& startDirectory,
                                   std::string& stderrOutput,
                                   std::string* stdoutOutput)
        {
            stderrOutput.clear();
            if (stdoutOutput != nullptr)
                stdoutOutput->clear();
#if defined(__unix__) || defined(__APPLE__) || defined(__HAIKU__)
            const std::string directory {capturedStderrDirectory()};
            const std::string pattern {
                (std::filesystem::path {directory} / "es-de-launch-stderr-XXXXXX").string()};
            std::vector<char> stderrTemplate {pattern.begin(), pattern.end()};
            stderrTemplate.push_back('\0');
            const int stderrFd {::mkstemp(stderrTemplate.data())};
            if (stderrFd < 0) {
                LOG(LogError) << "launchGameUnixCaptured - cannot create stderr file: "
                              << std::strerror(errno);
                return -1;
            }
            const std::string stderrPath {stderrTemplate.data()};
            if (::fchmod(stderrFd, 0600) != 0) {
                const int savedErrno {errno};
                ::close(stderrFd);
                ::unlink(stderrPath.c_str());
                LOG(LogError) << "launchGameUnixCaptured - cannot secure stderr file: "
                              << std::strerror(savedErrno);
                return -1;
            }
            if (::close(stderrFd) != 0) {
                const int savedErrno {errno};
                ::unlink(stderrPath.c_str());
                LOG(LogError) << "launchGameUnixCaptured - cannot close stderr file: "
                              << std::strerror(savedErrno);
                return -1;
            }

            // Group the command so compound shell commands keep their stderr capture and the
            // redirect only applies to the launched command.
            std::string command {"( " + cmdUtf8 + " ) 2> " + shellQuoteSingle(stderrPath)};
            if (startDirectory != "")
                command = "cd " + startDirectory + " && " + command;

            FILE* commandPipe {popen(command.c_str(), "r")};
            if (commandPipe == nullptr) {
                LOG(LogError) << "launchGameUnixCaptured - couldn't open pipe to command";
                ::unlink(stderrPath.c_str());
                return -1;
            }

            std::string commandOutput;
            readCommandPipe(commandPipe, commandOutput);
            if (stdoutOutput != nullptr)
                *stdoutOutput = commandOutput;

            const int status {pclose(commandPipe)};
            if (status == -1) {
                LOG(LogError) << "launchGameUnixCaptured - cannot close the command pipe: "
                              << std::strerror(errno);
                ::unlink(stderrPath.c_str());
                return -1;
            }
            const int exitCode {exitCodeFromWaitStatus(status)};

            {
                std::ifstream input {stderrPath, std::ios::binary};
                if (input.is_open()) {
                    std::array<char, 4096> chunk {};
                    while (stderrOutput.size() < MAX_GAME_LOG_OUTPUT) {
                        const std::size_t remaining {MAX_GAME_LOG_OUTPUT - stderrOutput.size()};
                        input.read(chunk.data(),
                                   static_cast<std::streamsize>(
                                       std::min(chunk.size(), remaining)));
                        const std::streamsize got {input.gcount()};
                        if (got <= 0)
                            break;
                        stderrOutput.append(chunk.data(), static_cast<std::size_t>(got));
                    }
                }
            }
            ::unlink(stderrPath.c_str());

            if (exitCode != 0) {
                LOG(LogDebug) << "launchGameUnixCaptured - return value " << exitCode;
            }
            else if (!commandOutput.empty()) {
                LOG(LogDebug) << "Platform::launchGameUnixCaptured(): Output from launched game:\n"
                              << commandOutput;
            }
            return exitCode;
#else
            (void)cmdUtf8;
            (void)startDirectory;
            return -1;
#endif
        }

        int launchGameWindows(const std::wstring& cmdUtf16,
                              const std::wstring& startDirectory,
                              bool runInBackground,
                              bool hideWindow)
        {
#if defined(_WIN64)
            STARTUPINFOW si {};
            PROCESS_INFORMATION pi {};

            si.cb = sizeof(si);
            if (hideWindow) {
                // Optionally hide the window. This is intended primarily for hiding console windows
                // when launching scripts (used for example by Steam games and source ports).
                si.dwFlags = STARTF_USESHOWWINDOW;
                si.wShowWindow = SW_HIDE;
            }
            bool processReturnValue {true};
            DWORD errorCode {0};

            std::wstring startDirectoryTemp {startDirectory};
            wchar_t* startDir {startDirectory == L"" ? nullptr : &startDirectoryTemp[0]};

            // clang-format off
            processReturnValue = CreateProcessW(
                nullptr,                         // No application name (use command line).
                const_cast<wchar_t*>(cmdUtf16.c_str()), // Command line.
                nullptr,                         // Process attributes.
                nullptr,                         // Thread attributes.
                FALSE,                           // Handles inheritance.
                0,                               // Creation flags.
                nullptr,                         // Use parent's environment block.
                startDir,                        // Starting directory, possibly the same as parent.
                &si,                             // Pointer to the STARTUPINFOW structure.
                &pi);                            // Pointer to the PROCESS_INFORMATION structure.
            // clang-format on

            if (!runInBackground) {
                int width {};
                int height {};

                // Hack to make the emulator window render correctly when launching games while
                // running in full screen mode. If not done, the emulator window will simply be
                // black although the game actually works and outputs sounds, accepts input etc.
                // There is sometimes a white flash the first time an emulator is started during
                // the program session and possibly some other brief screen flashing on game
                // launch but it's at least a tolerable workaround.
                SDL_GetWindowSize(Renderer::getInstance()->getSDLWindow(), &width, &height);
                SDL_SetWindowSize(Renderer::getInstance()->getSDLWindow(), width + 1, height);
                SDL_Delay(100);
                glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
                Renderer::getInstance()->swapBuffers();
                SDL_Event event {};

                // We're not completely suspended when launching a game, instead we'll continue to
                // poll events. As part of this we'll handle adding and removal of controllers, all
                // other events are discarded.
                while (true) {
                    if (WaitForSingleObject(pi.hProcess, 10) == 0)
                        break;
                    // Drop all events except those for adding and removing controllers.
                    while (SDL_PollEvent(&event)) {
                        if (event.type == SDL_CONTROLLERDEVICEADDED ||
                            event.type == SDL_CONTROLLERDEVICEREMOVED)
                            InputManager::getInstance().parseEvent(event);
                    }
                }

                SDL_SetWindowSize(Renderer::getInstance()->getSDLWindow(), width, height);
            }

            // If the return value is false, then something failed.
            if (!processReturnValue) {
                LPWSTR pBuffer {nullptr};

                FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_ALLOCATE_BUFFER, nullptr,
                               GetLastError(), MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                               reinterpret_cast<LPWSTR>(&pBuffer), 0, nullptr);

                errorCode = GetLastError();
                std::string errorMessage {Utils::String::wideStringToString(pBuffer)};

                if (pBuffer)
                    LocalFree(pBuffer);

                // Remove trailing newline from the error message.
                if (errorMessage.size()) {
                    if (errorMessage.back() == '\n')
                        errorMessage.pop_back();
                    if (errorMessage.size()) {
                        if (errorMessage.back() == '\r')
                            errorMessage.pop_back();
                    }
                }

                LOG(LogError) << "launchGameWindows - system error code " << errorCode << ": "
                              << errorMessage;
            }
            else {
                // Close process and thread handles.
                CloseHandle(pi.hProcess);
                CloseHandle(pi.hThread);
            }

            return errorCode;

#else // _WIN64
            return 0;
#endif
        }

        unsigned int getTaskbarState()
        {
#if defined(_WIN64)
            APPBARDATA barData;
            barData.cbSize = sizeof(APPBARDATA);
            return static_cast<UINT>(SHAppBarMessage(ABM_GETSTATE, &barData));
#else
            return 0;
#endif
        }

        void hideTaskbar()
        {
#if defined(_WIN64)
            APPBARDATA barData;
            barData.cbSize = sizeof(APPBARDATA);
            barData.lParam = ABS_AUTOHIDE;
            SHAppBarMessage(ABM_SETSTATE, &barData);
#endif
        }

        void revertTaskbarState(unsigned int& state)
        {
#if defined(_WIN64)
            APPBARDATA barData;
            barData.cbSize = sizeof(APPBARDATA);
            barData.lParam = state;
            SHAppBarMessage(ABM_SETSTATE, &barData);
#endif
        }

        int quitES(QuitMode mode)
        {
            sQuitMode = mode;

            SDL_Event quit {};
            quit.type = SDL_QUIT;
            SDL_PushEvent(&quit);
            return 0;
        }

        int quitExitCode()
        {
            return sQuitMode == QuitMode::SWITCH_PROFILE ? SWITCH_PROFILE_EXIT_CODE : 0;
        }

        int runningCommands()
        {
            return sRunningCommands.load();
        }

        void processQuitMode()
        {
            switch (sQuitMode) {
                case QuitMode::SWITCH_PROFILE: {
                    // A profile switch is not a shutdown: fire the usual quit event and run no
                    // reboot, poweroff or suspend command.
                    LOG(LogInfo) << "Switching profile";
                    Scripting::fireEvent("quit");
                    break;
                }
                case QuitMode::REBOOT: {
                    LOG(LogInfo) << "Rebooting system";
                    Scripting::fireEvent("reboot");
                    Scripting::fireEvent("quit");
                    runRebootCommand();
                    break;
                }
                case QuitMode::POWEROFF: {
                    LOG(LogInfo) << "Powering off system";
                    Scripting::fireEvent("poweroff");
                    Scripting::fireEvent("quit");
                    runPoweroffCommand();
                    break;
                }
                default: {
                    Scripting::fireEvent("quit");
                    break;
                }
            }
        }

        void emergencyShutdown()
        {
            LOG(LogError) << "Critical - Performing emergency shutdown...";
            Scripting::fireEvent("quit");

            while (Window::getInstance()->getGuiStackSize() > 1 &&
                   Window::getInstance()->peekGui() != nullptr)
                delete Window::getInstance()->peekGui();
            Window::getInstance()->deinit();
            Log::flush();

            exit(EXIT_FAILURE);
        }

    } // namespace Platform

} // namespace Utils
