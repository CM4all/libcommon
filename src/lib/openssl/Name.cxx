// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "Name.hxx"
#include "MemBio.hxx"
#include "util/ScopeExit.hxx"

#include <openssl/x509.h>

#include <cassert>

AllocatedString
ToString(const X509_NAME *name)
{
	if (name == nullptr)
		return nullptr;

	return BioWriterToString([name](BIO &bio){
			X509_NAME_print_ex(&bio, name, 0,
					   ASN1_STRFLGS_UTF8_CONVERT |
					   ASN1_STRFLGS_ESC_2253 |
					   ASN1_STRFLGS_ESC_CTRL |
					   XN_FLAG_SEP_COMMA_PLUS);
		});
}

AllocatedString
NidToString(const X509_NAME &name, int nid) noexcept
{
	const int i = X509_NAME_get_index_by_NID(&name, nid, -1);
	if (i < 0)
		return nullptr;

	const X509_NAME_ENTRY *entry = X509_NAME_get_entry(&name, i);
	assert(entry != nullptr);

	unsigned char *utf8;
	const int length = ASN1_STRING_to_UTF8(&utf8, X509_NAME_ENTRY_get_data(entry));
	if (length < 0)
		return nullptr;

	AtScopeExit(utf8) { OPENSSL_free(utf8); };

	const std::string_view value{reinterpret_cast<const char *>(utf8),
				     static_cast<std::size_t>(length)};
	if (value.find('\0') != value.npos)
		return nullptr;

	return AllocatedString{value};
}

static AllocatedString
GetCommonName(const X509_NAME &name) noexcept
{
	return NidToString(name, NID_commonName);
}

AllocatedString
GetCommonName(const X509 &cert) noexcept
{
	const X509_NAME *subject = X509_get_subject_name(&cert);
	return subject != nullptr
		? GetCommonName(*subject)
		: nullptr;
}

AllocatedString
GetIssuerCommonName(const X509 &cert) noexcept
{
	const X509_NAME *subject = X509_get_issuer_name(&cert);
	return subject != nullptr
		? GetCommonName(*subject)
		: nullptr;
}
