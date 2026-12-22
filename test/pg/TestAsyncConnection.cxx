// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "pg/AsyncConnection.hxx"
#include "event/FineTimerEvent.hxx"
#include "event/Loop.hxx"
#include "net/IPv4Address.hxx"
#include "net/SocketAddress.hxx"
#include "net/StaticSocketAddress.hxx"
#include "net/SocketError.hxx"
#include "net/UniqueSocketDescriptor.hxx"

#include <fmt/format.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <thread>

#include <arpa/inet.h> // for htonl()
#include <sys/socket.h>
#include <unistd.h> // for alarm()

using std::string_view_literals::operator""sv;

namespace {

static bool
ReadFull(SocketDescriptor s, std::span<std::byte> dest) noexcept
{
	while (!dest.empty()) {
		const auto nbytes = s.Read(dest);
		if (nbytes <= 0)
			return false;
		dest = dest.subspan(nbytes);
	}

	return true;
}

static void
AppendU32(std::string &s, uint32_t value) noexcept
{
	value = htonl(value);
	s.append(reinterpret_cast<const char *>(&value), sizeof(value));
}

static void
AppendMessage(std::string &s, char type, std::string_view payload) noexcept
{
	s.push_back(type);
	AppendU32(s, 4 + payload.size());
	s.append(payload);
}

/**
 * A fake PostgreSQL server which accepts one connection and answers
 * every query with a COPY response.
 */
class CopyServer {
	UniqueSocketDescriptor listener;
	std::thread thread;

public:
	CopyServer() {
		if (!listener.Create(AF_INET, SOCK_STREAM, 0) ||
		    !listener.Bind(IPv4Address{IPv4Address::Loopback(), 0}) ||
		    !listener.Listen(1))
			throw MakeSocketError("Failed to listen");

		thread = std::thread{[this]{ Run(); }};
	}

	~CopyServer() noexcept {
		thread.join();
	}

	unsigned GetPort() const noexcept {
		return listener.GetLocalAddress().GetPort();
	}

private:
	void Run() noexcept {
		auto s = listener.Accept();
		if (!s.IsDefined())
			return;

		/* the startup message */
		uint32_t length;
		if (!ReadFull(s, std::as_writable_bytes(std::span{&length, 1})))
			return;

		std::string buffer(ntohl(length) - 4, '\0');
		if (!ReadFull(s, std::as_writable_bytes(std::span{buffer})))
			return;

		std::string response;
		AppendMessage(response, 'R', "\0\0\0\0"sv); // AuthenticationOk
		AppendMessage(response, 'S', "client_encoding\0UTF8\0"sv);
		AppendMessage(response, 'S', "server_version\0" "16.0\0"sv);
		AppendMessage(response, 'Z', "I"sv); // ReadyForQuery
		(void)s.Write(std::as_bytes(std::span{response}));

		while (true) {
			char type;
			if (!ReadFull(s, std::as_writable_bytes(std::span{&type, 1})) ||
			    !ReadFull(s, std::as_writable_bytes(std::span{&length, 1})))
				return;

			buffer.resize(ntohl(length) - 4);
			if (!ReadFull(s, std::as_writable_bytes(std::span{buffer})))
				return;

			if (type == 'Q') {
				/* CopyOutResponse, text format, no columns */
				response.clear();
				AppendMessage(response, 'H', "\0\0\0"sv);
				(void)s.Write(std::as_bytes(std::span{response}));
			} else if (type == 'X')
				return;
		}
	}
};

struct Handler final : Pg::AsyncConnectionHandler, Pg::AsyncResultHandler {
	EventLoop &event_loop;
	Pg::AsyncConnection connection;

	FineTimerEvent timer{event_loop, BIND_THIS_METHOD(OnTimer)};

	unsigned n_results = 0, n_result_errors = 0, n_errors = 0, n_timer = 0;

	Handler(EventLoop &_event_loop, std::string &&conninfo)
		:event_loop(_event_loop),
		 connection(event_loop, Pg::Config{.connect = std::move(conninfo)},
			    *this)
	{
		connection.DisableAutoReconnect();
	}

	/* virtual methods from Pg::AsyncConnectionHandler */
	void OnConnect() override {
		connection.SendQuery(*this, "COPY foo TO STDOUT");
	}

	void OnDisconnect() noexcept override {}
	void OnNotify(const char *) override {}

	void OnError(std::exception_ptr) noexcept override {
		++n_errors;
	}

	/* virtual methods from Pg::AsyncResultHandler */
	void OnResult(Pg::Result &&) override {
		++n_results;
	}

	void OnResultEnd() override {
		event_loop.Break();
	}

	void OnResultError() noexcept override {
		++n_result_errors;

		/* the EventLoop must still be able to run other
		   events */
		timer.Schedule(std::chrono::milliseconds{10});
	}

private:
	void OnTimer() noexcept {
		++n_timer;
		event_loop.Break();
	}
};

} // anonymous namespace

TEST(AsyncConnection, CopyResponse)
{
	/* without the fix, the EventLoop would spin forever */
	alarm(10);

	CopyServer server;

	EventLoop event_loop;
	Handler handler{
		event_loop,
		fmt::format("host=127.0.0.1 port={} sslmode=disable gssencmode=disable user=dummy"sv,
			    server.GetPort()),
	};
	handler.connection.Connect();
	event_loop.Run();

	alarm(0);

	EXPECT_EQ(handler.n_results, 0U);
	EXPECT_EQ(handler.n_result_errors, 1U);
	EXPECT_EQ(handler.n_errors, 1U);
	EXPECT_EQ(handler.n_timer, 1U);
	EXPECT_FALSE(handler.connection.IsReady());

	handler.connection.Disconnect();
}
