#include "cli/platform/process.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace reflet::cli {

  namespace {

#if defined(_WIN32)
    std::wstring utf8ToWide(std::string_view s) noexcept {
      if (s.empty()) {
        return {};
      }
      const int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
      if (needed <= 0) {
        return {};
      }
      std::wstring out(static_cast<std::size_t>(needed), L'\0');
      MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed);
      return out;
    }

    std::wstring quoteWindowsArg(const std::wstring& arg) noexcept {
      if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
        return arg;
      }
      std::wstring out;
      out.push_back(L'"');
      for (std::size_t i = 0; i < arg.size(); ++i) {
        std::size_t backslashes = 0;
        while (i < arg.size() && arg[i] == L'\\') {
          ++i;
          ++backslashes;
        }
        if (i == arg.size()) {
          out.append(backslashes * 2u, L'\\');
          break;
        }
        if (arg[i] == L'"') {
          out.append(backslashes * 2u + 1u, L'\\');
          out.push_back(L'"');
        } else {
          out.append(backslashes, L'\\');
          out.push_back(arg[i]);
        }
      }
      out.push_back(L'"');
      return out;
    }
#endif

  }  // namespace

  ProcessResult runProcess(const std::vector<std::string>& args, const ProcessOptions& opts) noexcept {
    ProcessResult result;
    if (args.empty() || args[0].empty()) {
      return result;
    }

#if defined(_WIN32)
    std::wstring cmdline;
    for (std::size_t i = 0; i < args.size(); ++i) {
      if (i > 0) {
        cmdline.push_back(L' ');
      }
      cmdline += quoteWindowsArg(utf8ToWide(args[i]));
    }

    std::wstring wcwd = utf8ToWide(opts.cwd);
    const wchar_t* cwd_ptr = wcwd.empty() ? nullptr : wcwd.c_str();

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE in_r = nullptr;
    HANDLE in_w = nullptr;
    HANDLE out_r = nullptr;
    HANDLE out_w = nullptr;
    HANDLE err_r = nullptr;
    HANDLE err_w = nullptr;
    HANDLE nul_in = nullptr;

    STARTUPINFOEXW siex{};
    STARTUPINFOW& si = siex.StartupInfo;
    si.cb = sizeof(si);
    DWORD creation_flags = 0;
    LPPROC_THREAD_ATTRIBUTE_LIST attr_list = nullptr;
    std::vector<std::uint8_t> attr_buf;
    std::vector<HANDLE> inherit_handles;

    if (!opts.inherit_stdio) {
      si.dwFlags |= STARTF_USESTDHANDLES;
      if (!CreatePipe(&out_r, &out_w, &sa, 0)) {
        return result;
      }
      SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);
      si.hStdOutput = out_w;
      inherit_handles.push_back(out_w);

      if (opts.merge_stderr) {
        si.hStdError = out_w;
      } else {
        if (!CreatePipe(&err_r, &err_w, &sa, 0)) {
          CloseHandle(out_r);
          CloseHandle(out_w);
          return result;
        }
        SetHandleInformation(err_r, HANDLE_FLAG_INHERIT, 0);
        si.hStdError = err_w;
        inherit_handles.push_back(err_w);
      }

      if (!opts.stdin_data.empty()) {
        if (!CreatePipe(&in_r, &in_w, &sa, 0)) {
          CloseHandle(out_r);
          CloseHandle(out_w);
          if (err_r) {
            CloseHandle(err_r);
          }
          if (err_w) {
            CloseHandle(err_w);
          }
          return result;
        }
        SetHandleInformation(in_w, HANDLE_FLAG_INHERIT, 0);
        si.hStdInput = in_r;
        inherit_handles.push_back(in_r);
      } else {
        nul_in = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING,
                             FILE_ATTRIBUTE_NORMAL, nullptr);
        if (nul_in != INVALID_HANDLE_VALUE) {
          si.hStdInput = nul_in;
          inherit_handles.push_back(nul_in);
        } else {
          nul_in = nullptr;
          si.hStdInput = nullptr;
        }
      }

      // Restrict handle inheritance strictly to our explicit stdio handles so
      // detached grandchildren (e.g. adb server) never hold parent/CTest pipes open.
      if (!inherit_handles.empty()) {
        SIZE_T attr_size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &attr_size);
        if (attr_size > 0) {
          attr_buf.resize(attr_size);
          attr_list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attr_buf.data());
          if (InitializeProcThreadAttributeList(attr_list, 1, 0, &attr_size) &&
              UpdateProcThreadAttribute(attr_list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit_handles.data(),
                                        inherit_handles.size() * sizeof(HANDLE), nullptr, nullptr)) {
            si.cb = sizeof(STARTUPINFOEXW);
            siex.lpAttributeList = attr_list;
            creation_flags |= EXTENDED_STARTUPINFO_PRESENT;
          } else {
            DeleteProcThreadAttributeList(attr_list);
            attr_list = nullptr;
          }
        }
      }
    }

    std::vector<std::pair<std::wstring, std::optional<std::wstring>>> saved_env;
    for (const auto& [k, v] : opts.env_overrides) {
      const std::wstring wk = utf8ToWide(k);
      const DWORD old_len = GetEnvironmentVariableW(wk.c_str(), nullptr, 0);
      std::optional<std::wstring> old_val;
      if (old_len > 0) {
        std::wstring buf(static_cast<std::size_t>(old_len), L'\0');
        const DWORD w = GetEnvironmentVariableW(wk.c_str(), buf.data(), old_len);
        if (w > 0) {
          buf.resize(static_cast<std::size_t>(w));
          old_val = std::move(buf);
        }
      }
      saved_env.emplace_back(wk, std::move(old_val));
      const std::wstring wv = utf8ToWide(v);
      SetEnvironmentVariableW(wk.c_str(), wv.c_str());
    }

    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(nullptr, cmdline.data(), nullptr, nullptr, opts.inherit_stdio ? FALSE : TRUE,
                                   creation_flags, nullptr, cwd_ptr, &si, &pi);

    if (attr_list) {
      DeleteProcThreadAttributeList(attr_list);
    }

    for (const auto& [wk, old_val] : saved_env) {
      SetEnvironmentVariableW(wk.c_str(), old_val ? old_val->c_str() : nullptr);
    }

    if (out_w) {
      CloseHandle(out_w);
    }
    if (err_w) {
      CloseHandle(err_w);
    }
    if (in_r) {
      CloseHandle(in_r);
    }
    if (nul_in) {
      CloseHandle(nul_in);
    }

    if (!ok) {
      if (out_r) {
        CloseHandle(out_r);
      }
      if (err_r) {
        CloseHandle(err_r);
      }
      if (in_w) {
        CloseHandle(in_w);
      }
      return result;
    }
    result.launched = true;

    if (in_w) {
      DWORD written = 0;
      const char* p = opts.stdin_data.data();
      std::size_t rem = opts.stdin_data.size();
      while (rem > 0) {
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(rem, 65536u));
        if (!WriteFile(in_w, p, chunk, &written, nullptr) || written == 0) {
          break;
        }
        p += written;
        rem -= written;
      }
      CloseHandle(in_w);
    }

    if (!opts.inherit_stdio) {
      auto drainHandle = [](HANDLE h, std::string& dst) {
        char buf[4096];
        DWORD avail = 0;
        while (PeekNamedPipe(h, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
          DWORD got = 0;
          if (!ReadFile(h, buf, std::min<DWORD>(avail, sizeof(buf)), &got, nullptr) || got == 0) {
            break;
          }
          dst.append(buf, got);
        }
      };
      while (WaitForSingleObject(pi.hProcess, 10) == WAIT_TIMEOUT) {
        if (out_r) {
          drainHandle(out_r, result.stdout_text);
        }
        if (err_r) {
          drainHandle(err_r, result.stderr_text);
        }
      }
      // Use non-blocking PeekNamedPipe draining after exit so detached grandchild
      // daemons (e.g. adb server) that inherited stdout/stderr cannot hang us.
      if (out_r) {
        drainHandle(out_r, result.stdout_text);
        CloseHandle(out_r);
      }
      if (err_r) {
        drainHandle(err_r, result.stderr_text);
        CloseHandle(err_r);
      }
    } else {
      WaitForSingleObject(pi.hProcess, INFINITE);
    }

    DWORD exit_code = 1;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    result.exit_code = static_cast<int>(exit_code);
    return result;
#else
    int in_pipe[2] = {-1, -1};
    int out_pipe[2] = {-1, -1};
    int err_pipe[2] = {-1, -1};

    if (!opts.inherit_stdio) {
      if (::pipe(out_pipe) != 0) {
        return result;
      }
      if (!opts.merge_stderr && ::pipe(err_pipe) != 0) {
        ::close(out_pipe[0]);
        ::close(out_pipe[1]);
        return result;
      }
      if (!opts.stdin_data.empty() && ::pipe(in_pipe) != 0) {
        ::close(out_pipe[0]);
        ::close(out_pipe[1]);
        if (err_pipe[0] != -1) {
          ::close(err_pipe[0]);
          ::close(err_pipe[1]);
        }
        return result;
      }
    }

    std::vector<char*> argv_ptrs;
    argv_ptrs.reserve(args.size() + 1u);
    for (const auto& a : args) {
      argv_ptrs.push_back(const_cast<char*>(a.c_str()));
    }
    argv_ptrs.push_back(nullptr);

    const pid_t pid = ::fork();
    if (pid < 0) {
      for (int* p : {in_pipe, out_pipe, err_pipe}) {
        if (p[0] != -1) {
          ::close(p[0]);
        }
        if (p[1] != -1) {
          ::close(p[1]);
        }
      }
      return result;
    }

    if (pid == 0) {
      if (!opts.cwd.empty() && ::chdir(opts.cwd.c_str()) != 0) {
        ::_exit(126);
      }
      for (const auto& [k, v] : opts.env_overrides) {
        ::setenv(k.c_str(), v.c_str(), 1);
      }
      if (!opts.inherit_stdio) {
        if (in_pipe[0] != -1) {
          ::dup2(in_pipe[0], STDIN_FILENO);
          ::close(in_pipe[0]);
          ::close(in_pipe[1]);
        }
        ::dup2(out_pipe[1], STDOUT_FILENO);
        if (opts.merge_stderr) {
          ::dup2(out_pipe[1], STDERR_FILENO);
        } else {
          ::dup2(err_pipe[1], STDERR_FILENO);
          ::close(err_pipe[0]);
          ::close(err_pipe[1]);
        }
        ::close(out_pipe[0]);
        ::close(out_pipe[1]);
      }
      ::execvp(argv_ptrs[0], argv_ptrs.data());
      ::_exit(errno == ENOENT ? 127 : 126);
    }

    result.launched = true;
    if (!opts.inherit_stdio) {
      if (in_pipe[0] != -1) {
        ::close(in_pipe[0]);
      }
      ::close(out_pipe[1]);
      if (err_pipe[1] != -1) {
        ::close(err_pipe[1]);
      }

      auto setNonBlock = [](int fd) {
        if (fd != -1) {
          const int flags = ::fcntl(fd, F_GETFL, 0);
          if (flags >= 0) {
            ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
          }
        }
      };
      setNonBlock(in_pipe[1]);
      setNonBlock(out_pipe[0]);
      setNonBlock(err_pipe[0]);

      std::size_t stdin_pos = 0;
      char buf[4096];

      while (in_pipe[1] != -1 || out_pipe[0] != -1 || err_pipe[0] != -1) {
        struct pollfd fds[3]{};
        nfds_t count = 0;
        int idx_in = -1;
        int idx_out = -1;
        int idx_err = -1;
        if (in_pipe[1] != -1) {
          idx_in = static_cast<int>(count);
          fds[count++] = {in_pipe[1], POLLOUT, 0};
        }
        if (out_pipe[0] != -1) {
          idx_out = static_cast<int>(count);
          fds[count++] = {out_pipe[0], POLLIN, 0};
        }
        if (err_pipe[0] != -1) {
          idx_err = static_cast<int>(count);
          fds[count++] = {err_pipe[0], POLLIN, 0};
        }

        const int pr = ::poll(fds, count, -1);
        if (pr < 0) {
          if (errno == EINTR) {
            continue;
          }
          break;
        }

        if (idx_in >= 0 && (fds[idx_in].revents & (POLLOUT | POLLERR | POLLHUP)) != 0) {
          if ((fds[idx_in].revents & (POLLERR | POLLHUP)) != 0 || stdin_pos >= opts.stdin_data.size()) {
            ::close(in_pipe[1]);
            in_pipe[1] = -1;
          } else {
            const ssize_t w =
                ::write(in_pipe[1], opts.stdin_data.data() + stdin_pos, opts.stdin_data.size() - stdin_pos);
            if (w > 0) {
              stdin_pos += static_cast<std::size_t>(w);
              if (stdin_pos >= opts.stdin_data.size()) {
                ::close(in_pipe[1]);
                in_pipe[1] = -1;
              }
            } else if (w < 0 && errno != EAGAIN && errno != EINTR) {
              ::close(in_pipe[1]);
              in_pipe[1] = -1;
            }
          }
        }

        auto readFd = [&](int& fd, std::string& dst) {
          const ssize_t r = ::read(fd, buf, sizeof(buf));
          if (r > 0) {
            dst.append(buf, static_cast<std::size_t>(r));
          } else if (r == 0 || (r < 0 && errno != EAGAIN && errno != EINTR)) {
            ::close(fd);
            fd = -1;
          }
        };

        if (idx_out >= 0 && (fds[idx_out].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
          readFd(out_pipe[0], result.stdout_text);
        }
        if (idx_err >= 0 && (fds[idx_err].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
          readFd(err_pipe[0], result.stderr_text);
        }
      }

      if (in_pipe[1] != -1) {
        ::close(in_pipe[1]);
      }
      if (out_pipe[0] != -1) {
        ::close(out_pipe[0]);
      }
      if (err_pipe[0] != -1) {
        ::close(err_pipe[0]);
      }
    }

    int status = 0;
    while (::waitpid(pid, &status, 0) < 0) {
      if (errno != EINTR) {
        result.exit_code = -1;
        return result;
      }
    }
    if (WIFEXITED(status)) {
      result.exit_code = WEXITSTATUS(status);
      if (result.exit_code == 127) {
        result.launched = false;
      }
    } else if (WIFSIGNALED(status)) {
      result.exit_code = 128 + WTERMSIG(status);
    } else {
      result.exit_code = -1;
    }
    return result;
#endif
  }

  std::string formatCommand(const std::vector<std::string>& args) {
    std::string out;
    for (std::size_t i = 0; i < args.size(); ++i) {
      if (i > 0) {
        out.push_back(' ');
      }
      const std::string& a = args[i];
      if (a.find_first_of(" \t\"") != std::string::npos) {
        out.push_back('"');
        out += a;
        out.push_back('"');
      } else {
        out += a;
      }
    }
    return out;
  }

}  // namespace reflet::cli
