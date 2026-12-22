// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "CgroupKill.hxx"
#include "CgroupState.hxx"
#include "system/Error.hxx"
#include "io/BufferedReader.hxx"
#include "io/FdReader.hxx"
#include "io/FileAt.hxx"
#include "io/Open.hxx"
#include "io/SmallTextFile.hxx"
#include "io/UniqueFileDescriptor.hxx"
#include "io/linux/ProcPath.hxx"
#include "util/NumberParser.hxx"
#include "util/SpanCast.hxx"

#include <array>
#include <span>

#include <assert.h>
#include <fcntl.h>
#include <signal.h>

using std::string_view_literals::operator""sv;

static UniqueFileDescriptor
OpenUnifiedCgroup(const CgroupState &state, const char *name)
{
	assert(state.IsEnabled());

	return OpenPath({state.group_fd, name});
}

static UniqueFileDescriptor
OpenUnifiedCgroup(const CgroupState &state, const char *name,
		  const char *session)
{
	return session != nullptr
		? OpenPath({OpenUnifiedCgroup(state, name), session})
		: OpenUnifiedCgroup(state, name);
}

static bool
IsPopulated(FileDescriptor fd) noexcept
try {
	return WithSmallTextFile<4096>(fd, [](std::string_view contents){
		return contents.find("populated 0"sv) == contents.npos;
	});
} catch (...) {
	return false;
}

static UniqueFileDescriptor
OpenCgroupKill(const CgroupState &state, FileDescriptor cgroup_fd)
{
	UniqueFileDescriptor fd;

	if (state.cgroup_kill)
		(void)fd.Open({cgroup_fd, "cgroup.kill"}, O_WRONLY);

	return fd;
}

inline
CgroupKill::CgroupKill(EventLoop &event_loop,
		       const CgroupState &state,
		       FileDescriptor cgroup_fd,
		       CgroupKillHandler &_handler)
	:handler(_handler),
	 inotify_event(event_loop, *this),
	 cgroup_events_fd(OpenReadOnly({cgroup_fd, "cgroup.events"})),
	 cgroup_procs_fd(OpenReadOnly({cgroup_fd, "cgroup.procs"})),
	 cgroup_kill_fd(OpenCgroupKill(state, cgroup_fd)),
	 send_term_event(event_loop, BIND_THIS_METHOD(OnSendTerm)),
	 send_kill_event(event_loop, BIND_THIS_METHOD(OnSendKill)),
	 timeout_event(event_loop, BIND_THIS_METHOD(OnTimeout))
{
	// TODO: initialize inotify only if cgroup is populated currently
	inotify_event.AddModifyWatch(ProcFdPath(OpenPath({cgroup_fd, "cgroup.events"})));

	send_term_event.Schedule();
}

CgroupKill::CgroupKill(EventLoop &event_loop, const CgroupState &state,
		       const char *name, const char *session,
		       CgroupKillHandler &_handler)
	:CgroupKill(event_loop, state,
		    OpenUnifiedCgroup(state, name, session),
		    _handler)
{
}

bool
CgroupKill::CheckPopulated() noexcept
{
	if (IsPopulated(cgroup_events_fd))
		return true;

	Disable();
	handler.OnCgroupKill();
	return false;
}

void
CgroupKill::OnInotify(int, unsigned, const char *)
{
	CheckPopulated();
}

void
CgroupKill::OnInotifyError(std::exception_ptr error) noexcept
{
	handler.OnCgroupKillError(std::move(error));
}

static void
KillCgroup(FileDescriptor cgroup_procs_fd, int sig)
{
	(void)cgroup_procs_fd.Rewind();

	FdReader r{cgroup_procs_fd};
	BufferedReader br{r};

	bool found = false;

	while (true) {
		const std::string_view line = br.ReadLineView();
		if (line.data() == nullptr)
			break;

		if (line.empty())
			continue;

		/* 0 means the process is not visible in our PID
		   namespace (or is already gone), but kill(0)
		   would signal our own process group */
		if (auto pid = ParseInteger<pid_t>(line); pid && *pid > 0) {
			found = true;

			// TODO: check for kill() failures?
			kill(*pid, sig);
		}
	}

	if (!found)
		throw std::runtime_error("Populated cgroup has no tasks");
}

void
CgroupKill::OnSendTerm() noexcept
{
	if (!CheckPopulated())
		return;

	try {
		KillCgroup(cgroup_procs_fd, SIGTERM);
	} catch (...) {
		Disable();
		handler.OnCgroupKillError(std::current_exception());
		return;
	}

	send_kill_event.Schedule(std::chrono::seconds(10));
}

void
CgroupKill::OnSendKill() noexcept
{
	if (!CheckPopulated())
		return;

	try {
		if (cgroup_kill_fd.IsDefined() &&
		    cgroup_kill_fd.Write(AsBytes("1"sv)) == 1)
			return;

		KillCgroup(cgroup_procs_fd, SIGKILL);
	} catch (...) {
		Disable();
		handler.OnCgroupKillError(std::current_exception());
		return;
	}

	timeout_event.Schedule(std::chrono::seconds(10));
}

void
CgroupKill::OnTimeout() noexcept
{
	if (!CheckPopulated())
		return;

	Disable();
	handler.OnCgroupKillError(std::make_exception_ptr(std::runtime_error("cgroup did not exit after SIGKILL")));
}
