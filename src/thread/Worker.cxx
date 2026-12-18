// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "Worker.hxx"
#include "Queue.hxx"
#include "Job.hxx"
#include "Name.hxx"
#include "system/Error.hxx"
#include "util/ByteSizes.hxx"
#include "util/ScopeExit.hxx"

inline void
ThreadWorker::Run() noexcept
{
	ThreadJob *job;
	while ((job = queue.Wait()) != nullptr) {
		job->Run();
		queue.Done(*job);
	}
}

void *
ThreadWorker::Run(void *ctx) noexcept
{
	/* reduce glibc's thread cancellation overhead */
	pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, nullptr);

	SetThreadName("worker");

	auto &w = *static_cast<ThreadWorker *>(ctx);
	w.Run();

	return nullptr;
}

ThreadWorker::ThreadWorker(ThreadQueue &_queue)
	:queue(_queue)
{
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	AtScopeExit(&attr) { pthread_attr_destroy(&attr); };

	/* 64 kB stack ought to be enough */
	pthread_attr_setstacksize(&attr, std::max<std::size_t>(64_KiB, PTHREAD_STACK_MIN));

	int error = pthread_create(&thread, &attr, Run, this);
	if (error != 0)
		throw MakeErrno(error, "Failed to create worker thread");
}
