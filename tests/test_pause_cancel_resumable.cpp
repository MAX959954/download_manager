#include <cassert>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>

#include <dlm/Downloader.hpp>
#include <dlm/CancelToken.hpp>
#include <dlm/MetaFile.hpp>

#include "FakeHttpClient.hpp"

namespace {

	std::string readline(const std::string& path) {
		std::ifstream in(path, std::ios::binary);
		std::ostringstream ss;
		ss << in.rdbuf();
		return ss.str();
	}

	bool fileExists(const std::string& path) {
		std::ifstream in(path);
		return static_cast<bool>(in);
	}

	// Pauses the token as soon as the first chunk has been fully delivered.
	class PauseAfterFirstChunk final : public dlm::IHttpClient {
	public:
		PauseAfterFirstChunk(dlm::IHttpClient& inner, dlm::CancelToken& token)
			: inner_(inner), token_(token) {}

		dlm::HttpResponse perform(const dlm::HttpRequest& request, const dlm::WriteCallback& onData,
		                          const dlm::CancelToken* cancelToken = nullptr) override {
			const dlm::HttpResponse response = inner_.perform(request, onData, cancelToken);
			if (request.headers.at("Range") != "bytes=0-0") {
				token_.pause();
			}
			return response;
		}

	private:
		dlm::IHttpClient& inner_;
		dlm::CancelToken& token_;
	};

	std::string makeBody(std::size_t size) {
		std::string body(size, '\n');
		for (std::size_t i = 0; i < size; i++) {
			body[i] = static_cast<char>('A' + (i % 26));
		}
		return body;
	}
}

int main() {
	const std::string body = makeBody(50 * 1024);
	const std::int64_t chunkSize = 2000;
	const std::string url = "http://example.invalid/file";
	const std::string outputPath = "test_pause_cancel.tmp";
	const std::string metaPath = dlm::MetaFile::pathFor(outputPath);

	// writeChunkSize is small + there's an artificial delay between pieces —
	// otherwise FakeHttpClient delivers data instantly and the whole download
	// manages to finish before pause() from the other thread kicks in.
	dlm_test::FakeHttpClient fakeClient(body, /*acceptRanges=*/true, /*writeChunkSize=*/50,
	                                     /*etag=*/"", /*failIfRangeMismatch=*/false,
	                                     /*delayPerPiece=*/std::chrono::milliseconds(2));
	dlm::Downloader downloader(fakeClient);
	dlm::CancelToken token;

	// Pause once a chunk request has started (request 1 is the probe), so
	// the pause lands mid-download however slow the machine is.
	std::thread pauser([&] {
		while (fakeClient.rangeRequestCount.load() < 2) {
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		token.pause();
	});

	const dlm::DownloadResult first =
		downloader.downloadResumable(url, outputPath, chunkSize, 4, &token);
	pauser.join();

	// The download should have been interrupted without succeeding, but the
	// meta file should remain — it records what was actually downloaded so far.
	assert(!first.success);
	assert(fileExists(metaPath));

	// "Resume" the download — lift the pause and download without the token this time.
	token.resume();
	const dlm::DownloadResult second = downloader.downloadResumable(url, outputPath, chunkSize, 4);

	assert(second.success);
	assert(readline(outputPath) == body);
	assert(!fileExists(metaPath)); // the meta file is removed after successful completion

	std::remove(outputPath.c_str());

	// A pause between chunks: the remaining chunks are skipped, none fails.
	// That must not be reported as a success with an incomplete file.
	{
		dlm_test::FakeHttpClient inner(body);
		dlm::CancelToken pauseToken;
		PauseAfterFirstChunk client(inner, pauseToken);
		dlm::Downloader d(client);

		const dlm::DownloadResult parallel =
			d.downloadParallel(url, outputPath, chunkSize, 1, &pauseToken);
		assert(!parallel.success);
		std::remove(outputPath.c_str());

		pauseToken.resume();
		const dlm::DownloadResult partial =
			d.downloadResumable(url, outputPath, chunkSize, 1, &pauseToken);
		assert(!partial.success);
		assert(partial.error == "download paused");
		assert(partial.bytesWritten == chunkSize);
		assert(fileExists(metaPath));

		// Still paused, so the probe itself is aborted: the progress must
		// survive instead of the file being downloaded again from scratch.
		dlm_test::FakeHttpClient piecewise(body, /*acceptRanges=*/true, /*writeChunkSize=*/50);
		dlm::Downloader d2(piecewise);
		const dlm::DownloadResult stillPaused =
			d2.downloadResumable(url, outputPath, chunkSize, 1, &pauseToken);
		assert(!stillPaused.success);
		assert(fileExists(metaPath));

		pauseToken.resume();
		const dlm::DownloadResult finished =
			d2.downloadResumable(url, outputPath, chunkSize, 4, &pauseToken);
		assert(finished.success);
		assert(readline(outputPath) == body);
		assert(!fileExists(metaPath));
		std::remove(outputPath.c_str());
	}

	std::printf("test_pause_cancel_resumable: OK\n");
	return 0;
}
