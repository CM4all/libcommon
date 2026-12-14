// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "spawn/Server.hxx"
#include "spawn/Config.hxx"
#include "spawn/CgroupState.hxx"
#include "spawn/Hook.hxx"
#include "spawn/Prepared.hxx"
#include "spawn/IProtocol.hxx"
#include "spawn/Builder.hxx"
#include "spawn/Parser.hxx"
#include "net/SocketPair.hxx"
#include "net/UniqueSocketDescriptor.hxx"
#include "util/PrintException.hxx"

#include <gtest/gtest.h>

#include <chrono>
#include <set>
#include <string>

#include <poll.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace Spawn;

/**
 * Rejects every request with an error message which contains the
 * first argument twice, i.e. which is longer than any datagram.
 */
struct RejectHook final : SpawnHook {
	bool Verify(const PreparedChildProcess &p) override {
		std::string msg{p.args.front()};
		msg += p.args.front();
		throw std::runtime_error{msg};
	}
};

static pid_t
LaunchServer(UniqueSocketDescriptor &&socket, UniqueSocketDescriptor &client)
{
	const pid_t pid = fork();
	if (pid == 0) {
		client.Close();

		try {
			SpawnConfig config;
			CgroupState cgroup_state;
			RejectHook hook;
			RunSpawnServer(config, cgroup_state, false, &hook,
				       std::move(socket));
			_exit(EXIT_SUCCESS);
		} catch (...) {
			PrintException(std::current_exception());
			_exit(EXIT_FAILURE);
		}
	}

	return pid;
}

static void
SendExec(SocketDescriptor socket, unsigned id, const std::string &arg)
{
	Serializer s{RequestCommand::EXEC};
	s.WriteUnsigned(id);
	s.WriteString("test");
	s.Write(ExecCommand::UID_GID);
	s.WriteT(uid_t{1});
	s.WriteT(gid_t{1});
	s.WriteT(uid_t{1});
	s.WriteT(gid_t{1});
	s.WriteU8(0);
	s.WriteString(ExecCommand::ARG, arg);
	Send<1>(socket, s);
}

/**
 * Receive EXEC_COMPLETE records until all ids have been seen.
 *
 * @return false if the connection was closed or timed out
 */
static bool
ReceiveExecComplete(SocketDescriptor socket, std::set<unsigned> &ids,
		    const std::string &arg)
{
	while (!ids.empty()) {
		struct pollfd pfd{.fd = socket.Get(), .events = POLLIN};
		if (poll(&pfd, 1, 5000) <= 0)
			return false;

		std::array<std::byte, MAX_DATAGRAM_SIZE> buffer;
		const auto nbytes = socket.Receive(buffer);
		if (nbytes <= 0)
			return false;

		Payload payload{std::span{buffer}.first(nbytes)};
		if (static_cast<ResponseCommand>(payload.ReadByte()) !=
		    ResponseCommand::EXEC_COMPLETE)
			continue;

		while (!payload.empty()) {
			unsigned id;
			payload.ReadUnsigned(id);
			std::chrono::steady_clock::duration duration;
			payload.ReadT(duration);
			const std::string_view error = payload.ReadString();

			EXPECT_EQ(ids.erase(id), 1U);
			EXPECT_FALSE(error.empty());
			EXPECT_LE(error.size(), 4096U);
			EXPECT_TRUE(std::string_view{arg}.starts_with(error));
		}
	}

	return true;
}

TEST(SpawnServer, LongErrors)
{
	auto [client, server] = CreateSocketPairNonBlock(SOCK_SEQPACKET);

	const pid_t pid = LaunchServer(std::move(server), client);
	ASSERT_GT(pid, 0);
	server.Close();
	client.SetBlocking();

	const std::string arg(MAX_DATAGRAM_SIZE - 256, 'x');

	std::set<unsigned> ids;
	for (unsigned id = 1; id <= 64; ++id) {
		SendExec(client, id, arg);
		ids.insert(id);
	}

	EXPECT_TRUE(ReceiveExecComplete(client, ids, arg));

	/* the connection is still usable */
	SendExec(client, 100, arg);
	ids.insert(100);
	EXPECT_TRUE(ReceiveExecComplete(client, ids, arg));

	client.Close();

	int status;
	ASSERT_EQ(waitpid(pid, &status, 0), pid);
	EXPECT_TRUE(WIFEXITED(status));
	EXPECT_EQ(WEXITSTATUS(status), EXIT_SUCCESS);
}
