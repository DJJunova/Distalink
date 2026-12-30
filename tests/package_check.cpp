// Checks how one file is taken out of a package its owner publishes (app/PackagePart): from a
// small server on this computer that gives it whole, in pieces, wrongly, or not at all.
// Built on demand: cmake --build <build folder> --target psr_package_check
#include "app/PackagePart.h"
#include "util/Sha256.h"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <zlib.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <format>
#include <fstream>
#include <functional>
#include <mutex>
#include <random>
#include <stdexcept>
#include <thread>
#include <vector>

using namespace psr;

namespace {

void Check(bool condition, const std::string &message)
{
	if(!condition)
		throw std::runtime_error(message);
}

using Bytes = std::vector<uint8_t>;

/// Gives the parts it is asked for, the way it is told to.
class Server
{
public:
	enum class Way { Right, Cut, Slow, Gone, Whole, Wrong, Moved };

	explicit Server(Bytes package) : package_(std::move(package))
	{
		WSADATA data;
		WSAStartup(MAKEWORD(2, 2), &data);
		listener_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		sockaddr_in address{};
		address.sin_family = AF_INET;
		address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		int size = sizeof(address);
		Check(bind(listener_, reinterpret_cast<sockaddr *>(&address), size) == 0 && listen(listener_, 8) == 0, "the server cannot be opened");
		getsockname(listener_, reinterpret_cast<sockaddr *>(&address), &size);
		port = ntohs(address.sin_port);
		thread_ = std::thread([this] {
			for(SOCKET one; (one = accept(listener_, nullptr, nullptr)) != INVALID_SOCKET; closesocket(one))
				Answer(one);
		});
	}
	~Server()
	{
		closesocket(listener_);
		thread_.join();
	}
	std::string Url() const { return std::format("http://127.0.0.1:{}/package.zip", port); }
	const Bytes &Package() const { return package_; }
	/// What was asked for since the last time: the first byte of each request.
	std::vector<int64_t> Asked()
	{
		std::lock_guard lock(mutex_);
		return std::exchange(asked_, {});
	}

	std::atomic<Way> way{ Way::Right };
	int port = 0;
	std::string elsewhere; // (Moved: the server that has it)

private:
	void Answer(SOCKET to)
	{
		std::string request;
		char buffer[2048];
		for(int got; request.find("\r\n\r\n") == std::string::npos && (got = recv(to, buffer, sizeof(buffer), 0)) > 0;)
			request.append(buffer, static_cast<size_t>(got));
		long long first = 0, last = 0;
		const size_t range = request.find("Range: bytes=");
		if(range == std::string::npos || sscanf_s(request.c_str() + range, "Range: bytes=%lld-%lld", &first, &last) != 2)
			return;
		{
			std::lock_guard lock(mutex_);
			asked_.push_back(first);
		}
		const Way how = way;
		if(how == Way::Gone)
		{
			Send(to, "HTTP/1.1 404 Not Found\r\nContent-Length: 4\r\nConnection: close\r\n\r\ngone");
			return;
		}
		if(how == Way::Moved)
		{
			Send(to, "HTTP/1.1 302 Found\r\nLocation: " + elsewhere + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
			return;
		}
		if(how == Way::Whole)
			first = 0, last = static_cast<long long>(package_.size()) - 1;
		Bytes part(package_.begin() + first, package_.begin() + last + 1);
		if(how == Way::Wrong && !part.empty())
			part[part.size() / 2] ^= 0x55;
		Send(to, std::format("HTTP/1.1 {}\r\nContent-Length: {}\r\nConnection: close\r\n\r\n", how == Way::Whole ? "200 OK" : "206 Partial Content", part.size()));
		size_t left = how == Way::Cut ? std::min<size_t>(part.size(), 300000) : part.size();
		for(size_t at = 0; at < left;)
		{
			const int now = send(to, reinterpret_cast<const char *>(part.data()) + at, static_cast<int>(std::min<size_t>(left - at, 65536)), 0);
			if(now <= 0)
				return;
			at += static_cast<size_t>(now);
			if(how == Way::Slow)
				std::this_thread::sleep_for(std::chrono::milliseconds(20));
		}
		// (what was promised never comes: the connection just ends)
		shutdown(to, SD_SEND);
		while(recv(to, buffer, sizeof(buffer), 0) > 0) {}
	}
	static void Send(SOCKET to, const std::string &text) { send(to, text.data(), static_cast<int>(text.size()), 0); }

	Bytes package_;
	SOCKET listener_ = INVALID_SOCKET;
	std::thread thread_;
	std::mutex mutex_;
	std::vector<int64_t> asked_;
};

Bytes Read(const std::filesystem::path &file)
{
	std::ifstream in(file, std::ios::binary);
	return Bytes(std::istreambuf_iterator<char>(in), {});
}

void Write(const std::filesystem::path &file, const Bytes &data)
{
	std::ofstream(file, std::ios::binary | std::ios::trunc).write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
}

void CheckPackage(const std::filesystem::path &folder)
{
	// A file of 3 MB, part noise, part repetition, between two others.
	Bytes file(3000000);
	std::mt19937 noise(7);
	for(size_t i = 0; i < file.size(); i++)
		file[i] = static_cast<uint8_t>(i % 4096 < 2600 ? noise() : i >> 12);
	Bytes packed(file.size() + 100000);
	z_stream stream{};
	Check(deflateInit2(&stream, 6, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) == Z_OK, "deflate");
	stream.next_in = file.data();
	stream.avail_in = static_cast<uInt>(file.size());
	stream.next_out = packed.data();
	stream.avail_out = static_cast<uInt>(packed.size());
	Check(deflate(&stream, Z_FINISH) == Z_STREAM_END, "deflate");
	packed.resize(stream.total_out);
	deflateEnd(&stream);
	Sha256 hash;
	hash.Add(file.data(), file.size());
	const std::string digest = hash.Hex();
	Bytes package(777, 0xAA);
	package.insert(package.end(), packed.begin(), packed.end());
	package.insert(package.end(), 555, 0xBB);
	const PackagePart part{ L"library.dll", 777, static_cast<int64_t>(packed.size()), static_cast<int64_t>(file.size()), digest.c_str() };

	Server server(std::move(package));
	const std::filesystem::path unfinished = folder / UnfinishedName(part);
	std::atomic<bool> cancel{ false };
	int64_t told = 0, stopAt = INT64_MAX;
	const auto fetch = [&](Server::Way way, const std::function<bool()> &mayAsk = {}) {
		server.way = way;
		server.Asked();
		cancel = false;
		return FetchPackagePart(server.Url(), part, folder, cancel, [&](int64_t received) {
			told = received;
			if(received >= stopAt)
				cancel = true;
		}, mayAsk);
	};
	const auto alone = [&] {
		size_t others = 0;
		for(const auto &one : std::filesystem::directory_iterator(folder))
			others += one.path().filename() != L"library.dll";
		return others == 0;
	};
	const auto forget = [&] {
		std::filesystem::remove_all(folder);
	};

	forget();
	PackageAnswer answer = fetch(Server::Way::Right);
	Check(answer.ok && Read(folder / part.file) == file && alone() && told == part.packed, "the file is not the one in the package: " + answer.message);
	Check(server.Asked() == std::vector<int64_t>{ 777 }, "more was asked for than the file");
	Check(fetch(Server::Way::Gone).ok && server.Asked().empty() && told == part.packed, "a file that is there is fetched again");
	std::printf("  whole, and left alone once it is there\n");

	forget();
	answer = fetch(Server::Way::Cut);
	std::vector<int64_t> asked = server.Asked();
	Check(answer.ok && Read(folder / part.file) == file && alone(), "a connection that is cut again and again: " + answer.message);
	Check(asked.size() == (packed.size() + 299999) / 300000 && asked[1] == 777 + 300000 && std::is_sorted(asked.begin(), asked.end()), "what was there is asked for again");

	forget();
	stopAt = 600000;
	answer = fetch(Server::Way::Slow);
	stopAt = INT64_MAX;
	const auto kept = std::filesystem::file_size(unfinished);
	Check(!answer.ok && answer.error == "cancelled" && kept >= 600000 && kept < packed.size() && !std::filesystem::exists(folder / part.file), "called off: what had come is not kept");
	answer = fetch(Server::Way::Right);
	Check(answer.ok && Read(folder / part.file) == file && alone() && server.Asked() == std::vector<int64_t>{ 777 + static_cast<int64_t>(kept) }, "called off, then begun again from nothing");
	std::printf("  cut every 300 KB, called off and gone on with\n");

	// (the connection is looked at before each request: here it changes after the second)
	forget();
	int looks = 0;
	answer = fetch(Server::Way::Cut, [&] { return ++looks <= 2; });
	Check(!answer.ok && answer.error == "later" && server.Asked().size() == 2 && std::filesystem::file_size(unfinished) == 600000, "goes on where it may not: " + answer.error);
	Check(fetch(Server::Way::Right, [] { return true; }).ok && server.Asked() == std::vector<int64_t>{ 777 + 600000 } && Read(folder / part.file) == file, "does not go on once it may");

	// (as GitHub does: another server gives it, and has to be asked for that part as well)
	forget();
	{
		Server other(server.Package());
		server.elsewhere = other.Url();
		other.way = Server::Way::Cut;
		answer = fetch(Server::Way::Moved);
		asked = other.Asked();
		Check(answer.ok && Read(folder / part.file) == file && server.Asked() == asked && asked.size() > 3 && asked[0] == 777, "another server gives it: " + answer.message);
	}
	std::printf("  given by another server\n");

	forget();
	for(const auto &[way, name] : { std::pair{ Server::Way::Gone, "a package that is gone" }, std::pair{ Server::Way::Whole, "the whole package in the place of the part" } })
	{
		answer = fetch(way);
		Check(!answer.ok && answer.error == "network" && server.Asked().size() == 1 && !std::filesystem::exists(folder / part.file)
						&& (!std::filesystem::exists(unfinished) || std::filesystem::file_size(unfinished) == 0),
				std::string(name) + ": " + answer.error);
	}
	answer = fetch(Server::Way::Wrong);
	Check(!answer.ok && answer.error == "verify" && std::filesystem::is_empty(folder), "other bytes are kept: " + answer.error);
	std::printf("  gone, whole, and with other bytes: refused, and nothing kept\n");

	// What an earlier run left, spoilt: begun again, once.
	for(const bool longer : { false, true })
	{
		forget();
		std::filesystem::create_directories(folder);
		Bytes left(packed.begin(), packed.begin() + 500000);
		left[250000] ^= 0x55;
		if(longer)
			left.resize(packed.size() + 10);
		Write(unfinished, left);
		answer = fetch(Server::Way::Right);
		asked = server.Asked();
		Check(answer.ok && Read(folder / part.file) == file && alone() && asked == (longer ? std::vector<int64_t>{ 777 } : std::vector<int64_t>{ 777 + 500000, 777 }), "a spoilt beginning: " + answer.message);
	}
	Write(folder / part.file, Bytes(file.size(), 1));
	Check(!HasPackagePart(part, folder) && fetch(Server::Way::Right).ok && Read(folder / part.file) == file, "a file that is not the one expected stays");
	std::printf("  a spoilt beginning, a file changed since: fetched again\n");
	forget();
}

} // namespace

int main()
{
	int result = 0;
	try
	{
		CheckPackage(std::filesystem::temp_directory_path() / std::format("distalink-package-check-{}", GetCurrentProcessId()));
		std::printf("Files taken out of a package: all checks passed\n");
	}
	catch(const std::exception &e)
	{
		std::printf("Package check failed: %s\n", e.what());
		result = 1;
	}
	std::error_code ec;
	std::filesystem::remove_all(std::filesystem::temp_directory_path() / std::format("distalink-package-check-{}", GetCurrentProcessId()), ec);
	return result;
}
