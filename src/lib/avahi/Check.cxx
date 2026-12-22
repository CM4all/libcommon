// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "Check.hxx"
#include "util/CharUtil.hxx"
#include "util/StringCompare.hxx"

#include <fmt/format.h>

#include <cassert>
#include <stdexcept>

using std::string_view_literals::operator""sv;

using std::string_view_literals::operator""sv;

void
CheckZeroconfServiceName(std::string_view name)
{
	if (name.size() < 1)
		throw std::runtime_error("Service name must not be empty");

	if (name.size() > 15)
		throw std::runtime_error("Service name must not be longer than 15 characters");

	bool found_letter = false;

	for (const char ch : name) {
		if (IsAlphaASCII(ch))
			found_letter = true;
		else if (!IsDigitASCII(ch) && ch != '-')
			throw std::runtime_error("Service name may contain only ASCII letters, digits and hyphens");
	}

	if (!found_letter)
		throw std::runtime_error("Service must contain at least one letter");
}

void
CheckZeroconfServiceType(std::string_view type)
{
	if (!SkipPrefix(type, '_'))
		throw std::runtime_error("Service type must begin with an underscore");

	if (!SkipPrefix(type, "._tcp"sv) &&
	    !SkipPrefix(type, "._udp"sv))
		throw std::runtime_error("Service type must end with '._tcp' or '._udp'");

	CheckZeroconfServiceName(type);
}

std::string
MakeZeroconfServiceType(std::string_view value, std::string_view default_suffix)
{
	assert(default_suffix == "_tcp"sv ||
	       default_suffix == "_udp"sv);

	if (value.starts_with('_') && value.find('.') != value.npos) {
		/* this is a fully-qualified service type - validate it and
		   return it as-is */
		CheckZeroconfServiceType(value);

		return std::string{value};
	} else {
		/* this is a bare service name - validate it and add
		   prefix/suffix */
		CheckZeroconfServiceName(value);

		return fmt::format("_{}.{}"sv, value, default_suffix);
	}
}
