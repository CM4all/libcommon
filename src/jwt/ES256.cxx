// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "ES256.hxx"
#include "lib/sodium/Base64Alloc.hxx"
#include "lib/sodium/SHA256.hxx"
#include "lib/openssl/BN.hxx"
#include "lib/openssl/Error.hxx"
#include "lib/openssl/EvpDigest.hxx"
#include "lib/openssl/UniqueEVP.hxx"
#include "lib/openssl/UniqueEC.hxx"
#include "lib/openssl/AllocateSign.hxx"
#include "util/AllocatedString.hxx"
#include "util/SpanCast.hxx"

#include <openssl/evp.h>
#include <openssl/ec.h>

#include <cassert>
#include <stdexcept>

using std::string_view_literals::operator""sv;

namespace JWT {

void
EncodeECDSASignature(const ECDSA_SIG &esig, std::span<std::byte> dest)
{
	assert(dest.size() % 2 == 0);

	const std::size_t component_size = dest.size() / 2;

	const BIGNUM *r, *s;
	ECDSA_SIG_get0(&esig, &r, &s);

	if (BN_num_bytes(r) > (int)component_size ||
	    BN_num_bytes(s) > (int)component_size)
		throw std::invalid_argument{"ECDSA signature component too large"};

	if (BN_bn2binpad(*r, dest.first(component_size)) != (int)component_size ||
	    BN_bn2binpad(*s, dest.subspan(component_size)) != (int)component_size)
		throw SslError{"BN_bn2binpad() failed"};
}

std::array<std::byte, 64>
EncodeES256Signature(const ECDSA_SIG &esig)
{
	std::array<std::byte, 64> sig;
	EncodeECDSASignature(esig, sig);
	return sig;
}

/**
 * Create a JOSE ECDSA signature.
 *
 * Throws on (OpenSSL/libcrypto) error.
 *
 * @param digest the digest of the signing input
 * @param component_size the size of R and S in bytes
 * @return UrlSafeBase64 of the JOSE signature
 */
static AllocatedString
SignECDSA(EVP_PKEY &key, const EVP_MD &md,
	  std::span<const std::byte> digest, std::size_t component_size)
{
	UniqueEVP_PKEY_CTX ctx(EVP_PKEY_CTX_new(&key, nullptr));
	if (!ctx)
		throw SslError("EVP_PKEY_CTX_new() failed");

	if (EVP_PKEY_sign_init(ctx.get()) <= 0)
		throw SslError("EVP_PKEY_sign_init() failed");

	if (EVP_PKEY_CTX_set_signature_md(ctx.get(), &md) <= 0)
		throw SslError("EVP_PKEY_CTX_set_signature_md() failed");

	const auto ossl_sig = EVP_PKEY_sign(*ctx, digest);

	auto ossl_sig_data = reinterpret_cast<const unsigned char *>(ossl_sig.data());
	const UniqueECDSA_SIG esig{d2i_ECDSA_SIG(nullptr, &ossl_sig_data,
						 ossl_sig.size())};
	if (esig == nullptr)
		throw SslError{"d2i_ECDSA_SIG() failed"};

	/* large enough for P-521 */
	std::array<std::byte, 66 * 2> buffer;
	assert(component_size * 2 <= buffer.size());

	const auto sig = std::span{buffer}.first(component_size * 2);
	EncodeECDSASignature(*esig, sig);
	return UrlSafeBase64(sig);
}

AllocatedString
SignES256(EVP_PKEY &key, std::string_view protected_header_b64,
	  std::string_view payload_b64)
{
	SHA256State sha256;
	sha256.Update(AsBytes(protected_header_b64));
	sha256.Update(AsBytes("."sv));
	sha256.Update(AsBytes(payload_b64));

	return SignECDSA(key, *EVP_sha256(), sha256.Final(), 32);
}

template<std::size_t digest_size>
static AllocatedString
SignECDSA(EVP_PKEY &key, const EVP_MD &md, std::size_t component_size,
	  std::string_view protected_header_b64, std::string_view payload_b64)
{
	EvpDigestContext digest{&md};
	digest.Update(protected_header_b64);
	digest.Update("."sv);
	digest.Update(payload_b64);

	return SignECDSA(key, md, digest.Final<digest_size>(), component_size);
}

AllocatedString
SignES384(EVP_PKEY &key, std::string_view protected_header_b64,
	  std::string_view payload_b64)
{
	return SignECDSA<48>(key, *EVP_sha384(), 48,
			     protected_header_b64, payload_b64);
}

AllocatedString
SignES512(EVP_PKEY &key, std::string_view protected_header_b64,
	  std::string_view payload_b64)
{
	return SignECDSA<64>(key, *EVP_sha512(), 66,
			     protected_header_b64, payload_b64);
}

} // namespace JWT
