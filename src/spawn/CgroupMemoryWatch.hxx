// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#pragma once

#include "event/InotifyEvent.hxx"
#include "event/PipeEvent.hxx"
#include "io/UniqueFileDescriptor.hxx"

#include <cstdint>

class CgroupMemoryWatch final : InotifyHandler {
	UniqueFileDescriptor fd;

	/**
	 * "memory.stat"
	 */
	UniqueFileDescriptor stat_fd;

	InotifyEvent inotify;

	/**
	 * Subscription for "memory.pressure".
	 */
	PipeEvent pressure;

	/**
	 * @param pressure true if this is a "memory.pressure" (PSI)
	 * notification, false for a "memory.events" change
	 */
	BoundMethod<void(uint_least64_t value, bool pressure) noexcept> callback;

public:
	/**
	 * Throws if the group memory usage file could not be opened.
	 *
	 * @param group_fd a file descriptor to the cgroup directory
	 * to be watched
	 */
	CgroupMemoryWatch(EventLoop &event_loop,
			  FileDescriptor group_fd,
			  BoundMethod<void(uint_least64_t value, bool pressure) noexcept> _callback);

	~CgroupMemoryWatch() noexcept;

	auto &GetEventLoop() const noexcept {
		return inotify.GetEventLoop();
	}

	/**
	 * Determines the current memory usage.
	 *
	 * Throws on error.
	 */
	uint_least64_t GetMemoryUsage() const;

	struct EffectiveMemoryUsage {
		uint_least64_t usage;

		/**
		 * The amount of memory which the kernel can reclaim
		 * cheaply [bytes], regardless of the reserve.
		 */
		uint_least64_t reclaimable;

		/**
		 * "workingset_refault_file" (the total size of page
		 * cache pages which were faulted in again shortly
		 * after being reclaimed) [bytes].
		 */
		uint_least64_t refault_file;
	};

	/**
	 * Like GetMemoryUsage(), but excludes memory which the kernel
	 * can reclaim cheaply (inactive page cache and reclaimable
	 * slab).
	 *
	 * Throws on error.
	 *
	 * @param reserve the amount of reclaimable memory which is
	 * still counted, to leave room for the page cache working set
	 */
	EffectiveMemoryUsage GetEffectiveMemoryUsage(uint_least64_t reserve) const;

private:
	void OnPressure(unsigned events) noexcept;

	/* virtual methods from class InotifyHandler */
	void OnInotify(int wd, unsigned mask, const char *name) override;
	void OnInotifyError(std::exception_ptr error) noexcept override;
};
