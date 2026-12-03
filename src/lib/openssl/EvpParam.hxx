// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#pragma once

#include "UniqueBN.hxx"
#include "Error.hxx"

#include <openssl/evp.h>

std::unique_ptr<char[]>
GetStringParam(const EVP_PKEY &key, const char *name);

/**
 * Returns the NID of the curve of the specified EC key.
 *
 * Throws on error.
 */
int
GetEcCurveNid(const EVP_PKEY &key);

template<bool clear>
inline UniqueBIGNUM<clear>
GetBNParam(const EVP_PKEY &key, const char *name)
{
	BIGNUM *result = nullptr;
	if (!EVP_PKEY_get_bn_param(&key, name, &result))
		throw SslError{};

	return UniqueBIGNUM<clear>{result};
}
