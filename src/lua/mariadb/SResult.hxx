// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#pragma once

struct lua_State;
class MysqlStatement;

namespace Lua::MariaDB {

void
InitSResult(lua_State *L);

/**
 * @param connection_idx the stack index of the connection object;
 * the new object holds a reference to it
 */
int
NewSResult(lua_State *L, int connection_idx, MysqlStatement &&stmt);

} // namespace Lua::MariaDB
