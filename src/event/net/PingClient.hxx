// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#pragma once

#include "event/SocketEvent.hxx"
#include "net/IPv4Address.hxx"

#include <exception>

class PingClientHandler {
public:
	virtual void PingResponse() noexcept = 0;
	virtual void PingError(std::exception_ptr ep) noexcept = 0;
};

/**
 * Sends a "ping" (ICMP echo-request) to the server, and waits for the
 * reply.
 */
class PingClient final {
	SocketEvent event;

	PingClientHandler &handler;

	/**
	 * The address passed to Start(); replies from other hosts
	 * are ignored.
	 */
	IPv4Address peer_address;

	uint16_t ident;
	uint16_t sequence = 0;

public:
	PingClient(EventLoop &event_loop,
		   PingClientHandler &_handler) noexcept;

	~PingClient() noexcept {
		event.Close();
	}

	/**
	 * Is the #PingClient class available?
	 */
	[[gnu::const]]
	static bool IsAvailable() noexcept;

	auto &GetEventLoop() const noexcept {
		return event.GetEventLoop();
	}

	bool IsPending() const noexcept {
		return event.GetScheduledFlags() != 0;
	}

	void Start(const IPv4Address &address) noexcept;

	void Cancel() noexcept {
		event.Cancel();
	}

private:
	bool CanReuseSocket() const noexcept {
		return event.IsDefined();
	}

	void ScheduleRead() noexcept;
	void EventCallback(unsigned events) noexcept;

	void Read() noexcept;
};
