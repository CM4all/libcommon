// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "event/net/BufferedSocket.hxx"
#include "event/FineTimerEvent.hxx"
#include "event/Loop.hxx"
#include "net/SocketPair.hxx"
#include "net/SocketProtocolError.hxx"
#include "net/UniqueSocketDescriptor.hxx"
#include "util/SpanCast.hxx"

#include <gtest/gtest.h>

#include <string>

using std::string_view_literals::operator""sv;

namespace {

/**
 * Consumes only complete messages of #message_size bytes.
 */
struct Handler final : BufferedSocketHandler {
	EventLoop &event_loop;
	BufferedSocket socket{event_loop};

	FineTimerEvent timeout{event_loop, BIND_THIS_METHOD(OnTimeout)};

	std::size_t message_size = 4;

	/**
	 * Consume the remaining (partial) data after the peer has
	 * closed the socket?
	 */
	bool consume_on_close = false;

	bool closed = false;

	std::string received;
	unsigned n_data_after_close = 0, n_end = 0, n_error = 0;
	std::exception_ptr error;

	explicit Handler(EventLoop &_event_loop) noexcept
		:event_loop(_event_loop) {}

	~Handler() noexcept {
		if (socket.IsValid()) {
			if (socket.IsConnected())
				socket.Close();
			socket.Destroy();
		}
	}

	void Run() noexcept {
		timeout.Schedule(std::chrono::seconds{5});
		event_loop.Run();
	}

	/* virtual methods from class BufferedSocketHandler */
	BufferedResult OnBufferedData() override {
		if (closed)
			++n_data_after_close;

		const auto r = socket.ReadBuffer();
		if (r.size() < message_size && !(closed && consume_on_close))
			return BufferedResult::MORE;

		received.append(ToStringView(r));
		socket.DisposeConsumed(r.size());
		return BufferedResult::OK;
	}

	bool OnBufferedClosed() noexcept override {
		closed = true;
		socket.Close();
		return true;
	}

	bool OnBufferedEnd() override {
		++n_end;
		event_loop.Break();
		return true;
	}

	bool OnBufferedWrite() override {
		return true;
	}

	void OnBufferedError(std::exception_ptr _error) noexcept override {
		++n_error;
		error = std::move(_error);

		if (socket.IsConnected())
			socket.Close();
		socket.Destroy();

		event_loop.Break();
	}

private:
	void OnTimeout() noexcept {
		event_loop.Break();
	}
};

class BufferedSocketTest : public testing::TestWithParam<bool> {
protected:
	EventLoop event_loop;

	void SetUp() override {
#ifdef HAVE_URING
		if (GetParam()) {
			try {
				event_loop.EnableUring(64, 0);
			} catch (...) {
				GTEST_SKIP() << "io_uring not available";
			}
		}
#else
		if (GetParam())
			GTEST_SKIP() << "io_uring not available";
#endif
	}

	/**
	 * Send the given data from the peer, then close the peer.
	 */
	void Start(Handler &handler, std::string_view data) {
		auto [a, b] = CreateSocketPairNonBlock(SOCK_STREAM);

		ASSERT_EQ(b.Write(AsBytes(data)), static_cast<ssize_t>(data.size()));
		b.Close();

		handler.socket.Init(a.Release(), FdType::FD_SOCKET,
				    std::chrono::seconds{5}, handler);

#ifdef HAVE_URING
		if (GetParam()) {
			handler.socket.EnableUring(*event_loop.GetUring());
			return;
		}
#endif

		handler.socket.ScheduleRead();
	}
};

} // anonymous namespace

/**
 * The peer sends a partial message and closes: the remaining data is
 * offered to the handler again, and its MORE results in a "closed
 * prematurely" error.
 */
TEST_P(BufferedSocketTest, ClosedPrematurely)
{
	Handler handler{event_loop};
	Start(handler, "abc"sv);
	handler.Run();

	EXPECT_TRUE(handler.closed);
	EXPECT_GE(handler.n_data_after_close, 1U);
	EXPECT_EQ(handler.n_end, 0U);
	ASSERT_EQ(handler.n_error, 1U);
	EXPECT_THROW(std::rethrow_exception(handler.error),
		     SocketClosedPrematurelyError);
	EXPECT_TRUE(handler.received.empty());
}

/**
 * Like ClosedPrematurely, but the handler consumes the remaining data
 * after the close: this results in OnBufferedEnd().
 */
TEST_P(BufferedSocketTest, ConsumeAfterClose)
{
	Handler handler{event_loop};
	handler.consume_on_close = true;
	Start(handler, "abc"sv);
	handler.Run();

	EXPECT_TRUE(handler.closed);
	EXPECT_GE(handler.n_data_after_close, 1U);
	EXPECT_EQ(handler.n_end, 1U);
	EXPECT_EQ(handler.n_error, 0U);
	EXPECT_EQ(handler.received, "abc"sv);
}

/**
 * A complete message followed by a close: OnBufferedEnd().
 */
TEST_P(BufferedSocketTest, CompleteMessage)
{
	Handler handler{event_loop};
	Start(handler, "abcd"sv);
	handler.Run();

	EXPECT_TRUE(handler.closed);
	EXPECT_EQ(handler.n_end, 1U);
	EXPECT_EQ(handler.n_error, 0U);
	EXPECT_EQ(handler.received, "abcd"sv);
}

INSTANTIATE_TEST_SUITE_P(BufferedSocket, BufferedSocketTest,
			 testing::Values(false, true),
			 [](const testing::TestParamInfo<bool> &i){
				 return i.param ? "Uring" : "Epoll";
			 });
