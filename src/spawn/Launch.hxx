// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#pragma once

#include "net/UniqueSocketDescriptor.hxx"
#include "io/UniqueFileDescriptor.hxx"

struct SpawnConfig;
class SpawnHook;
class UniqueSocketDescriptor;

struct LaunchSpawnServerResult {
	UniqueFileDescriptor pidfd;

	/**
	 * A seqpacket socket connection to the spawner.
	 */
	UniqueSocketDescriptor socket;

	/**
	 * An O_PATH file descriptor of the cgroup managed by the
	 * spawner.
	 */
	UniqueFileDescriptor cgroup;

	/**
	 * A seqpacket socket connection to the "reclaim" process (see
	 * StartReclaimProcess()) if SpawnConfig::reclaim was set and
	 * the cgroup has a "memory.reclaim" file.
	 */
	UniqueSocketDescriptor reclaim;
};

/**
 * An overload which creates the socketpair automatically and returns
 * the connection (but discards the pidfd).
 *
 * Throws on error.
 */
LaunchSpawnServerResult
LaunchSpawnServer(const SpawnConfig &config, SpawnHook *hook);
