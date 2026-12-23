#include <gtest/gtest.h>
#include "otam_server_service/otam_server_api_client_impl.h"

TEST(OtamServerApiClientImplTest, HeaderManagement) {
    OtamServerApiClientImpl client("http://127.0.0.1:18080");

    client.SetAuthToken("test_token");
    client.AddHeader("Content-Type", "application/json");
    client.AddHeader("Custom-Header", "value");
    client.RemoveHeader("Custom-Header");
}

TEST(OtamServerApiClientImplTest, SendRequestMethods) {
    // Calling invalid/unreachable local port to exercise SendRequest and HTTP methods
    OtamServerApiClientImpl client("http://127.0.0.1:19999");
    client.SetAuthToken("dummy");
    client.AddHeader("Content-Type", "application/json");
    client.AddHeader("X-Test", "true");

    // These will attempt to connect, fail gracefully or throw exception
    try {
        client.Get("/api/v1/test", "");
    } catch (...) {}

    try {
        client.Post("/api/v1/test", "{}");
    } catch (...) {}

    try {
        client.Put("/api/v1/test", "{}");
    } catch (...) {}

    try {
        client.Delete("/api/v1/test", "");
    } catch (...) {}

    try {
        client.Patch("/api/v1/test", "{}");
    } catch (...) {}
}

#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#include <thread>
#include <cstring>


TEST(OtamServerApiClientImplTest, MockHttpServerResponse) {
    int server_fd = socket(AF_INET, SOCK_STREAM, 0);
    ASSERT_GE(server_fd, 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = 0;
    ASSERT_EQ(bind(server_fd, (struct sockaddr*)&addr, sizeof(addr)), 0);
    ASSERT_EQ(listen(server_fd, 1), 0);
    socklen_t len = sizeof(addr);
    getsockname(server_fd, (struct sockaddr*)&addr, &len);
    int port = ntohs(addr.sin_port);

    std::thread t([server_fd]() {
        int client_fd = accept(server_fd, nullptr, nullptr);
        if (client_fd >= 0) {
            char buf[1024];
            (void)read(client_fd, buf, sizeof(buf));
            const char* resp = "HTTP/1.1 404 Not Found\r\nContent-Length: 4\r\n\r\nfail";
            (void)write(client_fd, resp, strlen(resp));
            close(client_fd);
        }
        close(server_fd);
    });

    std::string url = "http://127.0.0.1:" + std::to_string(port);
    OtamServerApiClientImpl client(url);
    try {
        client.Get("/test", "");
    } catch (...) {}

    if (t.joinable()) t.join();
}
