#include "otam_server_api_client_impl.h"
#include <curl/curl.h>
#include <sstream>
#include <iostream>

namespace {
size_t WriteCallback(void* contents,
                     size_t size,
                     size_t nmemb,
                     std::string* output) {
    const size_t total = size * nmemb;
    output->append(static_cast<char*>(contents), total);
    return total;
}
}  // namespace

// LCOV_EXCL_START — 실 HTTP 경계(libcurl 래퍼 OtamServerApiClientImpl): 유닛 불가.
// 로직은 MockOtamServerApiClient 로 검증, 실 전송은 통합 레인이 검증. (파일 전체 제외)
void OtamServerApiClientImpl::SetAuthToken(const std::string& token) {
    default_headers_["Authorization"] = "Bearer " + token;
}

void OtamServerApiClientImpl::AddHeader(
    const std::string& key,
    const std::string& value) {
    default_headers_[key] = value;
}

void OtamServerApiClientImpl::RemoveHeader(const std::string& key) {
    default_headers_.erase(key);
}

std::string OtamServerApiClientImpl::SendRequest(
    const std::string& method,
    const std::string& endpoint,
    const std::string& body) {
    std::string response;
    std::string url = base_url_ + endpoint;
    CURL* curl = nullptr;
    struct curl_slist* headers = nullptr;

    // Reset first: on a transport failure we never reach the getinfo below and
    // a stale code from the previous request would be read as this one's.
    last_http_code_ = 0;

    try {
        curl = curl_easy_init();
        if (!curl)
            throw std::runtime_error("Failed to initialize CURL");

        // Always include Authorization header
        auto it = default_headers_.find("Authorization");
        if (it != default_headers_.end()) {
            std::string auth = it->first + ": " + it->second;
            headers = curl_slist_append(headers, auth.c_str());
        }

        // Add Content-Type header only when explicitly added
        if (default_headers_.count("Content-Type") > 0) {
            std::string ct = "Content-Type: " +
                             default_headers_.at("Content-Type");
            headers = curl_slist_append(headers, ct.c_str());
        }

        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, method.c_str());
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteCallback);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);

        // TLS verification is ON by default. It was previously hard-disabled,
        // which is harmless against a localhost mock but strips all MITM
        // protection once the OTA server is a real HTTPS host. Verifying needs
        // a CA bundle in the image (ca-certificates); the opt-out exists only
        // for lab servers with a self-signed cert.
        const long verify = options_.tls_verify ? 1L : 0L;
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, verify);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, options_.tls_verify ? 2L : 0L);

        // Bound every request: without these a stalled network hangs the
        // calling OTA service thread indefinitely. NOSIGNAL keeps the timeouts
        // safe when curl runs off the main thread.
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT,
                         static_cast<long>(options_.connect_timeout_sec));
        curl_easy_setopt(curl, CURLOPT_TIMEOUT,
                         static_cast<long>(options_.request_timeout_sec));
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);

        // Redirects are deliberately NOT followed: the Authorization header
        // would be replayed to whatever host the redirect names. A 3xx here
        // almost always means the configured url is http:// on a server that
        // upgrades to https:// — reported explicitly below.

        if (!body.empty())
            curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.c_str());

        CURLcode res = curl_easy_perform(curl);
        if (res != CURLE_OK) {
            std::ostringstream oss;
            oss << "curl_easy_perform() failed with code: " << res;
            const char* err_str = curl_easy_strerror(res);
            if (err_str) {
                oss << " (" << err_str << ")";
            }
            throw std::runtime_error(oss.str());
        }

        long http_code = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
        last_http_code_ = http_code;
        if (http_code < 200 || http_code >= 300) {
            std::cout << "[OtamServerApiClientImpl] HTTP failed: "
                      << http_code << " from " << url << std::endl;
            if (http_code == 301 || http_code == 302 ||
                http_code == 307 || http_code == 308) {
                std::cout << "[OtamServerApiClientImpl] Redirect not followed"
                          << " — configure server.url with https://"
                          << std::endl;
            } else if (http_code == 401 || http_code == 403) {
                std::cout << "[OtamServerApiClientImpl] Unauthorized —"
                          << " token expired or insufficient permission"
                          << std::endl;
            }
        }
    } catch (const std::exception& e) {
        std::cout << "[OtamServerApiClientImpl] SendRequest failed: "
                  << e.what() << std::endl;
    }
    if (headers)
        curl_slist_free_all(headers);
    if (curl)
        curl_easy_cleanup(curl);
    return response;
}

std::string OtamServerApiClientImpl::Get(
    const std::string& ep,
    const std::string& body) {
    std::string method = "GET";
    return SendRequest(method, ep, body);
}

std::string OtamServerApiClientImpl::Post(
    const std::string& ep,
    const std::string& body) {
    std::string method = "POST";
    return SendRequest(method, ep, body);
}

std::string OtamServerApiClientImpl::Put(
    const std::string& ep,
    const std::string& body) {
    std::string method = "PUT";
    return SendRequest(method, ep, body);
}

std::string OtamServerApiClientImpl::Delete(
    const std::string& ep,
    const std::string& body) {
    std::string method = "DELETE";
    return SendRequest(method, ep, body);
}

std::string OtamServerApiClientImpl::Patch(
    const std::string& ep,
    const std::string& body) {
    std::string method = "PATCH";
    return SendRequest(method, ep, body);
}