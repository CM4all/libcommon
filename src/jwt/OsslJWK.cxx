// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "OsslJWK.hxx"
#include "OsslJWS.hxx"
#include "lib/sodium/Base64Alloc.hxx"
#include "lib/openssl/BNAlloc.hxx"
#include "lib/openssl/Error.hxx"
#include "lib/openssl/EvpParam.hxx"
#include "util/AllocatedArray.hxx"
#include "util/AllocatedString.hxx"

#include <openssl/evp.h>
#include <openssl/core_names.h>

#include <openssl/obj_mac.h>

#include <nlohmann/json.hpp>

#include <cassert>
#include <stdexcept>
#include <vector>

using std::string_view_literals::operator""sv;

static nlohmann::json
RSAToJWK(const EVP_PKEY &key)
{
	assert(EVP_PKEY_get_base_id(&key) == EVP_PKEY_RSA);

	const auto n = GetBNParam<false>(key, OSSL_PKEY_PARAM_RSA_N);
	const auto e = GetBNParam<false>(key, OSSL_PKEY_PARAM_RSA_E);

	return {
		{ "e"sv, UrlSafeBase64(BN_bn2bin(*e)).c_str() },
		{ "kty"sv, "RSA"sv },
		{ "n"sv, UrlSafeBase64(BN_bn2bin(*n)).c_str() },
	};
}

struct EcJWKParams {
	int nid;
	const char *curve_name;
	unsigned bits;
};

static constexpr EcJWKParams ec_jwk_params[] = {
	{ NID_X9_62_prime256v1, "P-256", 256 },
	{ NID_secp384r1, "P-384", 384 },
	{ NID_secp521r1, "P-521", 521 },
};

static const EcJWKParams &
GetEcJWKParams(const EVP_PKEY &key)
{
	const int nid = GetEcCurveNid(key);

	for (const auto &i : ec_jwk_params)
		if (i.nid == nid)
			return i;

	throw std::invalid_argument{"Unsupported EC group"};
}

static nlohmann::json
ECToJWK(const EVP_PKEY &key)
{
	assert(EVP_PKEY_get_base_id(&key) == EVP_PKEY_EC);

	const auto params = GetEcJWKParams(key);
	const std::size_t coordinate_size = (params.bits + 7) / 8;

	const auto x = GetBNParam<false>(key, OSSL_PKEY_PARAM_EC_PUB_X);
	const auto y = GetBNParam<false>(key, OSSL_PKEY_PARAM_EC_PUB_Y);

	return {
		{ "kty"sv, "EC"sv },
		{ "crv"sv, params.curve_name },
		{ "x"sv, UrlSafeBase64(BN_bn2binpad(*x, coordinate_size)).c_str() },
		{ "y"sv, UrlSafeBase64(BN_bn2binpad(*y, coordinate_size)).c_str() },
	};
}

#if OPENSSL_VERSION_NUMBER >= 0x30500000L

static nlohmann::json
MlDsaToJWK(const EVP_PKEY &key)
{
	std::size_t length;
	if (!EVP_PKEY_get_raw_public_key(&key, nullptr, &length))
		throw SslError{"EVP_PKEY_get_raw_public_key() failed"};

	AllocatedArray<std::byte> pub{length};
	if (!EVP_PKEY_get_raw_public_key(&key, reinterpret_cast<unsigned char *>(pub.data()),
					 &length))
		throw SslError{"EVP_PKEY_get_raw_public_key() failed"};

	assert(length == pub.size());

	return {
		{ "alg"sv, JWS::GetAlg(key) },
		{ "kty"sv, "AKP"sv },
		{ "pub"sv, UrlSafeBase64(pub).c_str() },
	};
}

#endif // OpenSSL 3.5

nlohmann::json
ToJWK(const EVP_PKEY &key)
{
	switch (EVP_PKEY_get_base_id(&key)) {
	case EVP_PKEY_RSA:
		return RSAToJWK(key);

	case EVP_PKEY_EC:
		return ECToJWK(key);

	default:
		break;
	}

#if OPENSSL_VERSION_NUMBER >= 0x30500000L
	/* EVP_PKEY_get_base_id() returns 0 for ML-DSA keys */
	switch (EVP_PKEY_get_id(&key)) {
	case EVP_PKEY_ML_DSA_44:
	case EVP_PKEY_ML_DSA_65:
	case EVP_PKEY_ML_DSA_87:
		return MlDsaToJWK(key);
	}
#endif

	throw std::invalid_argument{"Unsupported key type"};
}
