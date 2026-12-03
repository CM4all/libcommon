// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "Key.hxx"
#include "Error.hxx"

#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/rsa.h>
#include <openssl/err.h>

UniqueEVP_PKEY
GenerateRsaKey(unsigned bits)
{
	ERR_clear_error();

	const UniqueEVP_PKEY_CTX ctx(EVP_PKEY_CTX_new_id(EVP_PKEY_RSA, nullptr));
	if (!ctx)
		throw SslError("EVP_PKEY_CTX_new_id() failed");

	if (EVP_PKEY_keygen_init(ctx.get()) <= 0)
		throw SslError("EVP_PKEY_keygen_init() failed");

	if (EVP_PKEY_CTX_set_rsa_keygen_bits(ctx.get(), bits) <= 0)
		throw SslError("EVP_PKEY_CTX_set_rsa_keygen_bits() failed");

	EVP_PKEY *pkey = nullptr;
	if (EVP_PKEY_keygen(ctx.get(), &pkey) <= 0)
		throw SslError("EVP_PKEY_keygen() failed");

	return UniqueEVP_PKEY(pkey);
}

UniqueEVP_PKEY
GenerateEcKey(int curve_nid)
{
	ERR_clear_error();

	const UniqueEVP_PKEY_CTX ctx(EVP_PKEY_CTX_new_id(EVP_PKEY_EC, nullptr));
	if (!ctx)
		throw SslError("EVP_PKEY_CTX_new_id() failed");

	if (EVP_PKEY_keygen_init(ctx.get()) <= 0)
		throw SslError("EVP_PKEY_keygen_init() failed");

	if (EVP_PKEY_CTX_set_ec_paramgen_curve_nid(ctx.get(), curve_nid) <= 0)
		throw SslError("EVP_PKEY_CTX_set_ec_paramgen_curve_nid() failed");

	EVP_PKEY *pkey = nullptr;
	if (EVP_PKEY_keygen(ctx.get(), &pkey) <= 0)
		throw SslError("EVP_PKEY_keygen() failed");

	return UniqueEVP_PKEY{pkey};
}

UniqueEVP_PKEY
GenerateEcKey()
{
	return GenerateEcKey(NID_X9_62_prime256v1);
}

#if OPENSSL_VERSION_NUMBER >= 0x30500000L

UniqueEVP_PKEY
GenerateMlDsaKey(int type)
{
	ERR_clear_error();

	const UniqueEVP_PKEY_CTX ctx(EVP_PKEY_CTX_new_id(type, nullptr));
	if (!ctx)
		throw SslError("EVP_PKEY_CTX_new_id() failed");

	if (EVP_PKEY_keygen_init(ctx.get()) <= 0)
		throw SslError("EVP_PKEY_keygen_init() failed");

	EVP_PKEY *pkey = nullptr;
	if (EVP_PKEY_keygen(ctx.get(), &pkey) <= 0)
		throw SslError("EVP_PKEY_keygen() failed");

	return UniqueEVP_PKEY{pkey};
}

UniqueEVP_PKEY
GenerateMlDsaKey()
{
	return GenerateMlDsaKey(EVP_PKEY_ML_DSA_65);
}

#endif // OpenSSL 3.5

UniqueEVP_PKEY
DecodeDerKey(std::span<const std::byte> der)
{
	ERR_clear_error();

	auto data = (const unsigned char *)der.data();
	UniqueEVP_PKEY key(d2i_AutoPrivateKey(nullptr, &data, der.size()));
	if (!key)
		throw SslError("d2i_AutoPrivateKey() failed");

	return key;
}
