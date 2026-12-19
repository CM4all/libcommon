// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "http/ETag.hxx"

#include <gtest/gtest.h>

TEST(ETag, StrongEquals)
{
	EXPECT_TRUE(ETagStrongEquals(R"("abc")", R"("abc")"));
	EXPECT_FALSE(ETagStrongEquals(R"("abc")", R"("xyz")"));
	EXPECT_FALSE(ETagStrongEquals(R"(W/"abc")", R"("abc")"));
	EXPECT_FALSE(ETagStrongEquals(R"("abc")", R"(W/"abc")"));
	EXPECT_FALSE(ETagStrongEquals(R"(W/"abc")", R"(W/"abc")"));
}

TEST(ETag, WeakEquals)
{
	EXPECT_TRUE(ETagWeakEquals(R"("abc")", R"("abc")"));
	EXPECT_FALSE(ETagWeakEquals(R"("abc")", R"("xyz")"));
	EXPECT_TRUE(ETagWeakEquals(R"(W/"abc")", R"("abc")"));
	EXPECT_TRUE(ETagWeakEquals(R"("abc")", R"(W/"abc")"));
	EXPECT_TRUE(ETagWeakEquals(R"(W/"abc")", R"(W/"abc")"));
	EXPECT_FALSE(ETagWeakEquals(R"(W/"abc")", R"(W/"xyz")"));
}

TEST(ETag, Selects)
{
	EXPECT_TRUE(ETagSelects(R"("abc")", R"("abc")"));
	EXPECT_FALSE(ETagSelects(R"("abc")", R"("xyz")"));
	EXPECT_FALSE(ETagSelects(R"("abc")", R"(W/"abc")"));
	EXPECT_TRUE(ETagSelects(R"(W/"abc")", R"("abc")"));
	EXPECT_TRUE(ETagSelects(R"(W/"abc")", R"(W/"abc")"));
	EXPECT_FALSE(ETagSelects(R"(W/"abc")", R"(W/"xyz")"));
}

TEST(ETag, ListContains)
{
	EXPECT_TRUE(ETagListContains(R"("abc")", R"("abc")", false));
	EXPECT_TRUE(ETagListContains(R"("xyz", "abc")", R"("abc")", false));
	EXPECT_TRUE(ETagListContains(R"("xyz","abc")", R"("abc")", false));
	EXPECT_FALSE(ETagListContains(R"("xyz", "foo")", R"("abc")", false));
	EXPECT_FALSE(ETagListContains("", R"("abc")", false));

	/* commas inside the quotes */
	EXPECT_TRUE(ETagListContains(R"("a,b", "c")", R"("a,b")", false));
	EXPECT_FALSE(ETagListContains(R"("a,b")", R"("a")", false));
	EXPECT_FALSE(ETagListContains(R"("a,b")", R"("b")", false));

	/* strong vs. weak */
	EXPECT_FALSE(ETagListContains(R"(W/"abc")", R"("abc")", false));
	EXPECT_FALSE(ETagListContains(R"(W/"abc")", R"(W/"abc")", false));
	EXPECT_TRUE(ETagListContains(R"(W/"abc")", R"("abc")", true));
	EXPECT_TRUE(ETagListContains(R"("xyz", W/"abc")", R"(W/"abc")", true));
	EXPECT_TRUE(ETagListContains(R"("abc")", R"(W/"abc")", true));

	/* malformed */
	EXPECT_FALSE(ETagListContains("abc", R"("abc")", false));
	EXPECT_FALSE(ETagListContains(R"("abc)", R"("abc")", false));
	EXPECT_FALSE(ETagListContains(R"("xyz" "abc")", R"("abc")", false));
}
