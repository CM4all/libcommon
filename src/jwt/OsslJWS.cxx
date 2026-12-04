// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "OsslJWS.hxx"
#include "RS256.hxx"
#include "ES256.hxx"
#include "lib/openssl/EvpParam.hxx"
#include "util/AllocatedString.hxx"

#include <openssl/evp.h>
#include <openssl/obj_mac.h>

#if OPENSSL_VERSION_NUMBER >= 0x30500000L
#include "lib/openssl/Error.hxx"
#include "lib/openssl/UniqueEVP.hxx"
#include "lib/sodium/Base64Alloc.hxx"
#include "util/AllocatedArray.hxx"

#include <string>
#endif

#include <stdexcept>

using std::string_view_literals::operator""sv;

namespace JWS {

static std::string_view
GetEcAlg(const EVP_PKEY &key)
{
	switch (GetEcCurveNid(key)) {
	case NID_X9_62_prime256v1:
		return "ES256"sv;

	case NID_secp384r1:
		return "ES384"sv;

	case NID_secp521r1:
		return "ES512"sv;

	default:
		throw std::invalid_argument{"Unsupported EC curve"};
	}
}

static AllocatedString
SignEc(EVP_PKEY &key, std::string_view header_b64,
       std::string_view payload_b64)
{
	switch (GetEcCurveNid(key)) {
	case NID_X9_62_prime256v1:
		return JWT::SignES256(key, header_b64, payload_b64);

	case NID_secp384r1:
		return JWT::SignES384(key, header_b64, payload_b64);

	case NID_secp521r1:
		return JWT::SignES512(key, header_b64, payload_b64);

	default:
		throw std::invalid_argument{"Unsupported EC curve"};
	}
}

#if OPENSSL_VERSION_NUMBER >= 0x30500000L

/**
 * @return the "alg" value or an empty string if this is not an
 * ML-DSA key
 */
[[gnu::pure]]
static std::string_view
GetMlDsaAlg(const EVP_PKEY &key) noexcept
{
	/* EVP_PKEY_get_base_id() returns 0 for ML-DSA keys */
	switch (EVP_PKEY_get_id(&key)) {
	case EVP_PKEY_ML_DSA_44:
		return "ML-DSA-44"sv;

	case EVP_PKEY_ML_DSA_65:
		return "ML-DSA-65"sv;

	case EVP_PKEY_ML_DSA_87:
		return "ML-DSA-87"sv;

	default:
		return {};
	}
}

static AllocatedString
SignMlDsa(EVP_PKEY &key, std::string_view header_b64,
	  std::string_view payload_b64)
{
	/* ML-DSA signs the whole message; OpenSSL doesn't support
	   streaming it */
	std::string tbs;
	tbs.reserve(header_b64.size() + 1 + payload_b64.size());
	tbs.append(header_b64);
	tbs.push_back('.');
	tbs.append(payload_b64);

	const UniqueEVP_MD_CTX ctx{EVP_MD_CTX_new()};
	if (!ctx)
		throw SslError{"EVP_MD_CTX_new() failed"};

	if (EVP_DigestSignInit_ex(ctx.get(), nullptr, nullptr, nullptr, nullptr,
				  &key, nullptr) <= 0)
		throw SslError{"EVP_DigestSignInit_ex() failed"};

	const auto tbs_data = reinterpret_cast<const unsigned char *>(tbs.data());

	std::size_t length;
	if (EVP_DigestSign(ctx.get(), nullptr, &length,
			   tbs_data, tbs.size()) <= 0)
		throw SslError{"EVP_DigestSign() failed"};

	AllocatedArray<std::byte> sig{length};
	if (EVP_DigestSign(ctx.get(), reinterpret_cast<unsigned char *>(sig.data()),
			   &length, tbs_data, tbs.size()) <= 0)
		throw SslError{"EVP_DigestSign() failed"};

	sig.SetSize(length);
	return UrlSafeBase64(sig);
}

#endif // OpenSSL 3.5

std::string_view
GetAlg(const EVP_PKEY &key)
{
	switch (EVP_PKEY_get_base_id(&key)) {
	case EVP_PKEY_RSA:
		return "RS256"sv;

	case EVP_PKEY_EC:
		return GetEcAlg(key);

	default:
		break;
	}

#if OPENSSL_VERSION_NUMBER >= 0x30500000L
	if (const auto alg = GetMlDsaAlg(key); !alg.empty())
		return alg;
#endif

	throw std::invalid_argument{"Unsupported key type"};
}

AllocatedString
Sign(EVP_PKEY &key, std::string_view header_b64,
     std::string_view payload_b64)
{
	switch (EVP_PKEY_get_base_id(&key)) {
	case EVP_PKEY_RSA:
		return JWT::SignRS256(key, header_b64, payload_b64);

	case EVP_PKEY_EC:
		return SignEc(key, header_b64, payload_b64);

	default:
		break;
	}

#if OPENSSL_VERSION_NUMBER >= 0x30500000L
	if (!GetMlDsaAlg(key).empty())
		return SignMlDsa(key, header_b64, payload_b64);
#endif

	throw std::invalid_argument{"Unsupported key type"};
}

} // namespace JWS
