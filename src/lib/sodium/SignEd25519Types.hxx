// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#pragma once

#include <array>
#include <cstddef> // for std::byte
#include <span>

// 32 = crypto_sign_ed25519_SEEDBYTES
using Ed25519Seed = std::array<std::byte, 32>;
using Ed25519SeedPtr = std::span<std::byte, 32>;
using Ed25519SeedView = std::span<const std::byte, 32>;

// 32 = crypto_sign_ed25519_PUBLICKEYBYTES
using Ed25519PublicKey = std::array<std::byte, 32>;
using Ed25519PublicKeyPtr = std::span<std::byte, 32>;
using Ed25519PublicKeyView = std::span<const std::byte, 32>;

// 64 = crypto_sign_ed25519_SECRETKEYBYTES
using Ed25519SecretKey = std::array<std::byte, 64>;
using Ed25519SecretKeyPtr = std::span<std::byte, 64>;
using Ed25519SecretKeyView = std::span<const std::byte, 64>;

// 64 = crypto_sign_ed25519_BYTES
using Ed25519Signature = std::array<std::byte, 64>;
using Ed25519SignaturePtr = std::span<std::byte, 64>;
using Ed25519SignatureView = std::span<const std::byte, 64>;
