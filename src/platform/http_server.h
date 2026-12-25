#pragma once

/// @file http_server.h
/// @brief Lightweight cross-platform static HTTP/1.1 server for `reflet run --platform web`.

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>

namespace reflet::cli {

  class StaticHttpServer {
   public:
    StaticHttpServer() noexcept = default;
    ~StaticHttpServer() noexcept;

    StaticHttpServer(const StaticHttpServer&) = delete;
    StaticHttpServer& operator=(const StaticHttpServer&) = delete;

    /// @brief Binds to @p host:@p port (port 0 chooses an ephemeral port) and stores @p root_dir.
    [[nodiscard]] bool start(const std::filesystem::path& root_dir,
                             const std::string& host,
                             int port,
                             std::string& err_out);

    /// @brief Returns the actual bound TCP port (useful when started with port 0).
    [[nodiscard]] int port() const noexcept {
      return bound_port_;
    }

    /// @brief Runs the accept/serve loop until `stop()` is called.
    void serveLoop() noexcept;

    /// @brief Stops the server and closes the listening socket.
    void stop() noexcept;

    /// @brief Maps a file extension (e.g. ".wasm") to its HTTP Content-Type header value.
    [[nodiscard]] static const char* mimeTypeForPath(const std::filesystem::path& path) noexcept;

   private:
    std::filesystem::path root_dir_{};
    int bound_port_{0};
    std::atomic<bool> running_{false};
    std::intptr_t listen_fd_{-1};
  };

}  // namespace reflet::cli
