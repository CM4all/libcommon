// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "ServiceConfig.hxx"
#include "Service.hxx"
#include "Arch.hxx"
#include "Check.hxx"
#include "util/StringAPI.hxx"

#include <cassert>

#include <stdlib.h> // for strtod()

using std::string_view_literals::operator""sv;

namespace Avahi {

void
ServiceConfig::SetOption(std::string_view name, std::string_view value)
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
	} else if (name == "weight"sv) {
		if (service.empty())
			throw std::runtime_error{"zeroconf_weight without zeroconf_service"};

		if (weight >= 0)
			throw std::runtime_error{"Duplicate zeroconf_weight"};

		const std::string copy{value};
		const char *s = copy.c_str();

		char *endptr;
		weight = strtod(s, &endptr);
		if (endptr == s || *endptr != '\0')
			throw std::runtime_error{"Failed to parse number"};

		if (!(weight > 0 && weight <= 1e6f))
			throw std::runtime_error{"Bad zeroconf_weight value"};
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
ServiceConfig::Check() const
{
	if (IsEnabled()) {
	} else {
		if (!domain.empty())
			throw std::runtime_error{"Zeroconf service missing"};
	}
}

} // namespace Avahi
