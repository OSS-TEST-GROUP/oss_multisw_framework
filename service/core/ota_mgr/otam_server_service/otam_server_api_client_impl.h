#ifndef OTAM_SERVER_API_CLIENT_IMPL_H_
#define OTAM_SERVER_API_CLIENT_IMPL_H_
#include "otam_server_api_client.h"
#include <string>
#include <map>

// Transport options. Defaults are the safe production values: verify TLS and
// never block a vehicle service forever on a stalled network.
struct OtamHttpOptions {
    bool tls_verify{true};
    int  connect_timeout_sec{10};
    int  request_timeout_sec{30};
};

class OtamServerApiClientImpl : public OtamServerApiClient {
public:
    explicit OtamServerApiClientImpl(
        const std::string& base_url,
        const std::map<std::string, std::string>& default_headers = {},
        const OtamHttpOptions& options = {})
        : base_url_(base_url),
          default_headers_(default_headers),
          options_(options) {}

    OtamServerApiClientImpl() = default;
    ~OtamServerApiClientImpl() override = default;

    std::string Get(
        const std::string& endpoint,
        const std::string& body) override;

    std::string Post(
        const std::string& endpoint,
        const std::string& body) override;

    std::string Put(
        const std::string& endpoint,
        const std::string& body) override;

    std::string Delete(
        const std::string& endpoint,
        const std::string& body) override;

    std::string Patch(
        const std::string& endpoint,
        const std::string& body) override;

    void SetAuthToken(const std::string& token) override;
    void AddHeader(const std::string& key,
                   const std::string& value) override;
    void RemoveHeader(const std::string& key) override;
    long LastHttpCode() const override { return last_http_code_; }

private:
    std::string SendRequest(const std::string& method,
                            const std::string& endpoint,
                            const std::string& body);

    std::string base_url_;
    std::map<std::string, std::string> default_headers_;
    OtamHttpOptions options_{};
    long last_http_code_{0};
};

#endif //OTAM_SERVER_API_CLIENT_IMPL_H_