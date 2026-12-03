// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#pragma once

#include "SignEd25519Types.hxx"

#include <sodium/crypto_sign_ed25519.h>

static_assert(sizeof(Ed25519Seed) == crypto_sign_ed25519_SEEDBYTES);
static_assert(sizeof(Ed25519PublicKey) == crypto_sign_ed25519_PUBLICKEYBYTES);
static_assert(sizeof(Ed25519SecretKey) == crypto_sign_ed25519_SECRETKEYBYTES);
static_assert(sizeof(Ed25519Signature) == crypto_sign_ed25519_BYTES);

static inline void
crypto_sign_ed25519_keypair(Ed25519PublicKeyPtr pk,
			    Ed25519SecretKeyPtr sk) noexcept
{
	crypto_sign_ed25519_keypair(reinterpret_cast<unsigned char *>(pk.data()),
				    reinterpret_cast<unsigned char *>(sk.data()));
}

static inline void
crypto_sign_ed25519_seed_keypair(Ed25519PublicKeyPtr pk,
				 Ed25519SecretKeyPtr sk,
				 Ed25519SeedView seed) noexcept
{
	crypto_sign_ed25519_seed_keypair(reinterpret_cast<unsigned char *>(pk.data()),
					 reinterpret_cast<unsigned char *>(sk.data()),
					 reinterpret_cast<const unsigned char *>(seed.data()));
}

static inline void
crypto_sign_ed25519_detached(Ed25519SignaturePtr sig,
			     std::span<const std::byte> m,
			     Ed25519SecretKeyView sk) noexcept
{
	crypto_sign_ed25519_detached(reinterpret_cast<unsigned char *>(sig.data()), nullptr,
				     reinterpret_cast<const unsigned char *>(m.data()),
				     m.size(),
				     reinterpret_cast<const unsigned char *>(sk.data()));
}

[[nodiscard]] [[gnu::pure]]
static inline int
crypto_sign_ed25519_verify_detached(Ed25519SignatureView sig,
				    std::span<const std::byte> m,
				    Ed25519PublicKeyView pk) noexcept
{
	return crypto_sign_ed25519_verify_detached(reinterpret_cast<const unsigned char *>(sig.data()),
						   reinterpret_cast<const unsigned char *>(m.data()),
						   m.size(),
						   reinterpret_cast<const unsigned char *>(pk.data()));
}
