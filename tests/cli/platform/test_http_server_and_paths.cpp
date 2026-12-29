#include "cli/platform/http_server.h"
#include "cli/platform/paths.h"
#include "common/test_helpers.h"

#include <gtest/gtest.h>
#include <cstddef>
#include <cstdint>
#include <string>
#if !defined(_WIN32)
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include <thread>
#endif

namespace {

#if !defined(_WIN32)
  namespace cli = reflet::cli;
  using cli::test::TempDir;

  TEST(RefletCliPlatformHttpServerAndPaths, StaticHttpServer) {
    TempDir tmp("http");
    EXPECT_TRUE(cli::writeAllText(tmp.path / "index.html", "<h1>hello reflet</h1>"));
    EXPECT_TRUE(cli::writeAllText(tmp.path / "app.wasm", "wasm-bytes"));

    cli::StaticHttpServer srv;
    std::string err;
    ASSERT_TRUE(srv.start(tmp.path, "127.0.0.1", 0, err)) << err;
    EXPECT_GT(srv.port(), 0);
    std::thread th([&]() { srv.serveLoop(); });

    auto httpGet = [&](const char* path) -> std::string {
      int fd = socket(AF_INET, SOCK_STREAM, 0);
      if (fd < 0) {
        return {};
      }
      sockaddr_in addr{};
      addr.sin_family = AF_INET;
      addr.sin_port = htons(static_cast<uint16_t>(srv.port()));
      inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
      if (connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        close(fd);
        return {};
      }
      const std::string req = std::string("GET ") + path + " HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";
      (void)send(fd, req.data(), req.size(), 0);
      std::string resp;
      char buf[1024];
      ssize_t n = 0;
      while ((n = recv(fd, buf, sizeof(buf), 0)) > 0) {
        resp.append(buf, static_cast<std::size_t>(n));
      }
      close(fd);
      return resp;
    };

    const std::string r_html = httpGet("/");
    EXPECT_NE(r_html.find("200 OK"), std::string::npos);
    EXPECT_NE(r_html.find("text/html"), std::string::npos);
    EXPECT_NE(r_html.find("hello reflet"), std::string::npos);

    const std::string r_wasm = httpGet("/app.wasm");
    EXPECT_NE(r_wasm.find("200 OK"), std::string::npos);
    EXPECT_NE(r_wasm.find("application/wasm"), std::string::npos);

    const std::string r_trav = httpGet("/../secret");
    EXPECT_NE(r_trav.find("403 Forbidden"), std::string::npos);

    srv.stop();
    th.join();
  }
#endif

}  // namespace
