// A pretend Xbox for testing Distalink's Xbox remote play without a console or a
// Microsoft account: it answers the streaming servers' session calls on
// 127.0.0.1 (play, state, configuration, offer and answer, candidates,
// keep-alive, end) and is itself the WebRTC peer, as a console is. It sends an
// H.264 clip as the picture (looped, 60 frames per second) and an Opus tone as
// the sound, answers the message channel's handshake, reads the controller
// reports, sends one rumble, and writes what it saw to a JSON file.
//
//   xbox_fake_console --port 47990 --clip clip.h264 --seconds 30 --report report.json
//                     [--drop N] (every Nth video packet left out the first time)
//                     [--name "Living room Xbox"] (the console's name in the list)
//                     [--quiet-until S] (silence instead of the tone for the first S seconds of the stream)
//                     [--rumble-at S] (when the rumble is sent, 2 seconds in by default)
//
// The clip must be H.264 Annex-B with an access unit delimiter before each
// picture (ffmpeg -bsf:v h264_metadata=aud=insert).
#include <rtc/rtc.hpp>

#include <nlohmann/json.hpp>
#include <opus.h>

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using json = nlohmann::json;

namespace {

std::mutex gMutex;
std::atomic<bool> gStop{ false };
std::string gClipPath;
std::string gReportPath;
// Every Nth video packet is not sent the first time (0: none), to exercise the
// receiver's requests for missing packets.
int gDropEvery = 0;
// The name the console gives itself in the list of the account's consoles.
std::string gConsoleName = "Xbox de test";
double gQuietUntil = 0;
double gRumbleAt = 2.0;
std::atomic<int> gDropped{ 0 };

/// Leaves out every Nth packet on its way to the network (after the
/// retransmission store has kept it).
class Dropper final : public rtc::MediaHandler
{
public:
	void outgoing(rtc::message_vector &messages, const rtc::message_callback &) override
	{
		if(gDropEvery <= 0)
			return;
		rtc::message_vector kept;
		for(auto &message : messages)
		{
			const bool rtcp = message->size() >= 2 && static_cast<uint8_t>((*message)[1]) >= 192 && static_cast<uint8_t>((*message)[1]) <= 223;
			if(!rtcp && ++count_ % gDropEvery == 0)
			{
				gDropped++;
				continue;
			}
			kept.push_back(message);
		}
		messages.swap(kept);
	}

private:
	int count_ = 0;
};

// what the test checks afterwards
struct Report
{
	int plays = 0;
	int keepalives = 0;
	bool deleted = false;
	bool handshake = false;
	bool authorization = false;
	int gamepadChanged = 0;
	int inputPackets = 0;
	bool clientMetadata = false;
	uint32_t buttonsSeen = 0;
	int keyframeRequests = 0;
	int pli = 0;
	int nack = 0;
	int remb = 0;
	int receiverReports = 0;
	int framesSent = 0;
	int audioPacketsSent = 0;
	std::vector<std::string> configTargets;
	std::string offerVideoLines;
} gReport;

void Log(const std::string &text)
{
	std::lock_guard lock(gMutex);
	std::cout << "fake: " << text << std::endl;
}

void WriteReport()
{
	json out;
	{
		std::lock_guard lock(gMutex);
		out = { { "plays", gReport.plays },
			{ "keepalives", gReport.keepalives },
			{ "deleted", gReport.deleted },
			{ "handshake", gReport.handshake },
			{ "authorization", gReport.authorization },
			{ "gamepadChanged", gReport.gamepadChanged },
			{ "inputPackets", gReport.inputPackets },
			{ "clientMetadata", gReport.clientMetadata },
			{ "buttonsSeen", gReport.buttonsSeen },
			{ "keyframeRequests", gReport.keyframeRequests },
			{ "pli", gReport.pli },
			{ "nack", gReport.nack },
			{ "remb", gReport.remb },
			{ "receiverReports", gReport.receiverReports },
			{ "framesSent", gReport.framesSent },
			{ "audioPacketsSent", gReport.audioPacketsSent },
			{ "videoPacketsDropped", gDropped.load() },
			{ "configTargets", gReport.configTargets },
			{ "offerVideoLines", gReport.offerVideoLines } };
	}
	if(!gReportPath.empty())
	{
		std::ofstream file(gReportPath, std::ios::trunc);
		file << out.dump(2);
	}
}

// ------------------------------------------------------------------ the console (WebRTC peer)

std::vector<std::vector<uint8_t>> LoadAccessUnits(const std::string &path)
{
	std::ifstream in(path, std::ios::binary);
	std::vector<uint8_t> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	std::vector<size_t> starts;
	for(size_t i = 0; i + 4 < data.size(); i++)
	{
		// an access unit delimiter (NAL type 9) after a start code
		if(data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 0 && data[i + 3] == 1 && (data[i + 4] & 0x1F) == 9)
			starts.push_back(i);
	}
	std::vector<std::vector<uint8_t>> units;
	for(size_t k = 0; k < starts.size(); k++)
	{
		const size_t end = k + 1 < starts.size() ? starts[k + 1] : data.size();
		units.emplace_back(data.begin() + static_cast<long>(starts[k]), data.begin() + static_cast<long>(end));
	}
	return units;
}

struct Console
{
	std::shared_ptr<rtc::PeerConnection> pc;
	std::shared_ptr<rtc::Track> video;
	std::shared_ptr<rtc::Track> audio;
	std::shared_ptr<rtc::RtpPacketizationConfig> videoConfig;
	std::shared_ptr<rtc::RtpPacketizationConfig> audioConfig;
	std::shared_ptr<rtc::DataChannel> input, control, message;
	std::string answer;
	std::vector<std::string> candidates;
	bool gathered = false;
	std::atomic<bool> live{ false };
	std::thread media;
};

std::shared_ptr<Console> gConsole;

uint32_t RtcpFeedback(const std::byte *bytes, size_t size)
{
	const auto *p = reinterpret_cast<const uint8_t *>(bytes);
	size_t offset = 0;
	while(offset + 4 <= size)
	{
		const uint8_t pt = p[offset + 1];
		const uint8_t fmt = p[offset] & 0x1F;
		const size_t length = (static_cast<size_t>((p[offset + 2] << 8) | p[offset + 3]) + 1) * 4;
		std::lock_guard lock(gMutex);
		if(pt == 205 && fmt == 1)
			gReport.nack++;
		else if(pt == 206 && fmt == 1)
			gReport.pli++;
		else if(pt == 206 && fmt == 15)
			gReport.remb++;
		else if(pt == 201)
			gReport.receiverReports++;
		offset += length;
	}
	return 0;
}

void StartMedia(std::shared_ptr<Console> console)
{
	console->media = std::thread([console] {
		const auto units = LoadAccessUnits(gClipPath);
		Log("clip: " + std::to_string(units.size()) + " pictures");
		int error = 0;
		OpusEncoder *encoder = opus_encoder_create(48000, 2, OPUS_APPLICATION_AUDIO, &error);
		std::vector<int16_t> pcm(960 * 2);
		std::vector<unsigned char> packet(4000);
		double phase = 0;
		const auto start = std::chrono::steady_clock::now();
		int64_t frame = 0;
		int64_t audioFrame = 0;
		bool rumbleSent = false;
		while(!gStop && console->live)
		{
			const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
			// the picture at 60 frames per second
			while(frame < static_cast<int64_t>(elapsed * 60.0) + 1 && !units.empty())
			{
				const auto &unit = units[static_cast<size_t>(frame % static_cast<int64_t>(units.size()))];
				try
				{
					console->video->sendFrame(reinterpret_cast<const std::byte *>(unit.data()), unit.size(),
							rtc::FrameInfo(std::chrono::duration<double>(static_cast<double>(frame) / 60.0)));
				}
				catch(const std::exception &e)
				{
					Log(std::string("video send: ") + e.what());
				}
				frame++;
				std::lock_guard lock(gMutex);
				gReport.framesSent++;
			}
			// the sound: a 440 Hz tone in 20 ms packets
			while(audioFrame < static_cast<int64_t>(elapsed * 50.0) + 1 && encoder)
			{
				// (silence first when asked: a game that waits, then calls the player)
				const double level = static_cast<double>(audioFrame) / 50.0 < gQuietUntil ? 0.0 : 3000.0;
				for(int i = 0; i < 960; i++)
				{
					const auto v = static_cast<int16_t>(std::sin(phase) * level);
					pcm[2 * i] = v;
					pcm[2 * i + 1] = v;
					phase += 2.0 * 3.14159265358979 * 440.0 / 48000.0;
				}
				const int bytes = opus_encode(encoder, pcm.data(), 960, packet.data(), static_cast<opus_int32>(packet.size()));
				if(bytes > 0)
				{
					try
					{
						console->audio->sendFrame(reinterpret_cast<const std::byte *>(packet.data()), static_cast<size_t>(bytes),
								rtc::FrameInfo(std::chrono::duration<double>(static_cast<double>(audioFrame) / 50.0)));
					}
					catch(const std::exception &)
					{
					}
					std::lock_guard lock(gMutex);
					gReport.audioPacketsSent++;
				}
				audioFrame++;
			}
			// one rumble, two seconds in (or when asked): both motors at half, 300 ms
			if(!rumbleSent && elapsed > gRumbleAt)
			{
				rumbleSent = true;
				const uint8_t rumble[13] = { 128, 0, 0, 0, 50, 50, 0, 0, 0x2C, 0x01, 0, 0, 0 };
				console->input->send(reinterpret_cast<const std::byte *>(rumble), sizeof(rumble));
				Log("rumble sent");
			}
			Sleep(2);
		}
		if(encoder)
			opus_encoder_destroy(encoder);
	});
}

std::shared_ptr<Console> MakeConsole(const std::string &offer)
{
	auto console = std::make_shared<Console>();
	rtc::Configuration config;
	console->pc = std::make_shared<rtc::PeerConnection>(config);
	std::weak_ptr<Console> weak = console;
	console->pc->onLocalDescription([weak](rtc::Description description) {
		if(auto c = weak.lock())
		{
			std::lock_guard lock(gMutex);
			c->answer = std::string(description);
		}
	});
	console->pc->onLocalCandidate([weak](rtc::Candidate candidate) {
		if(auto c = weak.lock())
		{
			std::lock_guard lock(gMutex);
			c->candidates.push_back("a=" + candidate.candidate());
		}
	});
	console->pc->onGatheringStateChange([weak](rtc::PeerConnection::GatheringState state) {
		if(state == rtc::PeerConnection::GatheringState::Complete)
			if(auto c = weak.lock())
			{
				std::lock_guard lock(gMutex);
				c->gathered = true;
			}
	});
	console->pc->onStateChange([](rtc::PeerConnection::State state) {
		std::ostringstream text;
		text << "peer state " << state;
		Log(text.str());
	});
	console->pc->onTrack([weak](std::shared_ptr<rtc::Track> track) {
		auto c = weak.lock();
		if(!c)
			return;
		auto description = track->description();
		const bool isVideo = description.type() == "video";
		const uint32_t ssrc = isVideo ? 0x11223344 : 0x55667788;
		description.addSSRC(ssrc, isVideo ? "fake-video" : "fake-audio", "fake", isVideo ? "fake-video" : "fake-audio");
		track->setDescription(description);
		if(isVideo)
		{
			c->video = track;
			// the payload type the client offered first (H.264 Main)
			c->videoConfig = std::make_shared<rtc::RtpPacketizationConfig>(ssrc, "fake", static_cast<uint8_t>(102), rtc::H264RtpPacketizer::ClockRate);
			auto packetizer = std::make_shared<rtc::H264RtpPacketizer>(rtc::NalUnit::Separator::StartSequence, c->videoConfig);
			packetizer->addToChain(std::make_shared<rtc::RtcpSrReporter>(c->videoConfig));
			packetizer->addToChain(std::make_shared<rtc::RtcpNackResponder>());
			packetizer->addToChain(std::make_shared<Dropper>());
			track->setMediaHandler(packetizer);
			track->onMessage(
					[](rtc::binary data) { RtcpFeedback(data.data(), data.size()); }, nullptr);
		}
		else
		{
			c->audio = track;
			c->audioConfig = std::make_shared<rtc::RtpPacketizationConfig>(ssrc, "fake", static_cast<uint8_t>(111), rtc::OpusRtpPacketizer::DefaultClockRate);
			auto packetizer = std::make_shared<rtc::OpusRtpPacketizer>(c->audioConfig);
			packetizer->addToChain(std::make_shared<rtc::RtcpSrReporter>(c->audioConfig));
			track->setMediaHandler(packetizer);
		}
		Log(std::string("track ") + description.mid() + (isVideo ? " (video)" : " (audio)"));
	});
	console->pc->onDataChannel([weak](std::shared_ptr<rtc::DataChannel> channel) {
		auto c = weak.lock();
		if(!c)
			return;
		const std::string label = channel->label();
		Log("data channel " + label + " (" + channel->protocol() + ")");
		auto text = [](rtc::message_variant data) {
			if(std::holds_alternative<rtc::string>(data))
				return std::get<rtc::string>(data);
			const auto &b = std::get<rtc::binary>(data);
			return std::string(reinterpret_cast<const char *>(b.data()), b.size());
		};
		if(label == "message")
		{
			c->message = channel;
			channel->onMessage([weak, text](rtc::message_variant data) {
				auto c = weak.lock();
				if(!c)
					return;
				const json message = json::parse(text(data), nullptr, false);
				const std::string type = message.value("type", "");
				if(type == "Handshake")
				{
					{
						std::lock_guard lock(gMutex);
						gReport.handshake = true;
					}
					c->message->send(json({ { "type", "HandshakeAck" }, { "version", "messageV1" }, { "id", message.value("id", "") }, { "cv", "" } }).dump());
					Log("handshake answered");
					if(!c->live.exchange(true))
						StartMedia(c);
				}
				else if(type == "Message")
				{
					std::lock_guard lock(gMutex);
					gReport.configTargets.push_back(message.value("target", ""));
				}
			});
		}
		else if(label == "control")
		{
			c->control = channel;
			channel->onMessage([text](rtc::message_variant data) {
				const json message = json::parse(text(data), nullptr, false);
				const std::string name = message.value("message", "");
				std::lock_guard lock(gMutex);
				if(name == "authorizationRequest" && message.value("accessKey", "") == "4BDB3609-C1F1-4195-9B37-FEFF45DA8B8E")
					gReport.authorization = true;
				else if(name == "gamepadChanged")
					gReport.gamepadChanged++;
				else if(name == "videoKeyframeRequested")
					gReport.keyframeRequests++;
			});
		}
		else if(label == "input")
		{
			c->input = channel;
			channel->onMessage([](rtc::message_variant data) {
				if(!std::holds_alternative<rtc::binary>(data))
					return;
				const auto &b = std::get<rtc::binary>(data);
				const auto *p = reinterpret_cast<const uint8_t *>(b.data());
				if(b.size() < 14)
					return;
				const uint16_t type = static_cast<uint16_t>(p[0] | (p[1] << 8));
				std::lock_guard lock(gMutex);
				gReport.inputPackets++;
				if(type == 8 && b.size() == 15)
					gReport.clientMetadata = true;
				if(type & 2)
				{
					size_t offset = 14;
					if(type & 1)
						offset += 1 + 28 * p[offset];
					if(offset + 1 + 23 <= b.size() && p[offset] >= 1)
						gReport.buttonsSeen |= static_cast<uint32_t>(p[offset + 2] | (p[offset + 3] << 8));
				}
			});
		}
	});
	console->pc->setRemoteDescription(rtc::Description(offer, rtc::Description::Type::Offer));
	return console;
}

// ------------------------------------------------------------------ the streaming servers (HTTP)

struct HttpRequest
{
	std::string method;
	std::string path;
	std::string body;
};

bool ReadRequest(SOCKET socket, HttpRequest &out)
{
	std::string data;
	char buffer[8192];
	size_t headerEnd = std::string::npos;
	while(headerEnd == std::string::npos)
	{
		const int got = recv(socket, buffer, sizeof(buffer), 0);
		if(got <= 0)
			return false;
		data.append(buffer, static_cast<size_t>(got));
		headerEnd = data.find("\r\n\r\n");
	}
	std::istringstream head(data.substr(0, headerEnd));
	std::string line;
	std::getline(head, line);
	std::istringstream first(line);
	first >> out.method >> out.path;
	size_t length = 0;
	while(std::getline(head, line))
	{
		std::string lower = line;
		for(auto &ch : lower)
			ch = static_cast<char>(tolower(static_cast<unsigned char>(ch)));
		if(lower.rfind("content-length:", 0) == 0)
			length = static_cast<size_t>(std::stoul(line.substr(15)));
	}
	out.body = data.substr(headerEnd + 4);
	while(out.body.size() < length)
	{
		const int got = recv(socket, buffer, sizeof(buffer), 0);
		if(got <= 0)
			return false;
		out.body.append(buffer, static_cast<size_t>(got));
	}
	return true;
}

void Respond(SOCKET socket, int status, const std::string &body)
{
	const char *reason = status == 200 ? "OK" : status == 204 ? "No Content" : status == 404 ? "Not Found" : "Error";
	std::string text = "HTTP/1.1 " + std::to_string(status) + " " + reason + "\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "
					 + std::to_string(body.size()) + "\r\n\r\n" + body;
	send(socket, text.data(), static_cast<int>(text.size()), 0);
}

int gStateCalls = 0;

void Handle(SOCKET socket)
{
	HttpRequest request;
	if(!ReadRequest(socket, request))
		return;
	const std::string session = "/v5/sessions/home/FAKE-SESSION";
	if(request.method == "GET" && request.path.rfind("/v6/servers/home", 0) == 0)
	{
		Respond(socket, 200, json({ { "totalItems", 1 },
										 { "results", json::array({ { { "deviceName", gConsoleName }, { "serverId", "FAKE0001" }, { "powerState", "On" },
															  { "consoleType", "XboxSeriesX" }, { "playPath", "" }, { "outOfHomeWarning", false },
															  { "wirelessWarning", false }, { "isDevKit", false } } }) },
										 { "continuationToken", nullptr } })
									 .dump());
		return;
	}
	if(request.method == "POST" && request.path == "/v5/sessions/home/play")
	{
		{
			std::lock_guard lock(gMutex);
			gReport.plays++;
		}
		gStateCalls = 0;
		Respond(socket, 200, json({ { "sessionPath", "v5/sessions/home/FAKE-SESSION" }, { "sessionId", "FAKE-SESSION" }, { "state", "Provisioning" } }).dump());
		return;
	}
	if(request.method == "GET" && request.path == session + "/state")
	{
		Respond(socket, 200, json({ { "state", ++gStateCalls >= 2 ? "Provisioned" : "Provisioning" } }).dump());
		return;
	}
	if(request.method == "GET" && request.path == session + "/configuration")
	{
		Respond(socket, 200, json({ { "serverDetails", json::object() } }).dump());
		return;
	}
	if(request.method == "POST" && request.path == session + "/sdp")
	{
		const json body = json::parse(request.body, nullptr, false);
		const std::string offer = body.value("sdp", "");
		{
			std::lock_guard lock(gMutex);
			std::istringstream in(offer);
			std::string line;
			bool video = false;
			while(std::getline(in, line))
			{
				if(line.rfind("m=", 0) == 0)
					video = line.rfind("m=video", 0) == 0;
				if(video && (line.rfind("a=rtpmap", 0) == 0 || line.rfind("a=fmtp", 0) == 0 || line.rfind("a=rtcp-fb", 0) == 0 || line.rfind("b=", 0) == 0))
					gReport.offerVideoLines += line + "\n";
			}
		}
		gConsole = MakeConsole(offer);
		Respond(socket, 200, "{}");
		return;
	}
	if(request.method == "GET" && request.path == session + "/sdp")
	{
		std::string answer;
		{
			std::lock_guard lock(gMutex);
			if(gConsole)
				answer = gConsole->answer;
		}
		if(answer.empty())
			Respond(socket, 204, "");
		else
			Respond(socket, 200, json({ { "exchangeResponse", json({ { "sdp", answer }, { "sdpType", "answer" }, { "status", "success" } }).dump() } }).dump());
		return;
	}
	if(request.method == "POST" && request.path == session + "/ice")
	{
		const json body = json::parse(request.body, nullptr, false);
		if(gConsole && body.contains("candidate") && body["candidate"].is_array())
		{
			for(const json &entry : body["candidate"])
			{
				try
				{
					gConsole->pc->addRemoteCandidate(rtc::Candidate(entry.value("candidate", ""), entry.value("sdpMid", "0")));
				}
				catch(const std::exception &e)
				{
					Log(std::string("client candidate refused: ") + e.what());
				}
			}
			Log("client candidates: " + std::to_string(body["candidate"].size()));
		}
		Respond(socket, 200, "{}");
		return;
	}
	if(request.method == "GET" && request.path == session + "/ice")
	{
		json list = json::array();
		bool ready = false;
		{
			std::lock_guard lock(gMutex);
			if(gConsole && gConsole->gathered)
			{
				ready = true;
				for(const std::string &candidate : gConsole->candidates)
					list.push_back({ { "candidate", candidate }, { "messageType", "iceCandidate" }, { "sdpMLineIndex", "0" }, { "sdpMid", "0" } });
				list.push_back({ { "candidate", "a=end-of-candidates" }, { "messageType", "iceCandidate" }, { "sdpMLineIndex", "0" }, { "sdpMid", "0" } });
			}
		}
		if(!ready)
			Respond(socket, 204, "");
		else
			Respond(socket, 200, json({ { "exchangeResponse", list.dump() } }).dump());
		return;
	}
	if(request.method == "POST" && request.path == session + "/keepalive")
	{
		{
			std::lock_guard lock(gMutex);
			gReport.keepalives++;
		}
		Respond(socket, 200, "{}");
		return;
	}
	if(request.method == "DELETE" && request.path == session)
	{
		{
			std::lock_guard lock(gMutex);
			gReport.deleted = true;
		}
		Log("session deleted by the client");
		Respond(socket, 200, "{}");
		gStop = true;
		return;
	}
	Log("unknown call: " + request.method + " " + request.path);
	Respond(socket, 404, "{}");
}

} // namespace

int main(int argc, char **argv)
{
	int port = 47990;
	int seconds = 30;
	for(int i = 1; i + 1 < argc; i += 2)
	{
		const std::string name = argv[i];
		if(name == "--port")
			port = std::atoi(argv[i + 1]);
		else if(name == "--clip")
			gClipPath = argv[i + 1];
		else if(name == "--seconds")
			seconds = std::atoi(argv[i + 1]);
		else if(name == "--report")
			gReportPath = argv[i + 1];
		else if(name == "--drop")
			gDropEvery = std::atoi(argv[i + 1]);
		else if(name == "--name")
			gConsoleName = argv[i + 1];
		else if(name == "--quiet-until")
			gQuietUntil = std::atof(argv[i + 1]);
		else if(name == "--rumble-at")
			gRumbleAt = std::atof(argv[i + 1]);
	}
	rtc::InitLogger(rtc::LogLevel::Warning);
	WSADATA wsa{};
	WSAStartup(MAKEWORD(2, 2), &wsa);
	SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	sockaddr_in address{};
	address.sin_family = AF_INET;
	address.sin_port = htons(static_cast<u_short>(port));
	inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
	if(bind(listener, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0 || listen(listener, 8) != 0)
	{
		std::cerr << "cannot listen on 127.0.0.1:" << port << std::endl;
		return 1;
	}
	Log("listening on http://127.0.0.1:" + std::to_string(port));
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
	while(!gStop && std::chrono::steady_clock::now() < deadline)
	{
		fd_set set;
		FD_ZERO(&set);
		FD_SET(listener, &set);
		timeval wait{ 0, 200000 };
		if(select(0, &set, nullptr, nullptr, &wait) <= 0)
			continue;
		SOCKET client = accept(listener, nullptr, nullptr);
		if(client == INVALID_SOCKET)
			continue;
		Handle(client);
		shutdown(client, SD_BOTH);
		closesocket(client);
	}
	gStop = true;
	if(gConsole)
	{
		gConsole->live = false;
		if(gConsole->media.joinable())
			gConsole->media.join();
		gConsole->pc->close();
	}
	closesocket(listener);
	WriteReport();
	Log("done");
	return 0;
}
