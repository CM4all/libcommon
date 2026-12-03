// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

/*
 * OpenSSL key utilities.
 */

#pragma once

#include "UniqueEVP.hxx"

#include <openssl/opensslv.h>
#include <openssl/ossl_typ.h>

#include <span>

UniqueEVP_PKEY
GenerateRsaKey(unsigned bits=4096);

/**
 * Generate a new elliptic curve key.
 *
 * Throws #SslError on error.
 */
UniqueEVP_PKEY
GenerateEcKey(int curve_nid);

/**
 * This overload uses the default curve `NID_X9_62_prime256v1`.
 */
UniqueEVP_PKEY
GenerateEcKey();

#if OPENSSL_VERSION_NUMBER >= 0x30500000L

/**
 * Generate a new ML-DSA (FIPS 204) key.
 *
 * Throws #SslError on error.
 *
 * @param type EVP_PKEY_ML_DSA_44, EVP_PKEY_ML_DSA_65 or
 * EVP_PKEY_ML_DSA_87
 */
UniqueEVP_PKEY
GenerateMlDsaKey(int type);

/**
 * This overload uses `EVP_PKEY_ML_DSA_65`.
 */
UniqueEVP_PKEY
GenerateMlDsaKey();

#endif // OpenSSL 3.5

/**
 * Decode a private key encoded with DER.  It is a wrapper for
 * d2i_AutoPrivateKey().
 *
 * Throws SslError on error.
 */
UniqueEVP_PKEY
DecodeDerKey(std::span<const std::byte> der);
