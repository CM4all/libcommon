// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "event/net/djb/NetstringClient.hxx"
#include "event/FineTimerEvent.hxx"
#include "event/Loop.hxx"
#include "net/SocketProtocolError.hxx"
#include "io/UniqueFileDescriptor.hxx"
#include "util/SpanCast.hxx"

#include <gtest/gtest.h>

using std::string_view_literals::operator""sv;

namespace {

struct Handler final : NetstringClientHandler {
	EventLoop &event_loop;

	std::exception_ptr error;
	unsigned n_responses = 0, n_errors = 0;

	explicit Handler(EventLoop &_event_loop) noexcept
		:event_loop(_event_loop) {}

	void OnNetstringResponse(AllocatedArray<std::byte> &&) noexcept override {
		++n_responses;
		event_loop.Break();
	}

	void OnNetstringError(std::exception_ptr _error) noexcept override {
		++n_errors;
		error = std::move(_error);
		event_loop.Break();
	}
};

struct Breaker {
	EventLoop &event_loop;
	FineTimerEvent timer{event_loop, BIND_THIS_METHOD(OnTimer)};

	explicit Breaker(EventLoop &_event_loop) noexcept
		:event_loop(_event_loop) {}

	void Schedule(Event::Duration d) noexcept {
		timer.Schedule(d);
	}

private:
	void OnTimer() noexcept {
		event_loop.Break();
	}
};

} // anonymous namespace

/**
 * The peer closes its response pipe without writing a response;
 * this must be reported immediately (and only once), without
 * waiting for the timeout.
 */
TEST(NetstringClient, PipeClosedWithoutResponse)
{
	EventLoop event_loop;
	Handler handler{event_loop};
	Breaker breaker{event_loop};

	UniqueFileDescriptor request_r, request_w;
	ASSERT_TRUE(UniqueFileDescriptor::CreatePipeNonBlock(request_r, request_w));

	UniqueFileDescriptor response_r, response_w;
	ASSERT_TRUE(UniqueFileDescriptor::CreatePipeNonBlock(response_r, response_w));

	/* the peer closes without responding */
	response_w.Close();

	NetstringClient client{event_loop, 4096, handler};
	client.Request(request_w.Release(), response_r.Release(),
		       {AsBytes("hello"sv)});

	breaker.Schedule(std::chrono::seconds{5});
	event_loop.Run();

	ASSERT_EQ(handler.n_responses, 0U);
	ASSERT_EQ(handler.n_errors, 1U);
	EXPECT_THROW(std::rethrow_exception(handler.error),
		     SocketClosedPrematurelyError);

	/* the client must not be invoked again */
	breaker.Schedule(std::chrono::milliseconds{100});
	event_loop.Run();

	EXPECT_EQ(handler.n_responses, 0U);
	EXPECT_EQ(handler.n_errors, 1U);
}
