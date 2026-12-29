#include "compiler/driver/process_runner.h"

#include <array>
#include <cerrno>
#include <cstring>

#if defined(_WIN32)
#include <windows.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace reflet::compiler {

#if defined(_WIN32)

  namespace {

    std::wstring utf8ToWide(const std::string& input) {
      if (input.empty()) {
        return {};
      }
      const int len = MultiByteToWideChar(CP_UTF8, 0, input.data(), static_cast<int>(input.size()), nullptr, 0);
      if (len <= 0) {
        return {};
      }
      std::wstring out(static_cast<std::size_t>(len), L'\0');
      MultiByteToWideChar(CP_UTF8, 0, input.data(), static_cast<int>(input.size()), out.data(), len);
      return out;
    }

    // Standard Windows CommandLineToArgvW-compatible argument quoting.
    void appendQuotedArg(std::wstring& cmdline, const std::wstring& arg) {
      if (!cmdline.empty()) {
        cmdline.push_back(L' ');
      }
      const bool need_quotes = arg.empty() || arg.find_first_of(L" \t\n\v\"") != std::wstring::npos;
      if (!need_quotes) {
        cmdline += arg;
        return;
      }
      cmdline.push_back(L'"');
      std::size_t backslashes = 0;
      for (const wchar_t ch : arg) {
        if (ch == L'\\') {
          ++backslashes;
          continue;
        }
        if (ch == L'"') {
          cmdline.append(backslashes * 2u + 1u, L'\\');
          cmdline.push_back(L'"');
        } else {
          cmdline.append(backslashes, L'\\');
          cmdline.push_back(ch);
        }
        backslashes = 0;
      }
      cmdline.append(backslashes * 2u, L'\\');
      cmdline.push_back(L'"');
    }

    struct PipeReadContext {
      HANDLE handle{INVALID_HANDLE_VALUE};
      std::string output;
    };

    DWORD WINAPI readPipeThread(LPVOID param) {
      auto* ctx = static_cast<PipeReadContext*>(param);
      std::array<char, 4096> buf{};
      DWORD bytes_read = 0;
      while (ReadFile(ctx->handle, buf.data(), static_cast<DWORD>(buf.size()), &bytes_read, nullptr) &&
             bytes_read > 0) {
        ctx->output.append(buf.data(), bytes_read);
      }
      return 0;
    }

  }  // namespace

  ProcessResult runProcess(const std::vector<std::string>& argv, bool capture_output) {
    ProcessResult result;
    if (argv.empty() || argv[0].empty()) {
      result.launch_error = "Empty command line";
      return result;
    }

    std::wstring cmdline;
    for (const auto& arg : argv) {
      appendQuotedArg(cmdline, utf8ToWide(arg));
    }

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE stdout_read = nullptr;
    HANDLE stdout_write = nullptr;
    HANDLE stderr_read = nullptr;
    HANDLE stderr_write = nullptr;

    STARTUPINFOW si{};
    si.cb = sizeof(si);

    if (capture_output) {
      if (!CreatePipe(&stdout_read, &stdout_write, &sa, 0) || !CreatePipe(&stderr_read, &stderr_write, &sa, 0)) {
        result.launch_error = "CreatePipe failed";
        if (stdout_read)
          CloseHandle(stdout_read);
        if (stdout_write)
          CloseHandle(stdout_write);
        if (stderr_read)
          CloseHandle(stderr_read);
        if (stderr_write)
          CloseHandle(stderr_write);
        return result;
      }
      SetHandleInformation(stdout_read, HANDLE_FLAG_INHERIT, 0);
      SetHandleInformation(stderr_read, HANDLE_FLAG_INHERIT, 0);
      si.dwFlags |= STARTF_USESTDHANDLES;
      si.hStdOutput = stdout_write;
      si.hStdError = stderr_write;
      si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    }

    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(nullptr, cmdline.data(), nullptr, nullptr, capture_output ? TRUE : FALSE, 0, nullptr,
                                   nullptr, &si, &pi);
    if (stdout_write)
      CloseHandle(stdout_write);
    if (stderr_write)
      CloseHandle(stderr_write);

    if (!ok) {
      result.launch_error = "CreateProcessW failed for '" + argv[0] + "'";
      if (stdout_read)
        CloseHandle(stdout_read);
      if (stderr_read)
        CloseHandle(stderr_read);
      return result;
    }

    if (capture_output) {
      PipeReadContext out_ctx{stdout_read, {}};
      PipeReadContext err_ctx{stderr_read, {}};
      HANDLE err_thread = CreateThread(nullptr, 0, readPipeThread, &err_ctx, 0, nullptr);
      readPipeThread(&out_ctx);
      if (err_thread) {
        WaitForSingleObject(err_thread, INFINITE);
        CloseHandle(err_thread);
      }
      CloseHandle(stdout_read);
      CloseHandle(stderr_read);
      result.stdout_text = std::move(out_ctx.output);
      result.stderr_text = std::move(err_ctx.output);
    }

    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exit_code = 1;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    result.exit_code = static_cast<int>(exit_code);

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return result;
  }

#else

  namespace {

    void closeFd(int& fd) noexcept {
      if (fd >= 0) {
        close(fd);
        fd = -1;
      }
    }

    bool readAllFromFd(int fd, std::string& dst, bool& eof) {
      std::array<char, 4096> buf{};
      for (;;) {
        const ssize_t n = read(fd, buf.data(), buf.size());
        if (n > 0) {
          dst.append(buf.data(), static_cast<std::size_t>(n));
          continue;
        }
        if (n == 0) {
          eof = true;
          return true;
        }
        if (errno == EINTR) {
          continue;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
          return true;
        }
        eof = true;
        return false;
      }
    }

  }  // namespace

  ProcessResult runProcess(const std::vector<std::string>& argv, bool capture_output) {
    ProcessResult result;
    if (argv.empty() || argv[0].empty()) {
      result.launch_error = "Empty command line";
      return result;
    }

    int stdout_pipe[2] = {-1, -1};
    int stderr_pipe[2] = {-1, -1};
    int exec_err_pipe[2] = {-1, -1};

    if (pipe(exec_err_pipe) != 0) {
      result.launch_error = std::string("pipe failed: ") + std::strerror(errno);
      return result;
    }
    fcntl(exec_err_pipe[0], F_SETFD, FD_CLOEXEC);
    fcntl(exec_err_pipe[1], F_SETFD, FD_CLOEXEC);

    if (capture_output) {
      if (pipe(stdout_pipe) != 0 || pipe(stderr_pipe) != 0) {
        result.launch_error = std::string("pipe failed: ") + std::strerror(errno);
        closeFd(exec_err_pipe[0]);
        closeFd(exec_err_pipe[1]);
        closeFd(stdout_pipe[0]);
        closeFd(stdout_pipe[1]);
        closeFd(stderr_pipe[0]);
        closeFd(stderr_pipe[1]);
        return result;
      }
    }

    std::vector<char*> c_argv;
    c_argv.reserve(argv.size() + 1u);
    for (const auto& arg : argv) {
      c_argv.push_back(const_cast<char*>(arg.c_str()));
    }
    c_argv.push_back(nullptr);

    const pid_t pid = fork();
    if (pid < 0) {
      result.launch_error = std::string("fork failed: ") + std::strerror(errno);
      closeFd(exec_err_pipe[0]);
      closeFd(exec_err_pipe[1]);
      closeFd(stdout_pipe[0]);
      closeFd(stdout_pipe[1]);
      closeFd(stderr_pipe[0]);
      closeFd(stderr_pipe[1]);
      return result;
    }

    if (pid == 0) {
      closeFd(exec_err_pipe[0]);
      if (capture_output) {
        closeFd(stdout_pipe[0]);
        closeFd(stderr_pipe[0]);
        dup2(stdout_pipe[1], STDOUT_FILENO);
        dup2(stderr_pipe[1], STDERR_FILENO);
        closeFd(stdout_pipe[1]);
        closeFd(stderr_pipe[1]);
      }
      execvp(c_argv[0], c_argv.data());
      const int err = errno;
      const ssize_t ignored = write(exec_err_pipe[1], &err, sizeof(err));
      (void)ignored;
      closeFd(exec_err_pipe[1]);
      _exit(127);
    }

    closeFd(exec_err_pipe[1]);
    closeFd(stdout_pipe[1]);
    closeFd(stderr_pipe[1]);

    int exec_errno = 0;
    const ssize_t err_bytes = read(exec_err_pipe[0], &exec_errno, sizeof(exec_errno));
    closeFd(exec_err_pipe[0]);

    if (capture_output) {
      fcntl(stdout_pipe[0], F_SETFL, O_NONBLOCK);
      fcntl(stderr_pipe[0], F_SETFL, O_NONBLOCK);
      bool out_eof = false;
      bool err_eof = false;
      while (!out_eof || !err_eof) {
        std::array<struct pollfd, 2> fds{};
        nfds_t nfds = 0;
        if (!out_eof) {
          fds[nfds++] = {stdout_pipe[0], POLLIN, 0};
        }
        if (!err_eof) {
          fds[nfds++] = {stderr_pipe[0], POLLIN, 0};
        }
        const int prc = poll(fds.data(), nfds, -1);
        if (prc < 0) {
          if (errno == EINTR) {
            continue;
          }
          break;
        }
        for (nfds_t i = 0; i < nfds; ++i) {
          if (fds[i].revents & (POLLIN | POLLHUP | POLLERR)) {
            if (fds[i].fd == stdout_pipe[0]) {
              readAllFromFd(stdout_pipe[0], result.stdout_text, out_eof);
            } else if (fds[i].fd == stderr_pipe[0]) {
              readAllFromFd(stderr_pipe[0], result.stderr_text, err_eof);
            }
          }
        }
      }
      closeFd(stdout_pipe[0]);
      closeFd(stderr_pipe[0]);
    }

    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
      if (errno != EINTR) {
        result.launch_error = std::string("waitpid failed: ") + std::strerror(errno);
        return result;
      }
    }

    if (err_bytes == static_cast<ssize_t>(sizeof(exec_errno)) && exec_errno != 0) {
      result.launch_error = "Failed to execute '" + argv[0] + "': " + std::strerror(exec_errno);
      result.exit_code = 127;
      return result;
    }

    if (WIFEXITED(status)) {
      result.exit_code = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
      result.exit_code = 128 + WTERMSIG(status);
    } else {
      result.exit_code = -1;
    }
    return result;
  }

#endif

}  // namespace reflet::compiler
