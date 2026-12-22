// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "ServiceConfig.hxx"
#include "Service.hxx"
#include "Arch.hxx"
#include "Check.hxx"
#include "io/config/FileLineParser.hxx"
#include "util/StringAPI.hxx"

#include <cassert>

#include <stdlib.h> // for strtod()

namespace Avahi {

bool
ServiceConfig::ParseLine(const char *word, FileLineParser &line)
{
	if (StringIsEqual(word, "zeroconf_service")) {
		if (!service.empty())
			throw std::runtime_error{"Duplicate Zeroconf service"};

		service = MakeZeroconfServiceType(line.ExpectValueAndEnd(), "_tcp");
		return true;
	} else if (StringIsEqual(word, "zeroconf_domain")) {
		if (!domain.empty())
			throw std::runtime_error{"Duplicate Zeroconf domain"};

		domain = line.ExpectValueAndEnd();
		return true;
	} else if (StringIsEqual(word, "zeroconf_interface")) {
		if (service.empty())
			throw std::runtime_error{"Zeroconf interface without service"};

		if (!interface.empty())
			throw std::runtime_error{"Duplicate Zeroconf interface"};

		interface = line.ExpectValueAndEnd();
		return true;
	} else if (StringIsEqual(word, "zeroconf_weight")) {
		if (service.empty())
			throw std::runtime_error{"zeroconf_weight without zeroconf_service"};

		if (weight >= 0)
			throw std::runtime_error{"Duplicate zeroconf_weight"};

		const char *s = line.ExpectValueAndEnd();

		char *endptr;
		weight = strtod(s, &endptr);
		if (endptr == s || *endptr != '\0')
			throw std::runtime_error{"Failed to parse number"};

		if (!(weight > 0 && weight <= 1e6f))
			throw std::runtime_error{"Bad zeroconf_weight value"};

		return true;
	} else if (StringIsEqual(word, "zeroconf_protocol")) {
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
ServiceConfig::Check() const
{
	if (IsEnabled()) {
	} else {
		if (!domain.empty())
			throw std::runtime_error{"Zeroconf service missing"};
	}
}

} // namespace Avahi
