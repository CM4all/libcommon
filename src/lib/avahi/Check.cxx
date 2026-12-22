// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "Check.hxx"
#include "util/CharUtil.hxx"

#include <fmt/format.h>

#include <stdexcept>

#include <assert.h>
#include <string.h>
#include <stdio.h>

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
CheckZeroconfServiceType(const char *type)
{
	size_t length = strlen(type);

	if (*type != '_')
		throw std::runtime_error("Service type must begin with an underscore");

	if (length < 5 || (memcmp(type + length - 5, "._udp", 5) != 0 &&
			   memcmp(type + length - 5, "._tcp", 5)))
		throw std::runtime_error("Service type must end with '._tcp' or '._udp'");

	CheckZeroconfServiceName({type + 1, type + length - 5});
}

std::string
MakeZeroconfServiceType(const char *value, const char *default_suffix)
{
	assert(value != nullptr);
	assert(default_suffix != nullptr);
	assert(strcmp(default_suffix, "_tcp") == 0 ||
	       strcmp(default_suffix, "_udp") == 0);

	if (*value == '_' && strchr(value, '.') != nullptr) {
		/* this is a fully-qualified service type - validate it and
		   return it as-is */
		CheckZeroconfServiceType(value);
		return value;
	} else {
		/* this is a bare service name - validate it and add
		   prefix/suffix */
		CheckZeroconfServiceName(value);

		return fmt::format("_{}.{}"sv, value, default_suffix);
	}
}
