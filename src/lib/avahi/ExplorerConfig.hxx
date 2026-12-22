// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#pragma once

#include <avahi-common/address.h>

#include <memory>
#include <string>
#include <string_view>

class FileLineParser;

namespace Avahi {

class Client;
class ServiceExplorer;
class ServiceExplorerListener;
class ErrorHandler;

struct ServiceExplorerConfig {
	std::string service, domain, interface;

	AvahiProtocol protocol = AVAHI_PROTO_UNSPEC;

	bool IsEnabled() const noexcept {
		return !service.empty();
	}

	/**
	 * Parse a configuration file line.
	 *
	 * Throws on error.
	 *
	 * @return false if the name was not recognized
	 */
	bool ParseLine(std::string_view name, FileLineParser &line);

	/**
	 * Check whether the configuration is formally correct.
	 * Throws on error.
	 */
	void Check() const;

	/**
	 * Create a #ServiceExplorer instance for this configuration.
	 *
	 * IsEnabled() must be true.
	 *
	 * Throws on error.
	 */
	std::unique_ptr<ServiceExplorer> Create(Client &client,
						ServiceExplorerListener &listener,
						ErrorHandler &error_handler) const;
};

} // namespace Avahi
