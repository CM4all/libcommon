// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#pragma once

#include "SimpleResponse.hxx"
#include "Control.hxx"
#include "Output.hxx"
#include "SimpleInput.hxx"
#include "util/Cancellable.hxx"

#include <cassert>
#include <exception>

struct WasSocket;

namespace Was {

struct SimpleRequest;

class SimpleClientHandler {
public:
	virtual void OnWasError(std::exception_ptr error) noexcept = 0;
};

class SimpleResponseHandler {
public:
	/**
	 * A response was received.
	 *
	 * @return false if the #SimpleClient has been closed or
	 * destroyed
	 */
	virtual bool OnWasResponse(SimpleResponse &&response) noexcept = 0;

	/**
	 * @return false if the #SimpleClient has been closed or
	 * destroyed
	 */
	virtual bool OnWasError(std::exception_ptr error) noexcept = 0;
};

/**
 * A "simple" WAS client connection.
 */
class SimpleClient final
	: ControlHandler, OutputHandler,
	  SimpleInputHandler,
	  Cancellable
{
	Control control;
	SimpleInput input;
	Output output;

	SimpleClientHandler &handler;

	SimpleResponse response;

	SimpleResponseHandler *response_handler = nullptr;

	enum class State {
		IDLE,
		HEADERS,
		BODY,
	} state = State::IDLE;

	bool stopping = false;

public:
	SimpleClient(EventLoop &event_loop, WasSocket &&socket,
		     SimpleClientHandler &_handler) noexcept;

	auto &GetEventLoop() const noexcept {
		return control.GetEventLoop();
	}

	/**
	 * Close all sockets/pipes.  There must not be a pending
	 * request.  Only for (unit) test purposes.
	 */
	void Close() noexcept {
		assert(state == State::IDLE);

		control.Close();
		input.Close();
		output.Close();
	}

	bool IsStopping() const noexcept {
		return stopping;
	}

	/**
	 * Send a request.  Must not be called after an error has
	 * closed the client.
	 *
	 * @return false if the request could not be submitted; this
	 * includes the case where a previous request is still being
	 * canceled (see IsStopping()), because the peer's PREMATURE
	 * reply to our STOP is still outstanding and the body pipe has
	 * not been resynchronized yet
	 */
	bool SendRequest(SimpleRequest &&request,
			 SimpleResponseHandler &_response_handler,
			 CancellablePointer &cancel_ptr) noexcept;

	bool SendRequest(SimpleRequest &&request,
			 std::unique_ptr<OutputProducer> &&request_body,
			 SimpleResponseHandler &_response_handler,
			 CancellablePointer &cancel_ptr) noexcept;

private:
	/**
	 * Abort receiving the response status/headers from the WAS server.
	 */
	void AbortError(std::exception_ptr error) noexcept;

	void AbortProtocolError(const char *msg) noexcept;

	/* virtual methods from class Was::ControlHandler */
	bool OnWasControlPacket(enum was_command cmd,
				std::span<const std::byte> payload) noexcept override;
	bool OnWasControlDrained() noexcept override;
	void OnWasControlDone() noexcept override;
	void OnWasControlHangup() noexcept override;
	void OnWasControlError(std::exception_ptr ep) noexcept override;

	/* virtual methods from class Was::OutputHandler */
	bool OnWasOutputLength(uint_least64_t length) noexcept override;
	void OnWasOutputEnd() noexcept override;
	void OnWasOutputError(std::exception_ptr &&error) noexcept override;

	/* virtual methods from class Was::SimpleInputHandler */
	void OnWasInput(DisposableBuffer input) noexcept override;
	void OnWasInputHangup() noexcept override;
	void OnWasInputError(std::exception_ptr error) noexcept override;

	/* virtual methods from class Cancellable */
	void Cancel() noexcept override;
};

} // namespace Was
