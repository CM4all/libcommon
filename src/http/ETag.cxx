// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "ETag.hxx"
#include "util/StringStrip.hxx"

static constexpr std::string_view
StripWeak(std::string_view etag) noexcept
{
	if (IsWeakETag(etag))
		etag.remove_prefix(2);
	return etag;
}

bool
ETagStrongEquals(std::string_view a, std::string_view b) noexcept
{
	return !IsWeakETag(a) && !IsWeakETag(b) && a == b;
}

bool
ETagWeakEquals(std::string_view a, std::string_view b) noexcept
{
	return StripWeak(a) == StripWeak(b);
}

/**
 * Split the first entity-tag from the list.  Returns an empty string
 * if there is none or if it is malformed.
 */
static std::string_view
NextETag(std::string_view &list) noexcept
{
	list = StripLeft(list);

	const std::size_t start = IsWeakETag(list) ? 2 : 0;
	if (list.size() <= start || list[start] != '"')
		return {};

	/* commas are allowed inside the quotes, but quotes are
	   not */
	const auto end = list.find('"', start + 1);
	if (end == list.npos)
		return {};

	const auto etag = list.substr(0, end + 1);

	list = StripLeft(list.substr(end + 1));
	if (list.starts_with(','))
		list.remove_prefix(1);
	else if (!list.empty())
		/* malformed */
		list = {};

	return etag;
}

bool
ETagListContains(std::string_view list, std::string_view etag,
		 bool weak) noexcept
{
	while (true) {
		const auto i = NextETag(list);
		if (i.empty())
			return false;

		if (weak ? ETagWeakEquals(i, etag) : ETagStrongEquals(i, etag))
			return true;
	}
}
