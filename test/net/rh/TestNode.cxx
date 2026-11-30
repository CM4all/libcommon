// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "net/rh/Node.hxx"
#include "net/IPv4Address.hxx"
#include "util/SpanCast.hxx"

#include <avahi-common/strlst.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>

using std::string_view_literals::operator""sv;

static std::array<RendezvousHashing::Node, 8>
MakeNodes(const char *txt) noexcept
{
	std::array<RendezvousHashing::Node, 8> nodes;

	AvahiStringList *list = avahi_string_list_new("weight=2", nullptr);
	AvahiStringList *special = avahi_string_list_new(txt, nullptr);

	for (std::size_t i = 0; i < nodes.size(); ++i)
		nodes[i].Update(IPv4Address{192, 168, 1, static_cast<uint8_t>(i + 1), 80},
				i == 3 ? special : list, {});

	avahi_string_list_free(special);
	avahi_string_list_free(list);

	return nodes;
}

static std::array<InetAddress, 8>
Sort(std::array<RendezvousHashing::Node, 8> nodes,
     std::string_view sticky_source) noexcept
{
	for (auto &i : nodes)
		i.UpdateRendezvousScore(AsBytes(sticky_source));

	std::sort(nodes.begin(), nodes.end(), [](const auto &a, const auto &b){
		return RendezvousHashing::Node::Compare(Arch::NONE, a, b);
	});

	std::array<InetAddress, 8> result;
	std::transform(nodes.begin(), nodes.end(), result.begin(),
		       [](const auto &i){ return i.GetAddress(); });
	return result;
}

static bool
operator==(const std::array<InetAddress, 8> &a,
	   const std::array<InetAddress, 8> &b) noexcept
{
	return std::equal(a.begin(), a.end(), b.begin(), b.end(),
			  [](const InetAddress &x, const InetAddress &y){
				  return SocketAddress{x} == SocketAddress{y};
			  });
}

/**
 * A node with a non-finite weight in its TXT record is sorted as if
 * it had the default weight.
 */
TEST(RendezvousHashingNode, NotFiniteWeight)
{
	const auto expected = MakeNodes("weight=1");

	for (const char *txt : {"weight=nan", "weight=-nan(1)", "weight=inf"}) {
		const auto nodes = MakeNodes(txt);

		for (const auto sticky : {"foo"sv, "bar"sv, "example.com"sv, ""sv}) {
			for (const auto &i : nodes) {
				const double score = i.CalculateRendezvousScore(AsBytes(sticky));
				EXPECT_TRUE(std::isfinite(score)) << txt;
			}

			EXPECT_TRUE(Sort(nodes, sticky) == Sort(expected, sticky))
				<< txt << " " << sticky;
		}
	}
}
