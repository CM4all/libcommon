// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#pragma once

#include "CoreEd25519Types.hxx"

#include <sodium/crypto_core_ed25519.h>

static_assert(sizeof(Ed25519Point) == crypto_core_ed25519_BYTES);
static_assert(sizeof(Ed25519Scalar) == crypto_core_ed25519_SCALARBYTES);
static_assert(sizeof(Ed25519NonReducedScalar) == crypto_core_ed25519_NONREDUCEDSCALARBYTES);

static inline void
crypto_core_ed25519_scalar_add(Ed25519ScalarPtr z,
			       Ed25519ScalarView x,
			       Ed25519ScalarView y) noexcept
{
	crypto_core_ed25519_scalar_add(reinterpret_cast<unsigned char *>(z.data()),
				       reinterpret_cast<const unsigned char *>(x.data()),
				       reinterpret_cast<const unsigned char *>(y.data()));
}

static inline void
crypto_core_ed25519_scalar_mul(Ed25519ScalarPtr z,
			       Ed25519ScalarView x,
			       Ed25519ScalarView y) noexcept
{
	crypto_core_ed25519_scalar_mul(reinterpret_cast<unsigned char *>(z.data()),
				       reinterpret_cast<const unsigned char *>(x.data()),
				       reinterpret_cast<const unsigned char *>(y.data()));
}

static inline void
crypto_core_ed25519_scalar_reduce(Ed25519ScalarPtr r,
				  Ed25519NonReducedScalarView s) noexcept
{
	crypto_core_ed25519_scalar_reduce(reinterpret_cast<unsigned char *>(r.data()),
					  reinterpret_cast<const unsigned char *>(s.data()));
}
