// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Http.h"

#include "TestGuard.h"

#include <algorithm>
#include <cctype>
#include <new>
#include <stdexcept>

#include <curl/curl.h>

namespace Bots {

namespace {

constexpr std::size_t MaxPooledHandles = 8;

size_t writeBody(char* data, size_t size, size_t count, void* user)
{
    static_cast<std::string*>(user)->append(data, size * count);
    return size * count;
}

size_t writeHeader(char* data, size_t size, size_t count, void* user)
{
    auto* headers = static_cast<std::map<std::string, std::string>*>(user);
    std::string_view line(data, size * count);
    // A new response (after a 100 Continue, say) starts its headers again.
    if (line.starts_with("HTTP/"))
        headers->clear();
    const auto colon = line.find(':');
    if (colon != std::string_view::npos) {
        std::string name(line.substr(0, colon));
        std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) {
            return char(std::tolower(c));
        });
        std::string_view value = line.substr(colon + 1);
        while (!value.empty() && (value.front() == ' ' || value.front() == '\t'))
            value.remove_prefix(1);
        while (!value.empty() && (value.back() == '\r' || value.back() == '\n' || value.back() == ' '))
            value.remove_suffix(1);
        (*headers)[name] = std::string(value);
    }
    return size * count;
}

} // namespace

void initHttp()
{
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK)
        throw std::runtime_error("curl_global_init failed");
}

CurlTransport::CurlTransport(std::chrono::seconds timeout)
    : m_timeout(timeout)
{
    m_handles.reserve(MaxPooledHandles);
    CURL* curl = curl_easy_init();
    if (!curl)
        throw std::runtime_error("curl_easy_init failed");
    m_handles.push_back(curl);
}

CurlTransport::~CurlTransport()
{
    const std::lock_guard lock(m_mutex);
    for (void* handle : m_handles)
        curl_easy_cleanup(static_cast<CURL*>(handle));
    m_handles.clear();
}

bool loopbackUrl(const std::string& url)
{
    for (const std::string_view host : {"http://127.0.0.1", "http://localhost", "http://[::1]"}) {
        if (!url.starts_with(host))
            continue;
        const std::string_view rest = std::string_view(url).substr(host.size());
        if (!(rest.empty() || rest.front() == ':' || rest.front() == '/'))
            continue;
        // "http://127.0.0.1:80@other.example/" names another host: no user part before the path.
        const std::string_view authority = rest.substr(0, rest.find_first_of("/?#"));
        return authority.find('@') == std::string_view::npos;
    }
    return false;
}

HttpResponse CurlTransport::operator()(const HttpRequest& request)
{
    if (!urlAllowedUnderTest(request.url)) {
        // The scheme and the host only: a path can hold a token.
        const auto path =
            request.url.find('/', request.url.find("://") == std::string::npos ? 0 : request.url.find("://") + 3);
        refuseUnderTest("the HTTP request " + request.method + " " + request.url.substr(0, path));
    }
    CURL* curl = nullptr;
    {
        const std::lock_guard lock(m_mutex);
        if (!m_handles.empty()) {
            curl = static_cast<CURL*>(m_handles.back());
            m_handles.pop_back();
        }
    }
    if (!curl) {
        curl = curl_easy_init();
        if (!curl)
            throw std::runtime_error("curl_easy_init failed");
    }
    struct HandleGuard
    {
        std::mutex& mutex;
        std::vector<void*>& handles;
        CURL* handle;
        ~HandleGuard()
        {
            // Reset before pooling so no option pointer (error buffer, headers,
            // body pointers) dangles; connection, TLS and DNS caches stay intact.
            curl_easy_reset(handle);
            bool pooled = false;
            {
                const std::lock_guard lock(mutex);
                if (handles.size() < MaxPooledHandles) {
                    handles.push_back(handle);
                    pooled = true;
                }
            }
            if (!pooled)
                curl_easy_cleanup(handle);
        }
    } guard{m_mutex, m_handles, curl};
    curl_easy_reset(curl);
    HttpResponse response;
    std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> headers(nullptr, curl_slist_free_all);
    for (const auto& header : request.headers) {
        curl_slist* next = curl_slist_append(headers.get(), header.c_str());
        if (!next)
            throw std::bad_alloc();
        headers.release();
        headers.reset(next);
    }
    char error[CURL_ERROR_SIZE] = {};

    curl_easy_setopt(curl, CURLOPT_URL, request.url.c_str());
    // Plain HTTP only to this computer (a local model server). Every other host needs TLS.
    const bool loopback = loopbackUrl(request.url);
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, loopback ? "http,https" : "https");
    // A request to this computer never goes through a proxy of the environment.
    if (loopback)
        curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
    curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, request.method.c_str());
    if (request.method == "HEAD")
        curl_easy_setopt(curl, CURLOPT_NOBODY, 1L);
    if (!request.body.empty() || request.method == "POST" || request.method == "PATCH" || request.method == "PUT") {
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, request.body.data());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, curl_off_t(request.body.size()));
    }
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers.get());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeBody);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response.body);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, writeHeader);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &response.headers);
    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, error);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, long(m_timeout.count()));
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    // An answer past 32 MiB is no answer of these APIs.
    curl_easy_setopt(curl, CURLOPT_MAXFILESIZE_LARGE, curl_off_t(32) << 20);

    const CURLcode code = curl_easy_perform(curl);
    if (code != CURLE_OK) {
        response.status = 0;
        response.error = error[0] ? error : curl_easy_strerror(code);
        return response;
    }
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response.status);
    return response;
}

HttpTransport makeCurlTransport(std::chrono::seconds timeout)
{
    auto transport = std::make_shared<CurlTransport>(timeout);
    return [transport](const HttpRequest& request) {
        return (*transport)(request);
    };
}

} // namespace Bots
