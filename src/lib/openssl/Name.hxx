// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#pragma once

#include <openssl/ossl_typ.h>

class AllocatedString;

AllocatedString
ToString(const X509_NAME *name);

/**
 * Returns the first attribute with the given NID, converted to
 * UTF-8.  Returns nullptr if there is no such attribute, if it cannot
 * be converted or if it contains a NUL byte.
 */
[[gnu::pure]]
AllocatedString
NidToString(const X509_NAME &name, int nid) noexcept;

[[gnu::pure]]
AllocatedString
GetCommonName(const X509 &cert) noexcept;

[[gnu::pure]]
AllocatedString
GetIssuerCommonName(const X509 &cert) noexcept;
