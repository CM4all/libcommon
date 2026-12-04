// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "jwt/OsslJWS.hxx"
#include "lib/sodium/Base64Alloc.hxx"
#include "lib/openssl/BN.hxx"
#include "lib/openssl/EC.hxx"
#include "lib/openssl/Key.hxx"
#include "lib/openssl/UniqueEVP.hxx"
#include "util/AllocatedArray.hxx"
#include "util/AllocatedString.hxx"

#include <gtest/gtest.h>

#include <openssl/evp.h>
#include <openssl/obj_mac.h>

#include <stdexcept>
#include <string>
#include <vector>

using std::string_view_literals::operator""sv;

static constexpr std::string_view header_b64 = "eyJhbGciOiJ0ZXN0In0"sv;
static constexpr std::string_view payload_b64 = "eyJmb28iOiJiYXIifQ"sv;

static bool
Verify(EVP_PKEY &key, const EVP_MD *md, std::span<const std::byte> sig)
{
	std::string tbs{header_b64};
	tbs.push_back('.');
	tbs.append(payload_b64);

	const UniqueEVP_MD_CTX ctx{EVP_MD_CTX_new()};
	if (!ctx ||
	    EVP_DigestVerifyInit(ctx.get(), nullptr, md, nullptr, &key) <= 0)
		throw std::runtime_error{"EVP_DigestVerifyInit() failed"};

	return EVP_DigestVerify(ctx.get(),
				reinterpret_cast<const unsigned char *>(sig.data()),
				sig.size(),
				reinterpret_cast<const unsigned char *>(tbs.data()),
				tbs.size()) == 1;
}

/**
 * Convert a JOSE ECDSA signature to DER.
 */
static std::vector<unsigned char>
EcdsaToDer(std::span<const std::byte> sig)
{
	const std::size_t half = sig.size() / 2;
	const auto esig = NewUniqueECDSA_SIG(BN_bin2bn<false>(sig.first(half)),
					     BN_bin2bn<false>(sig.subspan(half)));

	std::vector<unsigned char> der(i2d_ECDSA_SIG(esig.get(), nullptr));
	unsigned char *p = der.data();
	i2d_ECDSA_SIG(esig.get(), &p);
	return der;
}

TEST(JWTOsslJWS, RS256)
{
	const auto key = GenerateRsaKey(2048);
	EXPECT_EQ(JWS::GetAlg(*key), "RS256"sv);

	const auto sig_b64 = JWS::Sign(*key, header_b64, payload_b64);
	const auto sig = DecodeUrlSafeBase64(sig_b64);
	ASSERT_EQ(sig.size(), 256u);
	EXPECT_TRUE(Verify(*key, EVP_sha256(), sig));
}

static void
TestEcdsa(int curve_nid, std::string_view alg, const EVP_MD *md,
	  std::size_t sig_size)
{
	const auto key = GenerateEcKey(curve_nid);
	EXPECT_EQ(JWS::GetAlg(*key), alg);

	/* repeat to cover R/S with leading zero bytes */
	for (unsigned i = 0; i < 16; ++i) {
		const auto sig_b64 = JWS::Sign(*key, header_b64, payload_b64);
		const auto sig = DecodeUrlSafeBase64(sig_b64);
		ASSERT_EQ(sig.size(), sig_size);

		const auto der = EcdsaToDer(sig);
		EXPECT_TRUE(Verify(*key, md, std::as_bytes(std::span{der})));
	}
}

TEST(JWTOsslJWS, ES256)
{
	TestEcdsa(NID_X9_62_prime256v1, "ES256"sv, EVP_sha256(), 64);
}

TEST(JWTOsslJWS, ES384)
{
	TestEcdsa(NID_secp384r1, "ES384"sv, EVP_sha384(), 96);
}

TEST(JWTOsslJWS, ES512)
{
	TestEcdsa(NID_secp521r1, "ES512"sv, EVP_sha512(), 132);
}

TEST(JWTOsslJWS, UnsupportedCurve)
{
	for (int nid : {NID_secp256k1, NID_brainpoolP256r1}) {
		const auto key = GenerateEcKey(nid);
		EXPECT_THROW(JWS::GetAlg(*key), std::invalid_argument);
		EXPECT_THROW(JWS::Sign(*key, header_b64, payload_b64),
			     std::invalid_argument);
	}
}

TEST(JWTOsslJWS, UnsupportedKeyType)
{
	const UniqueEVP_PKEY key{EVP_PKEY_Q_keygen(nullptr, nullptr, "ED25519")};
	ASSERT_TRUE(key);
	EXPECT_THROW(JWS::GetAlg(*key), std::invalid_argument);
	EXPECT_THROW(JWS::Sign(*key, header_b64, payload_b64),
		     std::invalid_argument);
}

#if OPENSSL_VERSION_NUMBER >= 0x30500000L

static void
TestMlDsa(int type, std::string_view alg, std::size_t sig_size)
{
	const auto key = GenerateMlDsaKey(type);
	EXPECT_EQ(JWS::GetAlg(*key), alg);

	const auto sig_b64 = JWS::Sign(*key, header_b64, payload_b64);
	const auto sig = DecodeUrlSafeBase64(sig_b64);
	ASSERT_EQ(sig.size(), sig_size);
	EXPECT_TRUE(Verify(*key, nullptr, sig));
}

TEST(JWTOsslJWS, MlDsa44)
{
	TestMlDsa(EVP_PKEY_ML_DSA_44, "ML-DSA-44"sv, 2420);
}

TEST(JWTOsslJWS, MlDsa65)
{
	TestMlDsa(EVP_PKEY_ML_DSA_65, "ML-DSA-65"sv, 3309);
}

TEST(JWTOsslJWS, MlDsa87)
{
	TestMlDsa(EVP_PKEY_ML_DSA_87, "ML-DSA-87"sv, 4627);
}

#endif // OpenSSL 3.5
