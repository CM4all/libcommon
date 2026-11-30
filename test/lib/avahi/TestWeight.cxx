// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "lib/avahi/Weight.hxx"

#include <gtest/gtest.h>

#include <cmath>

static double
GetWeight(const char *txt) noexcept
{
	AvahiStringList *list = avahi_string_list_new(txt, nullptr);
	const double weight = Avahi::GetWeightFromTxt(list);
	avahi_string_list_free(list);
	return weight;
}

TEST(AvahiWeight, Missing)
{
	EXPECT_EQ(Avahi::GetWeightFromTxt(nullptr), 1.0);
	EXPECT_EQ(GetWeight("foo=bar"), 1.0);
	EXPECT_EQ(GetWeight("weight"), 1.0);
	EXPECT_EQ(GetWeight("weight="), 1.0);
}

TEST(AvahiWeight, Valid)
{
	EXPECT_EQ(GetWeight("weight=1"), 1.0);
	EXPECT_EQ(GetWeight("weight=0.5"), 0.5);
	EXPECT_EQ(GetWeight("weight=42"), 42.0);
	EXPECT_EQ(GetWeight("weight=1e6"), 1e6);
	EXPECT_EQ(GetWeight("weight=0x10"), 16.0);
}

TEST(AvahiWeight, Invalid)
{
	for (const char *s : {
			"weight=0",
			"weight=-0",
			"weight=-1",
			"weight=1e7",
			"weight=1e-400",
			"weight=1x",
			"weight= 1 ",
			"weight=x",
		}) {
		EXPECT_EQ(GetWeight(s), 1.0) << s;
	}
}

TEST(AvahiWeight, NotFinite)
{
	for (const char *s : {
			"weight=nan",
			"weight=NaN",
			"weight=NAN",
			"weight=+nan",
			"weight=-nan",
			"weight=-NAN",
			"weight=nan()",
			"weight=nan(1)",
			"weight=NAN(0x7ff)",
			"weight=nan(abc_123)",
			"weight=-nan(42)",
			"weight=inf",
			"weight=INF",
			"weight=+inf",
			"weight=-inf",
			"weight=infinity",
			"weight=Infinity",
			"weight=-INFINITY",
			"weight=1e400",
			"weight=-1e400",
		}) {
		const double weight = GetWeight(s);
		EXPECT_TRUE(weight > 0 && weight <= 1e6) << s;
		EXPECT_EQ(weight, 1.0) << s;
	}
}
