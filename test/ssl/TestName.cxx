// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "lib/openssl/Name.hxx"
#include "lib/openssl/Error.hxx"
#include "lib/openssl/UniqueX509.hxx"
#include "util/AllocatedString.hxx"

#include <gtest/gtest.h>

#include <string>

using std::string_view_literals::operator""sv;

static void
AddEntry(X509_NAME &name, int nid, int type, std::string_view value)
{
	if (!X509_NAME_add_entry_by_NID(&name, nid, type,
					reinterpret_cast<const unsigned char *>(value.data()),
					value.size(), -1, 0))
		throw SslError{};
}

static UniqueX509_NAME
MakeName(std::initializer_list<std::pair<int, std::string_view>> entries)
{
	UniqueX509_NAME name{X509_NAME_new()};
	for (const auto &[nid, value] : entries)
		AddEntry(*name, nid, V_ASN1_UTF8STRING, value);
	return name;
}

/**
 * Create an (unsigned) certificate with the given name as subject
 * and issuer.
 */
static UniqueX509
MakeCert(X509_NAME &name)
{
	UniqueX509 cert{X509_new()};
	if (!X509_set_subject_name(cert.get(), &name) ||
	    !X509_set_issuer_name(cert.get(), &name))
		throw SslError{};
	return cert;
}

static std::string_view
ToStringView(const AllocatedString &s) noexcept
{
	return s == nullptr ? std::string_view{} : std::string_view{s.c_str()};
}

TEST(Name, ToStringNull)
{
	EXPECT_EQ(ToString(nullptr), nullptr);
}

TEST(Name, ToStringEscapeSeparator)
{
	const auto a = MakeName({{NID_commonName, "a,O=b"sv}});
	const auto b = MakeName({{NID_commonName, "a"sv}, {NID_organizationName, "b"sv}});

	EXPECT_EQ(ToStringView(ToString(a.get())), "CN=a\\,O=b"sv);
	EXPECT_EQ(ToStringView(ToString(b.get())), "CN=a,O=b"sv);

	const auto c = MakeName({{NID_commonName, "a+O=b"sv}});
	EXPECT_EQ(ToStringView(ToString(c.get())), "CN=a\\+O=b"sv);

	const auto d = MakeName({{NID_commonName, "a\\,O=b"sv}});
	EXPECT_EQ(ToStringView(ToString(d.get())), "CN=a\\\\\\,O=b"sv);
}

TEST(Name, ToStringEscapeControl)
{
	const auto name = MakeName({{NID_commonName, "x\ny\0z"sv},
				    {NID_organizationName, "o"sv}});
	EXPECT_EQ(ToStringView(ToString(name.get())), "CN=x\\0Ay\\00z,O=o"sv);
}

TEST(Name, ToStringUTF8)
{
	const auto name = MakeName({{NID_commonName, "\xc3\xa4"sv}});
	EXPECT_EQ(ToStringView(ToString(name.get())), "CN=\xc3\xa4"sv);
}

TEST(Name, CommonName)
{
	const auto name = MakeName({{NID_organizationName, "o"sv},
				    {NID_commonName, "example.com"sv}});
	const auto cert = MakeCert(*name);

	EXPECT_EQ(ToStringView(GetCommonName(*cert)), "example.com"sv);
	EXPECT_EQ(ToStringView(GetIssuerCommonName(*cert)), "example.com"sv);
}

TEST(Name, NoCommonName)
{
	const auto name = MakeName({{NID_organizationName, "o"sv}});
	const auto cert = MakeCert(*name);

	EXPECT_EQ(GetCommonName(*cert), nullptr);
	EXPECT_EQ(GetIssuerCommonName(*cert), nullptr);
}

TEST(Name, CommonNameNul)
{
	const auto name = MakeName({{NID_commonName, "example.com\0.evil"sv}});
	const auto cert = MakeCert(*name);

	EXPECT_EQ(GetCommonName(*cert), nullptr);
	EXPECT_EQ(GetIssuerCommonName(*cert), nullptr);
}

TEST(Name, CommonNameLong)
{
	const std::string value(2000, 'a');
	const auto name = MakeName({{NID_commonName, value}});
	const auto cert = MakeCert(*name);

	EXPECT_EQ(ToStringView(GetCommonName(*cert)), value);
	EXPECT_EQ(ToStringView(GetIssuerCommonName(*cert)), value);
}

TEST(Name, CommonNameBMPString)
{
	UniqueX509_NAME name{X509_NAME_new()};
	/* "hä" in UCS-2BE */
	AddEntry(*name, NID_commonName, V_ASN1_BMPSTRING, "\0h\0\xe4"sv);
	const auto cert = MakeCert(*name);

	EXPECT_EQ(ToStringView(GetCommonName(*cert)), "h\xc3\xa4"sv);
	EXPECT_EQ(ToStringView(GetIssuerCommonName(*cert)), "h\xc3\xa4"sv);
}
