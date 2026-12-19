// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#pragma once

#include "UidGid.hxx"
#include "spawn/config.h"

#ifdef HAVE_LIBSYSTEMD
#include "Systemd.hxx"
#endif

#include <cstdint>
#include <set>
#include <stdexcept>
#include <string>

/**
 * Configuration for the spawner.
 */
struct SpawnConfig {
#ifdef HAVE_LIBSYSTEMD
	/**
	 * If non-empty, then a new systemd scope is created for the
	 * spawner process.
	 */
	std::string systemd_scope;

	std::string systemd_scope_description;

	SystemdUnitProperties systemd_scope_properties;

	/**
	 * If non-empty, then the new systemd scope is created in the
	 * specified slice.
	 */
	std::string systemd_slice;
#endif

	/**
	 * Run the spawner itself as this user.
	 */
	UidGid spawner_uid_gid;

	UidGid default_uid_gid;

	std::set<uid_t> allowed_uids;
	std::set<gid_t> allowed_gids;

	/**
	 * If non-zero, then all user ids from this value on are
	 * allowed.
	 */
	uid_t allow_all_uids_from = 0;

#ifdef HAVE_LIBSYSTEMD
	/**
	 * If non-zero, then all cgroups can be managed by this gid.
	 * All cgroups are then owned by this gid and are
	 * group-writable.
	 */
	gid_t cgroups_writable_by_gid = 0;

	enum class CreateSystemdScope : uint_least8_t {
		NO,
		YES,
		OPTIONAL,
	};

	/**
	 * Is a systemd scope optional?  This option is only for
	 * debugging/development if launched by an unprivileged user.
	 */
	CreateSystemdScope create_systemd_scope = CreateSystemdScope::YES;

	/**
	 * Does the client support the "reclaim" process?  Only if
	 * this is set, #SpawnConfigParser accepts the
	 * "proactive_memory_reclaim" option.
	 */
	bool reclaim_allowed = false;

	/**
	 * Start a process which writes to "memory.reclaim" on behalf
	 * of the client?  See LaunchSpawnServerResult::reclaim.
	 */
	bool reclaim_enabled = false;
#endif

	/**
	 * Attempt to run the spawner in a new PID namespace?  This
	 * means it cannot attach to externally managed PID namespaces
	 * (e.g. from spawn-accessory via
	 * NamespaceOptions::pid_namespace).
	 */
	bool pid_namespace = true;

	/**
	 * Ignore #allowed_uids and #allowed_gids, and allow all uids/gids
	 * (except for root:root)?  This is a kludge for the Workshop
	 * project for backwards compatibility with version 1.
	 */
	bool allow_any_uid_gid = false;

	bool HasAllowedUid() const noexcept {
		return allow_any_uid_gid || allow_all_uids_from > 0 ||
			!allowed_uids.empty();
	}

	bool HasAllowedGid() const noexcept {
		return allow_any_uid_gid ||
			!allowed_gids.empty();
	}

	[[gnu::pure]]
	bool IsUidAllowed(uid_t uid) const noexcept {
		return uid != UidGid::ILLEGAL_UID &&
			((allow_all_uids_from > 0 &&
			  uid >= allow_all_uids_from) ||
			 allowed_uids.find(uid) != allowed_uids.end());
	}

	[[gnu::pure]]
	bool IsGidAllowed(gid_t gid) const noexcept {
		return gid != UidGid::ILLEGAL_GID &&
			allowed_gids.find(gid) != allowed_gids.end();
	}

	void VerifyUid(uid_t uid) const;
	void VerifyGid(gid_t gid) const;

	template<typename I>
	void VerifyGroups(I begin, I end) const {
		for (I i = begin; i != end; ++i) {
			if (*i == 0)
				return;

			VerifyGid(*i);
		}
	}

	void Verify(const UidGid &uid_gid) const;

	bool UsesDBus() const noexcept {
#ifdef HAVE_LIBSYSTEMD
		return create_systemd_scope != CreateSystemdScope::NO;
#else
		return false;
#endif
	}
};
