// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

/* JSON Web Signature library */

#pragma once

#include <openssl/ossl_typ.h>

#include <nlohmann/json_fwd.hpp>

/**
 * Generate a JWK from the specified OpenSSL public key.  ML-DSA keys
 * (RFC 9964, key type "AKP") are supported with OpenSSL 3.5 or later.
 *
 * Throws on error.
 */
nlohmann::json
ToJWK(const EVP_PKEY &key);
