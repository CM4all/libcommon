// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "lua/Error.hxx"
#include "lua/State.hxx"
#include "lua/StringView.hxx"
#include "lua/Util.hxx"
#include "lua/mariadb/Init.hxx"
#include "net/IPv4Address.hxx"
#include "net/StaticSocketAddress.hxx"
#include "net/UniqueSocketDescriptor.hxx"
#include "util/SpanCast.hxx"

#include <gtest/gtest.h>

extern "C" {
#include <lauxlib.h>
#include <lualib.h>
}

#include <cstdint>
#include <string>
#include <thread>

#include <sys/socket.h>

using std::string_view_literals::operator""sv;

namespace {

/**
 * A minimal MariaDB server which answers every prepared statement
 * with the two rows "x" and "y" in column "a".
 */
class FakeServer {
	UniqueSocketDescriptor listener;
	std::thread thread;

public:
	FakeServer() {
		if (!listener.Create(AF_INET, SOCK_STREAM, 0) ||
		    !listener.Bind(IPv4Address{IPv4Address::Loopback(), 0}) ||
		    !listener.Listen(1))
			throw std::runtime_error{"Failed to create listener"};

		thread = std::thread{[this]{ Run(); }};
	}

	~FakeServer() noexcept {
		thread.join();
	}

	unsigned GetPort() const noexcept {
		return IPv4Address::Cast(listener.GetLocalAddress()).GetPort();
	}

private:
	void Run() noexcept {
		const auto s = listener.Accept();
		if (s.IsDefined())
			Serve(s);
	}

	static void SendPacket(SocketDescriptor s, uint_least8_t &seq,
			       std::string_view payload) noexcept {
		const std::size_t size = payload.size();
		std::string packet{
			char(size), char(size >> 8), char(size >> 16),
			char(seq++),
		};
		packet.append(payload);
		s.FullWrite(AsBytes(packet));
	}

	static bool ReceivePacket(SocketDescriptor s, uint_least8_t &seq,
				  std::string &payload) noexcept {
		uint8_t header[4];
		if (s.Read(std::as_writable_bytes(std::span{header})) != sizeof(header))
			return false;

		payload.resize(header[0] | (header[1] << 8) | (header[2] << 16));
		if (!payload.empty() &&
		    s.Receive(std::as_writable_bytes(std::span{payload}), MSG_WAITALL) != (ssize_t)payload.size())
			return false;

		seq = header[3] + 1;
		return true;
	}

	static void SendColumnDefinition(SocketDescriptor s,
					 uint_least8_t &seq) noexcept {
		/* catalog "def", empty schema/table/org_table, name
		   "a", empty org_name, utf8 VAR_STRING */
		SendPacket(s, seq, "\x03" "def" "\x00\x00\x00" "\x01" "a" "\x00"
			   "\x0c" "\x21\x00" "\x10\x00\x00\x00" "\xfd"
			   "\x00\x00" "\x00" "\x00\x00"sv);
	}

	static void SendEOF(SocketDescriptor s, uint_least8_t &seq) noexcept {
		SendPacket(s, seq, "\xfe\x00\x00\x02\x00"sv);
	}

	static void Serve(SocketDescriptor s) noexcept {
		uint_least8_t seq = 0;
		SendPacket(s, seq,
			   "\x0a" "5.5.5-10.11.0-MariaDB\0"
			   "\x01\x00\x00\x00" // connection id
			   "abcdefgh\0"
			   "\x01\xa2" // CLIENT_LONG_PASSWORD|PROTOCOL_41|TRANSACTIONS|SECURE_CONNECTION
			   "\x21" // utf8
			   "\x02\x00" // SERVER_STATUS_AUTOCOMMIT
			   "\x08\x00" // CLIENT_PLUGIN_AUTH
			   "\x15" // length of auth plugin data
			   "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
			   "ijklmnopqrst\0"
			   "mysql_native_password\0"sv);

		std::string request;
		if (!ReceivePacket(s, seq, request))
			return;

		SendPacket(s, seq, "\x00\x00\x00\x02\x00\x00\x00"sv);

		while (ReceivePacket(s, seq, request)) {
			if (request.empty())
				return;

			switch (request.front()) {
			case 0x01: // COM_QUIT
				return;

			case 0x16: // COM_STMT_PREPARE
				/* statement 1 with one column and no parameters */
				SendPacket(s, seq, "\x00" "\x01\x00\x00\x00" "\x01\x00"
					   "\x00\x00" "\x00" "\x00\x00"sv);
				SendColumnDefinition(s, seq);
				SendEOF(s, seq);
				break;

			case 0x17: // COM_STMT_EXECUTE
				SendPacket(s, seq, "\x01"sv);
				SendColumnDefinition(s, seq);
				SendEOF(s, seq);
				SendPacket(s, seq, "\x00\x00\x01x"sv);
				SendPacket(s, seq, "\x00\x00\x01y"sv);
				SendEOF(s, seq);
				break;

			case 0x19: // COM_STMT_CLOSE
				break;

			case 0x1a: // COM_STMT_RESET
				SendPacket(s, seq, "\x00\x00\x00\x02\x00\x00\x00"sv);
				break;

			default:
				return;
			}
		}
	}
};

} // anonymous namespace

/**
 * Drop all references to the connection, collect garbage and then
 * use the prepared statement result.
 */
TEST(LuaMariaDB, SResultKeepsConnection)
{
	FakeServer server;

	const Lua::State main{luaL_newstate()};
	lua_State *const L = main.get();
	luaL_openlibs(L);
	Lua::MariaDB::Init(L);

	Lua::SetGlobal(L, "port", (lua_Integer)server.GetPort());

	if (luaL_dostring(L, R"(
local c = mariadb:new({host="127.0.0.1", port=port, user="test"})
local r = c:execute("SELECT 'x' AS a UNION ALL SELECT 'y'", {})
c = nil
collectgarbage()
collectgarbage()

local row1 = r:fetch()
local row2 = r:fetch()
local row3 = r:fetch()
r:close()

a1, a2, end_of_result = row1.a, row2.a, row3 == nil
)"))
		throw Lua::PopError(L);

	lua_getglobal(L, "a1");
	EXPECT_EQ(Lua::ToStringView(L, -1), "x"sv);
	lua_getglobal(L, "a2");
	EXPECT_EQ(Lua::ToStringView(L, -1), "y"sv);
	lua_getglobal(L, "end_of_result");
	EXPECT_TRUE(lua_toboolean(L, -1));
	lua_pop(L, 3);

	/* now nothing references the connection anymore */
	lua_gc(L, LUA_GCCOLLECT, 0);
}
