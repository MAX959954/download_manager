// Integration test: the real CurlHttpClient (after refactoring onto the
// shared detail::applyHeaderField) against a live server. Requires internet.
#include <cassert>
#include <cstdio>
#include <string>

#include <dlm/CurlHttpClient.hpp>
#include <dlm/Downloader.hpp>

int main() {
    dlm::CurlHttpClient client;

    dlm::HttpRequest request;
    request.url = "https://raw.githubusercontent.com/octocat/Hello-World/master/README";
    request.headers["Range"] = "bytes=0-4";

    std::string body;
    const dlm::HttpResponse response = client.perform(request, [&](const char* data, std::size_t n) {
        body.append(data, n);
        return true;
    });

    std::printf("status=%ld bytes=%zu contentRangeTotal=%lld etag=%s body=\"%s\"\n", response.statusCode,
                 body.size(), static_cast<long long>(response.contentRangeTotal), response.etag.c_str(),
                 body.c_str());

    assert(response.statusCode == 206);
    assert(body == "Hello");
    assert(response.contentRangeTotal == 13);
    assert(response.acceptRanges);

    // And the full Downloader::downloadResumable on top of the real CurlHttpClient with SHA-256.
    dlm::Downloader downloader(client);
    const std::string outputPath = "test_curl_live_output.tmp";
    const dlm::DownloadResult result = downloader.downloadResumable(
        "https://raw.githubusercontent.com/nodejs/node/v22.0.0/LICENSE", outputPath, 20000, 4, nullptr, 3,
        "93ec3cb5d12784b166516493aab287851c9c38e0f3717278780f837154f1bf77");

    std::printf("downloadResumable: success=%d bytesWritten=%lld sha256=%s\n", result.success,
                 static_cast<long long>(result.bytesWritten), result.sha256.c_str());
    assert(result.success);
    std::remove(outputPath.c_str());

    std::printf("test_curl_http_client_live: OK\n");
    return 0;
}
