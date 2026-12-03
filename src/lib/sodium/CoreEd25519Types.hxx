// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#pragma once

#include <array>
#include <cstddef> // for std::byte
#include <span>

// 32 = crypto_core_ed25519_BYTES
using Ed25519Point = std::array<std::byte, 32>;
using Ed25519PointPtr = std::span<std::byte, 32>;
using Ed25519PointView = std::span<const std::byte, 32>;

// 32 = crypto_core_ed25519_SCALARBYTES
using Ed25519Scalar = std::array<std::byte, 32>;
using Ed25519ScalarPtr = std::span<std::byte, 32>;
using Ed25519ScalarView = std::span<const std::byte, 32>;

// 64 = crypto_core_ed25519_NONREDUCEDSCALARBYTES
using Ed25519NonReducedScalar = std::array<std::byte, 64>;
using Ed25519NonReducedScalarPtr = std::span<std::byte, 64>;
using Ed25519NonReducedScalarView = std::span<const std::byte, 64>;
