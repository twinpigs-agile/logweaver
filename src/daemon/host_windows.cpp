// File: src/daemon/host_windows.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "host.hpp"
#include "../platform/paths.hpp"

#include <charconv>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winsvc.h>


namespace logweaver::impl::daemon {

    namespace {

        bool event_log(void*, Level level, const char* message) noexcept
        {
            const Message bounded("%s", message);
            wchar_t wide[sizeof bounded.text];
            if (!MultiByteToWideChar(CP_UTF8, 0, bounded.text, -1, wide, static_cast<int>(std::size(wide))))
                return false;
            const auto source = RegisterEventSourceW(nullptr, L"LogWeaver");
            if (!source)
                return false;
            const WORD type = level == Level::error ? EVENTLOG_ERROR_TYPE :
                              level == Level::warning ? EVENTLOG_WARNING_TYPE : EVENTLOG_INFORMATION_TYPE;
            const wchar_t* strings[]{wide};
            const bool sent = ReportEventW(source, type, 0, 1, nullptr, 1, 0, strings, nullptr) != FALSE;
            DeregisterEventSource(source);
            return sent;
        }

        Destination destination_for(Execution mode) noexcept
        {
            return target_for(mode) == Target::event_log ? Destination{nullptr, event_log} : Destination{};
        }

        [[noreturn]] void fail(const char* operation)
        {
            throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), operation);
        }

        struct Handle {
            HANDLE value{};
            ~Handle()
            {
                if (value && value != INVALID_HANDLE_VALUE)
                    CloseHandle(value);
            }
        };

        // Control callbacks can run on system threads until process exit.
        // Keep these two handles valid even while the main thread unwinds.
        HANDLE interrupted{};
        HANDLE finished{};
        SERVICE_STATUS_HANDLE service{};
        Run service_run{};
        int service_result = failure;

        BOOL WINAPI console_control(DWORD code)
        {
            switch (code) {
            case CTRL_C_EVENT:
            case CTRL_BREAK_EVENT:
                return SetEvent(interrupted);
            case CTRL_CLOSE_EVENT:
            case CTRL_LOGOFF_EVENT:
            case CTRL_SHUTDOWN_EVENT:
                SetEvent(interrupted);
                WaitForSingleObject(finished, INFINITE);
                return TRUE;
            default:
                return FALSE;
            }
        }

        DWORD WINAPI service_control(DWORD code, DWORD, void*, void*)
        {
            switch (code) {
            case SERVICE_CONTROL_STOP:
            case SERVICE_CONTROL_SHUTDOWN:
                return SetEvent(interrupted) ? NO_ERROR : GetLastError();
            case SERVICE_CONTROL_INTERROGATE:
                return NO_ERROR;
            default:
                return ERROR_CALL_NOT_IMPLEMENTED;
            }
        }

        void report_service(DWORD phase, int result = success)
        {
            SERVICE_STATUS status{};
            status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
            status.dwCurrentState = phase;
            if (phase == SERVICE_RUNNING)
                status.dwControlsAccepted = SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN;
            if (phase == SERVICE_START_PENDING || phase == SERVICE_STOP_PENDING) {
                status.dwCheckPoint = 1;
                status.dwWaitHint = 30000;
            }
            if (result != success) {
                status.dwWin32ExitCode = ERROR_SERVICE_SPECIFIC_ERROR;
                status.dwServiceSpecificExitCode = result;
            }
            if (!SetServiceStatus(service, &status))
                fail("report service status");
        }

        std::wstring event_name(HANDLE file)
        {
            BY_HANDLE_FILE_INFORMATION info{};
            if (!GetFileInformationByHandle(file, &info))
                fail("identify instance lock");
            if (info.nNumberOfLinks != 1 || info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
                throw std::runtime_error("Invalid instance lock");
            return L"Global\\LogWeaver-stop-" + std::to_wstring(info.dwVolumeSerialNumber)
                   + L"-" + std::to_wstring(info.nFileIndexHigh)
                   + L"-" + std::to_wstring(info.nFileIndexLow);
        }

        int control(Command command)
        {
            Handle file{CreateFileW(control_path().c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                    nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
            if (file.value == INVALID_HANDLE_VALUE) {
                const auto error = GetLastError();
                if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
                    return report_status(command, false);
                fail("open instance lock");
            }
            Handle event{OpenEventW(command == Command::stop ? EVENT_MODIFY_STATE : SYNCHRONIZE,
                                    FALSE, event_name(file.value).c_str())};
            if (!event.value) {
                if (GetLastError() == ERROR_FILE_NOT_FOUND)
                    return report_status(command, false);
                fail("open stop event");
            }
            if (command == Command::stop && !SetEvent(event.value))
                fail("request shutdown");
            return report_status(command, true);
        }

        // The same executable is on both ends. A single bounded reply is
        // independent of all output written to the standard streams.
        struct StartupReply {
            int code;
            char detail[512];
        };

        struct Startup {
            Handle pipe;

            bool report(int code, const char* detail = "") noexcept
            {
                StartupReply reply{code, {}};
                std::snprintf(reply.detail, sizeof(reply.detail), "%s", detail);
                DWORD sent{};
                const bool complete = WriteFile(pipe.value, &reply, sizeof(reply), &sent, nullptr) &&
                                      sent == sizeof(reply);
                CloseHandle(pipe.value);
                pipe.value = nullptr;
                return complete;
            }
        };

    } // namespace

    struct Host::State {
        HANDLE file;
        Startup* startup;
        std::wstring name{};
        Handle stop{};
    };

    void Host::prepare()
    {
        state.name = event_name(state.file);
    }

    void Host::ready()
    {
        state.stop.value = CreateEventW(nullptr, TRUE, FALSE, state.name.c_str());
        if (!state.stop.value)
            fail("create stop event");
        if (GetLastError() == ERROR_ALREADY_EXISTS)
            throw std::runtime_error("Stop event is still in use");
        if (service) {
            report_service(SERVICE_RUNNING);
        } else if (state.startup) {
            if (!state.startup->report(success))
                throw std::runtime_error("Cannot notify background launcher");
        } else {
            std::puts("logweaverd is running");
            std::fflush(stdout);
        }
    }

    bool Host::wait_for_stop(std::chrono::milliseconds timeout)
    {
        const HANDLE events[]{interrupted, state.stop.value};
        const auto ms = timeout.count() < 0 ? INFINITE : static_cast<DWORD>(timeout.count());
        const auto result = WaitForMultipleObjects(2, events, FALSE, ms);
        if (result == WAIT_TIMEOUT)
            return false;
        if (result != WAIT_OBJECT_0 && result != WAIT_OBJECT_0 + 1)
            fail("wait for shutdown");
        if (service)
            report_service(SERVICE_STOP_PENDING);
        return true;
    }

    namespace {

        int serve(Run run, Destination output, Startup* startup = nullptr)
        {
            const auto path = control_path();
            std::filesystem::create_directories(path.parent_path());
            // Exactly one writer, including during startup and teardown.
            // Controllers can read the file identity across Windows sessions.
            Handle file{CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ,
                                    nullptr, OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
            if (file.value == INVALID_HANDLE_VALUE) {
                if (GetLastError() == ERROR_SHARING_VIOLATION) {
                    if (!startup && !service)
                        std::fputs("logweaverd is already running\n", stderr);
                    else
                        output.write(Level::error, "already running");
                    return already_running;
                }
                fail("open instance lock");
            }
            Host::State state{file.value, startup};
            Host instance{state, output};
            return run(instance);
        }

        void WINAPI service_main(DWORD, wchar_t** argv)
        {
            const auto output = destination_for(Execution::windows_service);
            service = RegisterServiceCtrlHandlerExW(argv[0], service_control, nullptr);
            if (!service) {
                output.write(Level::error, "cannot register service control handler");
                return;
            }
            try {
                report_service(SERVICE_START_PENDING);
                service_result = serve(service_run, output);
            } catch (const std::exception& error) {
                output.write(Level::error, error.what());
                service_result = failure;
            }
            try {
                report_service(SERVICE_STOPPED, service_result);
            } catch (const std::exception& error) {
                output.write(Level::error, error.what());
                service_result = failure;
            }
        }

        // Restrict inheritance to the startup pipe and NUL, even if the
        // launcher itself inherited redirected console or test runner handles.
        struct Attributes {
            std::vector<std::byte> storage;
            LPPROC_THREAD_ATTRIBUTE_LIST list{};
            ~Attributes()
            {
                if (list)
                    DeleteProcThreadAttributeList(list);
            }

            void initialize(HANDLE (&handles)[2])
            {
                SIZE_T size{};
                InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
                storage.resize(size);
                auto memory = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
                if (!InitializeProcThreadAttributeList(memory, 1, 0, &size))
                    fail("initialize process attributes");
                list = memory;
                if (!UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                               handles, sizeof(handles), nullptr, nullptr))
                    fail("select startup handles");
            }
        };

        int background()
        {
            Handle input;
            PROCESS_INFORMATION process{};
            {
                SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
                Handle output;
                if (!CreatePipe(&input.value, &output.value, &security, 0))
                    fail("create startup pipe");
                Handle null{CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                        &security, OPEN_EXISTING, 0, nullptr)};
                if (null.value == INVALID_HANDLE_VALUE)
                    fail("redirect standard streams");

                HANDLE handles[]{output.value, null.value};
                Attributes attributes;
                attributes.initialize(handles);
                STARTUPINFOEXW startup{};
                startup.StartupInfo.cb = sizeof(startup);
                startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
                startup.StartupInfo.hStdInput = null.value;
                startup.StartupInfo.hStdOutput = startup.StartupInfo.hStdError = null.value;
                startup.lpAttributeList = attributes.list;
                const auto image = platform::executable_path();
                auto line = L"\"" + image.native() + L"\" --foreground --startup-pipe=" +
                            std::to_wstring(reinterpret_cast<std::uintptr_t>(output.value));
                if (!CreateProcessW(image.c_str(), line.data(), nullptr, nullptr, TRUE,
                                    CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr,
                                    &startup.StartupInfo, &process))
                    fail("start background process");
            }
            CloseHandle(process.hThread);
            Handle child{process.hProcess};
            StartupReply reply{};
            DWORD count{};
            if (!ReadFile(input.value, &reply, sizeof(reply), &count, nullptr) || count != sizeof(reply)) {
                std::fputs("logweaverd: child exited before reporting startup\n", stderr);
                return failure;
            }
            if (reply.code == success)
                return success;
            std::fprintf(stderr, "logweaverd: %.*s\n", static_cast<int>(sizeof(reply.detail)), reply.detail);
            return reply.code == already_running ? already_running : failure;
        }

    } // namespace

    static int launch(Command command, Run run, Startup* startup)
    {
        if (command == Command::status || command == Command::stop)
            return control(command);
        if (command == Command::background)
            return background();

        interrupted = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        finished = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!interrupted || !finished)
            fail("create host events");
        if (command == Command::automatic) {
            service_run = run;
            wchar_t name[] = L"LogWeaver";
            SERVICE_TABLE_ENTRYW table[]{{name, service_main}, {}};
            if (StartServiceCtrlDispatcherW(table))
                return service_result;
            if (GetLastError() != ERROR_FAILED_SERVICE_CONTROLLER_CONNECT)
                fail("connect to service controller");
        }

        if (!SetConsoleCtrlHandler(console_control, TRUE))
            fail("register console handler");
        struct Completion {
            ~Completion() { SetEvent(finished); }
        } completion;
        const auto mode = startup ? Execution::windows_background : Execution::foreground;
        return serve(run, destination_for(mode), startup);
    }

    int host(Command command, Run run)
    {
        return launch(command, run, nullptr);
    }

    int background_child(std::string_view pipe, Run run)
    {
        std::uintptr_t value{};
        const auto end = pipe.data() + pipe.size();
        const auto parsed = std::from_chars(pipe.data(), end, value);
        if (parsed.ec != std::errc{} || parsed.ptr != end || !value)
            return usage;
        const auto handle = reinterpret_cast<HANDLE>(value);
        DWORD flags{};
        if (!GetHandleInformation(handle, &flags) || !(flags & HANDLE_FLAG_INHERIT) ||
            GetFileType(handle) != FILE_TYPE_PIPE)
            return usage;

        Startup startup{{handle}};
        try {
            if (!SetHandleInformation(handle, HANDLE_FLAG_INHERIT, 0))
                fail("protect startup pipe");
            const auto result = launch(Command::foreground, run, &startup);
            if (startup.pipe.value) {
                const auto duplicate = result == already_running;
                startup.report(duplicate ? already_running : failure,
                               duplicate ? "already running" : "startup failed");
                return duplicate ? already_running : failure;
            }
            return result;
        } catch (const std::exception& error) {
            destination_for(Execution::windows_background).write(Level::error, error.what());
            if (startup.pipe.value)
                startup.report(failure, error.what());
            return failure;
        }
    }

} // namespace logweaver::impl::daemon
