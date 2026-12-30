#include "app/PackagePart.h"

#include "util/Https.h"
#include "util/Sha256.h"
#include "util/Strings.h"
#include "util/Text.h"

#include <windows.h>

#include <zlib.h>

#include <format>
#include <fstream>
#include <system_error>
#include <vector>

namespace psr {

namespace {

constexpr int64_t kProgressEveryMs = 200;
/// Attempts in a row that bring nothing before the server is taken as not answering.
constexpr int kAttempts = 3;
/// What is left free on the disk, beside the file.
constexpr int64_t kSpareBytes = 64LL * 1024 * 1024;

/// The bytes of a deflate stream as they come in.
class Inflater
{
public:
	Inflater() { ok_ = inflateInit2(&stream_, -MAX_WBITS) == Z_OK; }
	~Inflater()
	{
		if(ok_)
			inflateEnd(&stream_);
	}
	Inflater(const Inflater &) = delete;
	Inflater &operator=(const Inflater &) = delete;

	/// false: the data is not what it should be, or the sink refused some of it.
	template <typename Sink>
	bool Add(const uint8_t *data, size_t size, const Sink &sink)
	{
		if(!ok_)
			return false;
		stream_.next_in = const_cast<Bytef *>(data);
		stream_.avail_in = static_cast<uInt>(size);
		// (a buffer that came out full may leave more behind, with nothing left to read)
		bool full = false;
		while((stream_.avail_in > 0 || full) && !ended_)
		{
			stream_.next_out = buffer_.data();
			stream_.avail_out = static_cast<uInt>(buffer_.size());
			const int result = inflate(&stream_, Z_NO_FLUSH);
			if(result == Z_BUF_ERROR)
				break; // (there was nothing more)
			full = stream_.avail_out == 0;
			if(result != Z_OK && result != Z_STREAM_END)
				return false;
			const size_t made = buffer_.size() - stream_.avail_out;
			if(made > 0 && !sink(buffer_.data(), made))
				return false;
			ended_ = result == Z_STREAM_END;
		}
		return true;
	}
	bool Ended() const { return ended_; }

private:
	z_stream stream_{};
	bool ok_ = false;
	bool ended_ = false;
	std::vector<uint8_t> buffer_ = std::vector<uint8_t>(256 * 1024);
};

PackageAnswer Failed(const char *error, std::string message)
{
	return { false, error, std::move(message) };
}

int64_t SizeOf(const std::filesystem::path &file)
{
	std::error_code ec;
	const auto size = std::filesystem::file_size(file, ec);
	return ec ? 0 : static_cast<int64_t>(size);
}

/// Its compressed bytes, added to those that are there.
PackageAnswer Receive(const std::string &package, const PackagePart &part, const std::filesystem::path &file, const std::atomic<bool> &cancel,
		const std::function<void(int64_t)> &progress, const std::function<bool()> &mayAsk)
{
	const std::string name = Narrow(part.file);
	int64_t have = SizeOf(file), toldMs = 0;
	progress(have);
	for(int idle = 0; have < part.packed;)
	{
		if(mayAsk && !mayAsk())
			return Failed("later", "not on this connection");
		const int64_t before = have;
		std::ofstream out(file, std::ios::binary | std::ios::app);
		HttpsRequest request;
		request.url = package;
		request.headers = { { "User-Agent", std::string("Distalink/") + PSR_VERSION }, { "Range", std::format("bytes={}-{}", part.offset + have, part.offset + part.packed - 1) } };
		request.timeoutMs = 60000;
		request.cancel = &cancel;
		request.allowLoopbackHttp = true; // (tests; what comes is checked all the same)
		// (a server that sends the whole package instead of the part asked for answers 200)
		request.sinkStatus = 206;
		request.sink = [&](const uint8_t *data, size_t size) {
			if(have + static_cast<int64_t>(size) > part.packed || !out.write(reinterpret_cast<const char *>(data), static_cast<std::streamsize>(size)))
				return false;
			have += static_cast<int64_t>(size);
			if(const int64_t now = SteadyMs(); now - toldMs >= kProgressEveryMs)
			{
				toldMs = now;
				progress(have);
			}
			return true;
		};
		const HttpsResponse answer = out ? HttpsSend(request) : HttpsResponse{};
		out.close();
		if(cancel.load())
			return Failed("cancelled", "cancelled");
		if(!out)
			return Failed("disk", "cannot write " + name);
		if(have == part.packed)
			break;
		if(answer.status != 0 && answer.status != 206)
			return Failed("network", std::format("HTTP {} for {}", answer.status, name));
		idle = have > before ? 0 : idle + 1;
		if(idle == kAttempts)
			return Failed("network", std::format("{} for {}", answer.error.empty() ? "nothing comes" : answer.error, name));
		// (cut short: the rest is asked for, after a moment)
		for(const int64_t until = SteadyMs() + (1000LL << idle); SteadyMs() < until && !cancel.load();)
			Sleep(50);
	}
	progress(have);
	return { true, {}, {} };
}

PackageAnswer Unpack(const PackagePart &part, const std::filesystem::path &from, const std::filesystem::path &file, const std::atomic<bool> &cancel)
{
	const std::string name = Narrow(part.file);
	std::filesystem::path unfinished = file;
	unfinished += L".part";
	Sha256 hash;
	Inflater inflater;
	int64_t written = 0;
	bool right = true, wrote = true;
	{
		std::ifstream in(from, std::ios::binary);
		std::ofstream out(unfinished, std::ios::binary | std::ios::trunc);
		std::vector<uint8_t> buffer(1024 * 1024);
		while(right && wrote && in && out && !cancel.load())
		{
			in.read(reinterpret_cast<char *>(buffer.data()), static_cast<std::streamsize>(buffer.size()));
			const size_t read = static_cast<size_t>(in.gcount());
			if(read == 0)
				break;
			right = inflater.Add(buffer.data(), read, [&](const uint8_t *data, size_t size) {
				written += static_cast<int64_t>(size);
				if(written > part.size)
					return false;
				hash.Add(data, size);
				wrote = static_cast<bool>(out.write(reinterpret_cast<const char *>(data), static_cast<std::streamsize>(size)));
				return wrote;
			});
		}
		out.close();
		wrote = wrote && out;
	}
	std::error_code ec;
	PackageAnswer answer{ true, {}, {} };
	if(cancel.load())
		answer = Failed("cancelled", "cancelled");
	else if(!wrote)
		answer = Failed("disk", "cannot write " + name);
	else if(!right || !inflater.Ended() || written != part.size || hash.Hex() != part.sha256)
		answer = Failed("verify", std::format("{} is not the file expected ({} bytes)", name, written));
	else
	{
		std::filesystem::rename(unfinished, file, ec);
		if(ec)
			answer = Failed("disk", "cannot rename " + name);
	}
	if(!answer.ok)
		std::filesystem::remove(unfinished, ec);
	return answer;
}

} // namespace

bool HasPackagePart(const PackagePart &part, const std::filesystem::path &folder)
{
	return SizeOf(folder / part.file) == part.size && FileSha256(folder / part.file) == part.sha256;
}

std::wstring UnfinishedName(const PackagePart &part)
{
	// (said by where it comes from: what was begun from another package is of no use)
	return std::format(L"{}.{}-{}.download", part.file, part.offset, part.packed);
}

PackageAnswer FetchPackagePart(const std::string &package, const PackagePart &part, const std::filesystem::path &folder, const std::atomic<bool> &cancel,
		const std::function<void(int64_t)> &progress, const std::function<bool()> &mayAsk)
{
	std::error_code ec;
	std::filesystem::create_directories(folder, ec);
	if(HasPackagePart(part, folder))
	{
		progress(part.packed);
		return { true, {}, {} };
	}
	const std::filesystem::path received = folder / UnfinishedName(part);
	for(bool again = false;; again = true)
	{
		int64_t before = SizeOf(received);
		if(before > part.packed || again)
		{
			std::filesystem::remove(received, ec);
			before = 0;
		}
		const auto space = std::filesystem::space(folder, ec);
		if(!ec && static_cast<int64_t>(space.available) < part.packed - before + part.size + kSpareBytes)
			return Failed("disk", std::format("not enough room for {}", Narrow(part.file)));
		PackageAnswer answer = Receive(package, part, received, cancel, progress, mayAsk);
		if(!answer.ok)
			return answer;
		answer = Unpack(part, received, folder / part.file, cancel);
		if(answer.ok || answer.error == "verify")
			std::filesystem::remove(received, ec);
		// (what an earlier run left was not all right, after a power cut for example: once more, from nothing)
		if(answer.ok || answer.error != "verify" || before == 0 || again)
			return answer;
	}
}

} // namespace psr
