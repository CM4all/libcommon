// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "ExplorerConfig.hxx"
#include "Check.hxx"
#include "Explorer.hxx"
#include "lib/fmt/SystemError.hxx"
#include "io/config/FileLineParser.hxx"
#include "util/StringAPI.hxx"

#include <cassert>

#include <net/if.h>

using std::string_view_literals::operator""sv;

namespace Avahi {

bool
ServiceExplorerConfig::ParseLine(std::string_view name, FileLineParser &line)
{
	if (name == "zeroconf_service"sv) {
		if (!service.empty())
			throw std::runtime_error{"Duplicate Zeroconf service"};

		service = MakeZeroconfServiceType(line.ExpectValueAndEnd(), "_tcp");
		return true;
	} else if (name == "zeroconf_domain"sv) {
		if (!domain.empty())
			throw std::runtime_error{"Duplicate Zeroconf domain"};

		domain = line.ExpectValueAndEnd();
		return true;
	} else if (name == "zeroconf_interface"sv) {
		if (service.empty())
			throw std::runtime_error{"Zeroconf interface without service"};

		if (!interface.empty())
			throw std::runtime_error{"Duplicate Zeroconf interface"};

		interface = line.ExpectValueAndEnd();
		return true;
	} else if (name == "zeroconf_protocol"sv) {
		if (service.empty())
			throw std::runtime_error{"Zeroconf protocol without service"};

		if (protocol != AVAHI_PROTO_UNSPEC)
			throw std::runtime_error{"Duplicate Zeroconf protocol"};

		const char *value = line.ExpectValueAndEnd();
		if (StringIsEqual(value, "inet"))
			protocol = AVAHI_PROTO_INET;
		else if (StringIsEqual(value, "inet6"))
			protocol = AVAHI_PROTO_INET6;
		else
			throw std::runtime_error{"Unrecognized Zeroconf protocol"};

		return true;
	} else
		return false;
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
