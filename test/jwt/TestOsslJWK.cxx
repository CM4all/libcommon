// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "jwt/OsslJWK.hxx"
#include "lib/sodium/Base64Alloc.hxx"
#include "lib/openssl/BNAlloc.hxx"
#include "lib/openssl/Error.hxx"
#include "lib/openssl/EvpParam.hxx"
#include "lib/openssl/Key.hxx"
#include "lib/openssl/PemKey.hxx"
#include "util/AllocatedArray.hxx"
#include "util/SpanCast.hxx"

#include <gtest/gtest.h>

#include <openssl/core_names.h>
#include <openssl/obj_mac.h>
#include <openssl/pem.h>

#include <nlohmann/json.hpp>

#include <array>
#include <stdexcept>

using std::string_view_literals::operator""sv;

static AllocatedArray<std::byte>
GetUnpaddedCoordinate(const EVP_PKEY &key, const char *name)
{
	const auto coordinate = GetBNParam<false>(key, name);
	return BN_bn2bin(*coordinate);
}

static AllocatedArray<std::byte>
GetPaddedCoordinate(const EVP_PKEY &key, const char *name, std::size_t size)
{
	const auto coordinate = GetBNParam<false>(key, name);
	return BN_bn2binpad(*coordinate, size);
}

static AllocatedArray<std::byte>
DecodeJWKCoordinate(const nlohmann::json &jwk, std::string_view name)
{
	return DecodeUrlSafeBase64(jwk.at(name).get<std::string_view>());
}

static void
ExpectRsaJWK(const EVP_PKEY &key)
{
	const auto jwk = ToJWK(key);

	EXPECT_EQ(jwk.at("kty"sv).get<std::string_view>(), "RSA"sv);

	const auto expected_n = GetUnpaddedCoordinate(key, OSSL_PKEY_PARAM_RSA_N);
	const auto expected_e = GetUnpaddedCoordinate(key, OSSL_PKEY_PARAM_RSA_E);
	const auto actual_n = DecodeJWKCoordinate(jwk, "n"sv);
	const auto actual_e = DecodeJWKCoordinate(jwk, "e"sv);

	EXPECT_EQ(ToStringView(actual_n), ToStringView(expected_n));
	EXPECT_EQ(ToStringView(actual_e), ToStringView(expected_e));
}

static void
ExpectEcJWK(const EVP_PKEY &key, std::string_view curve_name,
	    std::size_t coordinate_size)
{
	const auto jwk = ToJWK(key);

	EXPECT_EQ(jwk.at("kty"sv).get<std::string_view>(), "EC"sv);
	EXPECT_EQ(jwk.at("crv"sv).get<std::string_view>(), curve_name);

	const auto expected_x = GetPaddedCoordinate(key, OSSL_PKEY_PARAM_EC_PUB_X,
						    coordinate_size);
	const auto expected_y = GetPaddedCoordinate(key, OSSL_PKEY_PARAM_EC_PUB_Y,
						    coordinate_size);
	const auto actual_x = DecodeJWKCoordinate(jwk, "x"sv);
	const auto actual_y = DecodeJWKCoordinate(jwk, "y"sv);

	EXPECT_EQ(ToStringView(actual_x), ToStringView(expected_x));
	EXPECT_EQ(ToStringView(actual_y), ToStringView(expected_y));
}

TEST(JWTOsslJWK, P256)
{
	const auto key = GenerateEcKey(NID_X9_62_prime256v1);
	ExpectEcJWK(*key, "P-256"sv, 32);
}

TEST(JWTOsslJWK, RSA)
{
	const auto key = GenerateRsaKey(2048);
	ExpectRsaJWK(*key);
}

TEST(JWTOsslJWK, P384)
{
	const auto key = GenerateEcKey(NID_secp384r1);
	ExpectEcJWK(*key, "P-384"sv, 48);
}

TEST(JWTOsslJWK, P521)
{
	const auto key = GenerateEcKey(NID_secp521r1);
	ExpectEcJWK(*key, "P-521"sv, 66);
}

TEST(JWTOsslJWK, PadsLeadingZeroCoordinate)
{
	static constexpr std::string_view pem =
		"-----BEGIN PRIVATE KEY-----\n"
		"MIGHAgEAMBMGByqGSM49AgEGCCqGSM49AwEHBG0wawIBAQQgcrb4rMCRJjXK3lCz\n"
		"2IQ9HCiXHTpNCzDZ0efw8oNaLymhRANCAAQA5O4DTvA3z+/P2tAJSDnTbaQgcIuJ\n"
		"QK8g9HvXrGEH/o8vwDTU/V9aPYRHWf59Lr8odk0/P365VQWG+zqJngZS\n"
		"-----END PRIVATE KEY-----\n"sv;

	const auto key = DecodePemPrivateKey(pem);
	const auto expected_x = GetPaddedCoordinate(*key, OSSL_PKEY_PARAM_EC_PUB_X, 32);
	const auto expected_y = GetPaddedCoordinate(*key, OSSL_PKEY_PARAM_EC_PUB_Y, 32);
	ASSERT_TRUE(expected_x.front() == std::byte{0} || expected_y.front() == std::byte{0});

	ExpectEcJWK(*key, "P-256"sv, 32);
}

TEST(JWTOsslJWK, Secp256k1)
{
	const auto key = GenerateEcKey(NID_secp256k1);
	EXPECT_THROW(ToJWK(*key), std::invalid_argument);
}

TEST(JWTOsslJWK, BrainpoolP256r1)
{
	const auto key = GenerateEcKey(NID_brainpoolP256r1);
	EXPECT_THROW(ToJWK(*key), std::invalid_argument);
}

TEST(JWTOsslJWK, Ed25519)
{
	const UniqueEVP_PKEY key{EVP_PKEY_Q_keygen(nullptr, nullptr, "ED25519")};
	ASSERT_TRUE(key);
	EXPECT_THROW(ToJWK(*key), std::invalid_argument);
}

#if OPENSSL_VERSION_NUMBER >= 0x30500000L

static void
ExpectMlDsaJWK(int type, std::string_view alg, std::size_t pub_size)
{
	const auto key = GenerateMlDsaKey(type);
	const auto jwk = ToJWK(*key);

	EXPECT_EQ(jwk.size(), 3u);
	EXPECT_EQ(jwk.at("kty"sv).get<std::string_view>(), "AKP"sv);
	EXPECT_EQ(jwk.at("alg"sv).get<std::string_view>(), alg);

	std::array<std::byte, 4096> expected_pub;
	std::size_t expected_pub_size = expected_pub.size();
	ASSERT_TRUE(EVP_PKEY_get_raw_public_key(key.get(),
						reinterpret_cast<unsigned char *>(expected_pub.data()),
						&expected_pub_size));
	ASSERT_EQ(expected_pub_size, pub_size);

	const auto actual_pub = DecodeJWKCoordinate(jwk, "pub"sv);
	EXPECT_EQ(ToStringView(actual_pub),
		  ToStringView(std::span{expected_pub}.first(pub_size)));
}

TEST(JWTOsslJWK, MlDsa44)
{
	ExpectMlDsaJWK(EVP_PKEY_ML_DSA_44, "ML-DSA-44"sv, 1312);
}

TEST(JWTOsslJWK, MlDsa65)
{
	ExpectMlDsaJWK(EVP_PKEY_ML_DSA_65, "ML-DSA-65"sv, 1952);
}

TEST(JWTOsslJWK, MlDsa87)
{
	ExpectMlDsaJWK(EVP_PKEY_ML_DSA_87, "ML-DSA-87"sv, 2592);
}

#endif // OpenSSL 3.5
