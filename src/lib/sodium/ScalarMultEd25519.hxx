// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#pragma once

#include "CoreEd25519Types.hxx"

#include <sodium/crypto_scalarmult_ed25519.h>

static_assert(sizeof(Ed25519Point) == crypto_scalarmult_ed25519_BYTES);
static_assert(sizeof(Ed25519Scalar) == crypto_scalarmult_ed25519_SCALARBYTES);

static inline int
crypto_scalarmult_ed25519_base_noclamp(Ed25519PointPtr q,
				       Ed25519ScalarView n) noexcept
{
	return crypto_scalarmult_ed25519_base_noclamp(reinterpret_cast<unsigned char *>(q.data()),
						      reinterpret_cast<const unsigned char *>(n.data()));
}
