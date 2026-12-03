// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "EvpParam.hxx"

#include <openssl/core_names.h>
#include <openssl/objects.h>

std::unique_ptr<char[]>
GetStringParam(const EVP_PKEY &key, const char *name)
{
	std::size_t length;
	if (!EVP_PKEY_get_utf8_string_param(&key, name, nullptr, 0, &length))
		throw SslError{};

	auto result = std::make_unique_for_overwrite<char[]>(length + 1);

	if (!EVP_PKEY_get_utf8_string_param(&key, name, result.get(), length + 1, &length))
		throw SslError{};

	return result;
}

int
GetEcCurveNid(const EVP_PKEY &key)
{
	const auto name = GetStringParam(key, OSSL_PKEY_PARAM_GROUP_NAME);
	const int nid = OBJ_sn2nid(name.get());
	if (nid == NID_undef)
		throw SslError{"Unknown EC curve"};

	return nid;
}
