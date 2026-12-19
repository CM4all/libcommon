// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#pragma once

#include <string_view>

/**
 * Is this a weak entity-tag (RFC 9110 8.8.3)?
 */
[[gnu::pure]]
constexpr bool
IsWeakETag(std::string_view etag) noexcept
{
	return etag.starts_with("W/");
}

/**
 * The strong comparison function (RFC 9110 8.8.3.2): both must be
 * strong and identical.
 */
[[gnu::pure]]
bool
ETagStrongEquals(std::string_view a, std::string_view b) noexcept;

/**
 * The weak comparison function (RFC 9110 8.8.3.2): the opaque tags
 * must be identical, ignoring the weakness indicator.
 */
[[gnu::pure]]
bool
ETagWeakEquals(std::string_view a, std::string_view b) noexcept;

/**
 * Does the validator (e.g. from a "304" response) select the stored
 * entity-tag?  A strong validator must match strongly, a weak one
 * only weakly (RFC 9111 4.3.4).
 */
[[gnu::pure]]
inline bool
ETagSelects(std::string_view validator, std::string_view stored) noexcept
{
	return IsWeakETag(validator)
		? ETagWeakEquals(validator, stored)
		: ETagStrongEquals(validator, stored);
}

/**
 * Does the comma-separated entity-tag list (e.g. from "If-Match" or
 * "If-None-Match") contain the given entity-tag?  The special value
 * "*" is not handled here.
 *
 * @param weak use the weak comparison function instead of the
 * strong one
 */
[[gnu::pure]]
bool
ETagListContains(std::string_view list, std::string_view etag,
		 bool weak) noexcept;
