// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#pragma once

#include <openssl/ossl_typ.h>

#include <string_view>

class AllocatedString;

namespace JWS {

/**
 * Returns the "alg" (Algorithm) Header Parameter Values for JWS for
 * the specified key.  For RSA and EC keys, the digest algorithm is
 * assumed to be SHA2-256, and EC keys must be on the P-256 curve.
 * ML-DSA keys (RFC 9964) are supported with OpenSSL 3.5 or later.
 *
 * Throws on error.
 *
 * @see RFC 7518 section 3.1
 */
std::string_view
GetAlg(const EVP_PKEY &key);

/**
 * Create a JWS signature with the specified EVP_PKEY.
 *
 * Throws on error.
 *
 * @param header_b64 the UrlSafeBase64 of the JWT header
 * @param payload_b64 the UrlSafeBase64 of the payload
 * @return UrlSafeBase64 of the signature
 */
AllocatedString
Sign(EVP_PKEY &key, std::string_view header_b64,
     std::string_view payload_b64);

} // namespace JWS
