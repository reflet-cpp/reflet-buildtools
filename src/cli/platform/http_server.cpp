#include "cli/platform/http_server.h"

#include "cli/platform/paths.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string_view>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
using SocketHandle = SOCKET;
constexpr SocketHandle kInvalidSock = INVALID_SOCKET;
inline void closeSock(SocketHandle s) noexcept {
  closesocket(s);
}
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using SocketHandle = int;
constexpr SocketHandle kInvalidSock = -1;
inline void closeSock(SocketHandle s) noexcept {
  close(s);
}
#endif

namespace reflet::cli {

  namespace {

    namespace fs = std::filesystem;

#if defined(_WIN32)
    struct WsaGuard {
      WsaGuard() noexcept {
        WSADATA wsa{};
        WSAStartup(MAKEWORD(2, 2), &wsa);
      }
      ~WsaGuard() noexcept {
        WSACleanup();
      }
    };
#endif

    std::string urlDecode(std::string_view in) {
      std::string out;
      out.reserve(in.size());
      auto hexVal = [](char c) noexcept -> int {
        if (c >= '0' && c <= '9') {
          return c - '0';
        }
        if (c >= 'a' && c <= 'f') {
          return 10 + (c - 'a');
        }
        if (c >= 'A' && c <= 'F') {
          return 10 + (c - 'A');
        }
        return -1;
      };
      for (std::size_t i = 0u; i < in.size(); ++i) {
        if (in[i] == '%' && i + 2u < in.size()) {
          const int hi = hexVal(in[i + 1u]);
          const int lo = hexVal(in[i + 2u]);
          if (hi >= 0 && lo >= 0) {
            out.push_back(static_cast<char>((hi << 4) | lo));
            i += 2u;
            continue;
          }
        }
        out.push_back(in[i]);
      }
      return out;
    }

    bool sendAll(SocketHandle sock, const char* data, std::size_t len) noexcept {
      std::size_t sent = 0u;
      while (sent < len) {
#if defined(_WIN32)
        const int rc = send(sock, data + sent, static_cast<int>(len - sent), 0);
#else
        const ssize_t rc = send(sock, data + sent, len - sent, MSG_NOSIGNAL);
#endif
        if (rc <= 0) {
          return false;
        }
        sent += static_cast<std::size_t>(rc);
      }
      return true;
    }

    void sendResponse(SocketHandle sock,
                      const char* status,
                      const char* content_type,
                      const char* body,
                      std::size_t body_len,
                      bool head_only) noexcept {
      std::string header;
      header.reserve(256u);
      header += "HTTP/1.1 ";
      header += status;
      header += "\r\nContent-Type: ";
      header += content_type;
      header += "\r\nContent-Length: ";
      header += std::to_string(body_len);
      header += "\r\nCache-Control: no-cache\r\nConnection: close\r\n\r\n";
      if (!sendAll(sock, header.data(), header.size())) {
        return;
      }
      if (!head_only && body_len > 0u) {
        (void)sendAll(sock, body, body_len);
      }
    }

    void handleClient(SocketHandle client, const fs::path& canonical_root) noexcept {
      char buf[4096];
      const auto n = recv(client, buf, sizeof(buf) - 1u, 0);
      if (n <= 0) {
        return;
      }
      buf[n] = '\0';

      const std::string_view req(buf, static_cast<std::size_t>(n));
      const std::size_t line_end = req.find("\r\n");
      const std::string_view first_line = (line_end == std::string_view::npos) ? req : req.substr(0u, line_end);

      const std::size_t sp1 = first_line.find(' ');
      if (sp1 == std::string_view::npos) {
        sendResponse(client, "400 Bad Request", "text/plain", "Bad Request\n", 12u, false);
        return;
      }
      const std::size_t sp2 = first_line.find(' ', sp1 + 1u);
      if (sp2 == std::string_view::npos) {
        sendResponse(client, "400 Bad Request", "text/plain", "Bad Request\n", 12u, false);
        return;
      }

      const std::string_view method = first_line.substr(0u, sp1);
      const bool head_only = (method == "HEAD");
      if (method != "GET" && !head_only) {
        sendResponse(client, "405 Method Not Allowed", "text/plain", "Method Not Allowed\n", 19u, false);
        return;
      }

      std::string_view raw_target = first_line.substr(sp1 + 1u, sp2 - sp1 - 1u);
      if (const std::size_t q = raw_target.find('?'); q != std::string_view::npos) {
        raw_target = raw_target.substr(0u, q);
      }
      std::string decoded = urlDecode(raw_target);
      if (decoded.empty() || decoded == "/") {
        decoded = "/index.html";
      }
      if (decoded.find('\0') != std::string::npos || decoded.find("..") != std::string::npos) {
        sendResponse(client, "403 Forbidden", "text/plain", "Forbidden\n", 10u, head_only);
        return;
      }
      while (!decoded.empty() && decoded.front() == '/') {
        decoded.erase(decoded.begin());
      }

      std::error_code ec;
      const fs::path candidate = fs::weakly_canonical(canonical_root / decoded, ec);
      if (ec) {
        sendResponse(client, "404 Not Found", "text/plain", "Not Found\n", 10u, head_only);
        return;
      }
      const std::string root_str = pathToUtf8(canonical_root);
      const std::string cand_str = pathToUtf8(candidate);
      if (cand_str != root_str &&
          !(cand_str.size() > root_str.size() && cand_str.compare(0u, root_str.size(), root_str) == 0 &&
            (cand_str[root_str.size()] == '/' || cand_str[root_str.size()] == '\\'))) {
        sendResponse(client, "403 Forbidden", "text/plain", "Forbidden\n", 10u, head_only);
        return;
      }
      if (!fs::is_regular_file(candidate, ec) || ec) {
        sendResponse(client, "404 Not Found", "text/plain", "Not Found\n", 10u, head_only);
        return;
      }

      std::ifstream in(candidate, std::ios::binary);
      if (!in) {
        sendResponse(client, "500 Internal Server Error", "text/plain", "Read Error\n", 11u, head_only);
        return;
      }
      std::vector<char> body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
      sendResponse(client, "200 OK", StaticHttpServer::mimeTypeForPath(candidate), body.data(), body.size(), head_only);
    }

  }  // namespace

  StaticHttpServer::~StaticHttpServer() noexcept {
    stop();
  }

  const char* StaticHttpServer::mimeTypeForPath(const fs::path& path) noexcept {
    const std::string ext = toLowerAscii(pathToUtf8(path.extension()));
    if (ext == ".html" || ext == ".htm") {
      return "text/html; charset=utf-8";
    }
    if (ext == ".js" || ext == ".mjs") {
      return "application/javascript; charset=utf-8";
    }
    if (ext == ".wasm") {
      return "application/wasm";
    }
    if (ext == ".css") {
      return "text/css; charset=utf-8";
    }
    if (ext == ".json") {
      return "application/json; charset=utf-8";
    }
    if (ext == ".webmanifest") {
      return "application/manifest+json; charset=utf-8";
    }
    if (ext == ".png") {
      return "image/png";
    }
    if (ext == ".ico") {
      return "image/x-icon";
    }
    if (ext == ".svg") {
      return "image/svg+xml";
    }
    if (ext == ".jpg" || ext == ".jpeg") {
      return "image/jpeg";
    }
    if (ext == ".fpak" || ext == ".bin" || ext == ".data") {
      return "application/octet-stream";
    }
    return "application/octet-stream";
  }

  bool StaticHttpServer::start(const fs::path& root_dir, const std::string& host, int port, std::string& err_out) {
#if defined(_WIN32)
    static WsaGuard wsa_guard;
#endif
    stop();
    std::error_code ec;
    root_dir_ = fs::weakly_canonical(root_dir, ec);
    if (ec || !fs::is_directory(root_dir_, ec)) {
      err_out = "Web build directory not found: " + pathToUtf8(root_dir);
      return false;
    }

    SocketHandle sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock == kInvalidSock) {
      err_out = "Failed to create TCP socket.";
      return false;
    }
    int opt = 1;
#if defined(_WIN32)
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));
#else
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
#endif

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(std::max(0, port)));
    if (host.empty() || host == "127.0.0.1" || host == "localhost") {
      addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    } else if (inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1) {
      closeSock(sock);
      err_out = "Invalid listen host: " + host;
      return false;
    }

    if (bind(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
      closeSock(sock);
      err_out = "Failed to bind port " + std::to_string(port) + ".";
      return false;
    }
    if (listen(sock, 16) != 0) {
      closeSock(sock);
      err_out = "Failed to listen on socket.";
      return false;
    }

    socklen_t addr_len = sizeof(addr);
    if (getsockname(sock, reinterpret_cast<sockaddr*>(&addr), &addr_len) == 0) {
      bound_port_ = static_cast<int>(ntohs(addr.sin_port));
    } else {
      bound_port_ = port;
    }

    listen_fd_ = static_cast<std::intptr_t>(sock);
    running_.store(true, std::memory_order_release);
    return true;
  }

  void StaticHttpServer::serveLoop() noexcept {
    while (running_.load(std::memory_order_acquire)) {
      const auto sock = static_cast<SocketHandle>(listen_fd_);
      if (sock == kInvalidSock) {
        break;
      }
      sockaddr_in cli{};
      socklen_t cli_len = sizeof(cli);
      SocketHandle client = accept(sock, reinterpret_cast<sockaddr*>(&cli), &cli_len);
      if (client == kInvalidSock) {
        if (!running_.load(std::memory_order_acquire)) {
          break;
        }
        continue;
      }
      handleClient(client, root_dir_);
      closeSock(client);
    }
  }

  void StaticHttpServer::stop() noexcept {
    running_.store(false, std::memory_order_release);
    const auto sock = static_cast<SocketHandle>(listen_fd_);
    listen_fd_ = static_cast<std::intptr_t>(kInvalidSock);
    if (sock != kInvalidSock) {
#if defined(_WIN32)
      shutdown(sock, SD_BOTH);
#else
      shutdown(sock, SHUT_RDWR);
#endif
      closeSock(sock);
    }
  }

}  // namespace reflet::cli
