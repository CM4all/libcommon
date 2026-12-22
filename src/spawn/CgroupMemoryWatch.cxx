// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "CgroupMemoryWatch.hxx"
#include "event/Loop.hxx"
#include "io/FileAt.hxx"
#include "io/Open.hxx"
#include "io/SmallTextFile.hxx"
#include "io/UniqueFileDescriptor.hxx"
#include "io/linux/ProcPath.hxx"
#include "system/Error.hxx"
#include "system/PageSize.hxx"
#include "util/NumberParser.hxx"
#include "util/PrintException.hxx"
#include "util/SpanCast.hxx"
#include "util/StringSplit.hxx"
#include "util/StringStrip.hxx"

#include <string_view>

#include <fcntl.h> // for O_WRONLY

using std::string_view_literals::operator""sv;

static UniqueFileDescriptor
OpenMemoryUsage(FileDescriptor group_fd)
{
	return OpenReadOnly({group_fd, "memory.current"});
}

static uint_least64_t
ParseUint64(std::string_view s)
{
	const auto value = ParseInteger<uint_least64_t>(StripRight(s));
	if (!value)
		throw std::runtime_error("Failed to parse cgroup file");

	return *value;
}

static uint_least64_t
ReadUint64(FileDescriptor fd)
{
	return WithSmallTextFile<64>(fd, ParseUint64);
}

struct MemoryStat {
	/**
	 * The amount of memory which the kernel can reclaim
	 * cheaply [bytes] (inactive page cache and reclaimable
	 * slab).
	 */
	uint_least64_t reclaimable = 0;

	/**
	 * "workingset_refault_file" [pages].
	 */
	uint_least64_t refault_file = 0;
};

static MemoryStat
ReadMemoryStat(FileDescriptor fd)
{
	MemoryStat result;

	ForEachTextLine<8192>(fd, [&result](std::string_view line){
		const auto [name, value] = Split(line, ' ');
		if (name == "inactive_file"sv || name == "slab_reclaimable"sv)
			result.reclaimable += ParseUint64(value);
		else if (name == "workingset_refault_file"sv)
			result.refault_file = ParseUint64(value);
	});

	return result;
}

CgroupMemoryWatch::CgroupMemoryWatch(EventLoop &event_loop,
				     FileDescriptor group_fd,
				     BoundMethod<void(uint_least64_t value, bool pressure) noexcept> _callback)
	:fd(OpenMemoryUsage(group_fd)),
	 stat_fd(OpenReadOnly({group_fd, "memory.stat"})),
	 inotify(event_loop, *this),
	 pressure(event_loop, BIND_THIS_METHOD(OnPressure)),
	 callback(_callback)
{
	inotify.AddModifyWatch(ProcFdPath(OpenPath({group_fd, "memory.events"})));

	if (UniqueFileDescriptor pressure_fd;
	    pressure_fd.Open({group_fd, "memory.pressure"}, O_WRONLY)) {
		/* subscribe to a notification every 2 seconds if the
		   "some" memory pressure goes above 10% */
		constexpr auto w = "some 200000 2000000"sv;
		if (pressure_fd.Write(AsBytes(w)) > 0) {
			pressure.Open(pressure_fd.Release());
			pressure.Schedule(pressure.EXCEPTIONAL);
		}
	}
}

CgroupMemoryWatch::~CgroupMemoryWatch() noexcept
{
	pressure.Close();
}

uint_least64_t
CgroupMemoryWatch::GetMemoryUsage() const
{
	return ReadUint64(fd);
}

CgroupMemoryWatch::EffectiveMemoryUsage
CgroupMemoryWatch::GetEffectiveMemoryUsage(uint_least64_t reserve) const
{
	const uint_least64_t usage = GetMemoryUsage();
	const auto stat = ReadMemoryStat(stat_fd);
	const uint_least64_t refault_file = stat.refault_file * PAGE_SIZE;
	if (stat.reclaimable <= reserve)
		return {usage, stat.reclaimable, refault_file};

	const uint_least64_t excluded = stat.reclaimable - reserve;

	/* the two files are not read atomically */
	return {usage > excluded ? usage - excluded : 0, stat.reclaimable, refault_file};
}

void
CgroupMemoryWatch::OnPressure(unsigned events) noexcept
{
	if (events & pressure.ERROR) {
		pressure.Close();
		return;
	}

	uint_least64_t value = UINT64_MAX;

	try {
		value = GetMemoryUsage();
	} catch (...) {
		PrintException(std::current_exception());
	}

	callback(value, true);
}

void
CgroupMemoryWatch::OnInotify(int, unsigned, const char *)
{
	uint_least64_t value = UINT64_MAX;

	try {
		value = GetMemoryUsage();
	} catch (...) {
		PrintException(std::current_exception());
	}

	callback(value, false);
}

void
CgroupMemoryWatch::OnInotifyError(std::exception_ptr error) noexcept
{
	PrintException(error);
}
