// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "io/FileName.hxx"

#include <gtest/gtest.h>

using std::string_view_literals::operator""sv;

TEST(FileName, IsCanonicalAbsolutePath)
{
	EXPECT_TRUE(IsCanonicalAbsolutePath("/a"sv));
	EXPECT_TRUE(IsCanonicalAbsolutePath("/a/b"sv));
	EXPECT_TRUE(IsCanonicalAbsolutePath("/a/.b/c.."sv));
	EXPECT_TRUE(IsCanonicalAbsolutePath("/..."sv));

	EXPECT_FALSE(IsCanonicalAbsolutePath(""sv));
	EXPECT_FALSE(IsCanonicalAbsolutePath("/"sv));
	EXPECT_FALSE(IsCanonicalAbsolutePath("//"sv));
	EXPECT_FALSE(IsCanonicalAbsolutePath("a"sv));
	EXPECT_FALSE(IsCanonicalAbsolutePath("a/b"sv));
	EXPECT_FALSE(IsCanonicalAbsolutePath("/a/"sv));
	EXPECT_FALSE(IsCanonicalAbsolutePath("//a"sv));
	EXPECT_FALSE(IsCanonicalAbsolutePath("/a//b"sv));
	EXPECT_FALSE(IsCanonicalAbsolutePath("/."sv));
	EXPECT_FALSE(IsCanonicalAbsolutePath("/.."sv));
	EXPECT_FALSE(IsCanonicalAbsolutePath("/a/."sv));
	EXPECT_FALSE(IsCanonicalAbsolutePath("/a/.."sv));
	EXPECT_FALSE(IsCanonicalAbsolutePath("/a/./b"sv));
	EXPECT_FALSE(IsCanonicalAbsolutePath("/a/../b"sv));
	EXPECT_FALSE(IsCanonicalAbsolutePath("/foo\0bar"sv));
}
