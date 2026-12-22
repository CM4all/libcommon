// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "ExplorerConfig.hxx"
#include "Check.hxx"
#include "Explorer.hxx"
#include "lib/fmt/SystemError.hxx"
#include "util/StringAPI.hxx"

#include <cassert>

#include <net/if.h>

using std::string_view_literals::operator""sv;

namespace Avahi {

void
ServiceExplorerConfig::SetOption(std::string_view name, std::string_view value)
{
	if (name == "service"sv) {
		if (!service.empty())
			throw std::runtime_error{"Duplicate Zeroconf service"};

		service = MakeZeroconfServiceType(value, "_tcp"sv);
	} else if (name == "domain"sv) {
		if (!domain.empty())
			throw std::runtime_error{"Duplicate Zeroconf domain"};

		domain = value;
	} else if (name == "interface"sv) {
		if (service.empty())
			throw std::runtime_error{"Zeroconf interface without service"};

		if (!interface.empty())
			throw std::runtime_error{"Duplicate Zeroconf interface"};

		interface = value;
	} else if (name == "protocol"sv) {
		if (service.empty())
			throw std::runtime_error{"Zeroconf protocol without service"};

		if (protocol != AVAHI_PROTO_UNSPEC)
			throw std::runtime_error{"Duplicate Zeroconf protocol"};

		if (value == "inet"sv)
			protocol = AVAHI_PROTO_INET;
		else if (value == "inet6"sv)
			protocol = AVAHI_PROTO_INET6;
		else
			throw std::runtime_error{"Unrecognized Zeroconf protocol"};
	} else
		throw std::runtime_error{"Unrecognized Zeroconf option"};
}

void
ServiceExplorerConfig::Check() const
{
	if (IsEnabled()) {
	} else {
		if (!domain.empty())
			throw std::runtime_error{"Zeroconf service missing"};
	}
}

std::unique_ptr<Avahi::ServiceExplorer>
ServiceExplorerConfig::Create(Avahi::Client &client,
				Avahi::ServiceExplorerListener &listener,
				Avahi::ErrorHandler &error_handler) const
{
	assert(IsEnabled());

	AvahiIfIndex interface_ = AVAHI_IF_UNSPEC;

	if (!interface.empty()) {
		int i = if_nametoindex(interface.c_str());
		if (i == 0)
			throw FmtErrno("Failed to find interface {:?}", interface);

		interface_ = static_cast<AvahiIfIndex>(i);
	}

	return std::make_unique<Avahi::ServiceExplorer>(client, listener,
							interface_,
							protocol,
							service.c_str(),
							domain.empty() ? nullptr : domain.c_str(),
							error_handler);
}

} // namespace Avahi
