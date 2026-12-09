// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

/*
 * These tests run in a new user and mount namespace.
 */

#include "spawn/Mount.hxx"
#include "spawn/VfsBuilder.hxx"
#include "system/Error.hxx"
#include "system/linux/Mount.hxx"
#include "io/FileAt.hxx"
#include "io/Open.hxx"
#include "io/UniqueFileDescriptor.hxx"
#include "util/PrintException.hxx"

#include <gtest/gtest.h>

#include <cstdio>
#include <cstring>
#include <string_view>

#include <fcntl.h>
#include <sched.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

using std::string_view_literals::operator""sv;

#define CHECK(c) do { \
	if (!(c)) { \
		fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); \
		return 1; \
	} \
} while (false)

static void
WriteFile(FileAt file, std::string_view value)
{
	auto fd = OpenWriteOnly(file, O_CREAT|O_TRUNC);
	if (fd.Write(std::as_bytes(std::span{value})) != (ssize_t)value.size())
		throw MakeErrno("Failed to write");
}

static std::string
ReadFile(FileAt file)
{
	auto fd = OpenReadOnly(file);
	char buffer[256];
	const auto nbytes = fd.Read(std::as_writable_bytes(std::span{buffer}));
	if (nbytes < 0)
		throw MakeErrno("Failed to read");
	return {buffer, (std::size_t)nbytes};
}

[[gnu::pure]]
static bool
Exists(FileAt file) noexcept
{
	return faccessat(file.directory.Get(), file.name, F_OK,
			 AT_SYMLINK_NOFOLLOW) == 0;
}

/**
 * Enter a new user and mount namespace.
 */
static bool
EnterNamespace()
{
	const uid_t uid = getuid();
	const gid_t gid = getgid();

	if (unshare(CLONE_NEWUSER|CLONE_NEWNS) < 0)
		return false;

	char buffer[64];
	WriteFile({FileDescriptor::Undefined(), "/proc/self/setgroups"}, "deny"sv);
	snprintf(buffer, sizeof(buffer), "0 %u 1", (unsigned)uid);
	WriteFile({FileDescriptor::Undefined(), "/proc/self/uid_map"}, buffer);
	snprintf(buffer, sizeof(buffer), "0 %u 1", (unsigned)gid);
	WriteFile({FileDescriptor::Undefined(), "/proc/self/gid_map"}, buffer);

	MountSetAttr({FileDescriptor::Undefined(), "/"},
		     AT_RECURSIVE|AT_SYMLINK_NOFOLLOW|AT_NO_AUTOMOUNT,
		     0, 0, MS_PRIVATE);
	return true;
}

static UniqueFileDescriptor
NewTmpfs()
{
	auto fs = FSOpen("tmpfs");
	FSConfig(fs, FSCONFIG_CMD_CREATE, nullptr, nullptr);
	return FSMount(fs, 0);
}

/**
 * A "host" root and a new (writable) root, both tmpfs.
 */
struct Roots {
	UniqueFileDescriptor host = NewTmpfs(), root = NewTmpfs();

	VfsBuilder vfs_builder{0, 0, 0711};

	Roots() {
		vfs_builder.AddWritableRoot(root);
	}

	void Apply(const Mount &src) {
		Mount m = src;
		IntrusiveForwardList<Mount> list;
		list.push_front(m);
		Mount::ApplyAll(list, vfs_builder, root, host);
	}
};

/**
 * Run the function in a child process in a new user and mount
 * namespace and check its exit status.
 */
template<typename F>
static void
RunInNamespace(F &&f)
{
	const pid_t pid = fork();
	ASSERT_GE(pid, 0);

	if (pid == 0) {
		int status;
		try {
			status = EnterNamespace() ? f() : 77;
		} catch (...) {
			PrintException(std::current_exception());
			status = 2;
		}

		_exit(status);
	}

	int status;
	ASSERT_EQ(waitpid(pid, &status, 0), pid);
	ASSERT_TRUE(WIFEXITED(status));

	if (WEXITSTATUS(status) == 77)
		GTEST_SKIP() << "Namespaces not available";

	EXPECT_EQ(WEXITSTATUS(status), 0);
}

[[gnu::pure]]
static int
GetErrno(const std::system_error &e) noexcept
{
	return e.code().category() == ErrnoCategory()
		? e.code().value()
		: 0;
}

TEST(Mount, HostSource)
{
	RunInNamespace([]{
		Roots roots;
		CHECK(mkdirat(roots.host.Get(), "p", 0755) == 0);
		WriteFile({roots.host, "p/file"}, "host"sv);

		/* "host:/p" and "/p" */
		roots.Apply(Mount{"p", "/target"});
		CHECK(ReadFile({roots.root, "target/file"}) == "host"sv);

		/* BIND_MOUNT_FILE "host:/p/file" */
		Mount m{"p/file", "/file"};
		m.type = Mount::Type::BIND_FILE;
		roots.Apply(m);
		CHECK(ReadFile({roots.root, "file"}) == "host"sv);

		return 0;
	});
}

TEST(Mount, ContainerSource)
{
	RunInNamespace([]{
		Roots roots;
		CHECK(mkdirat(roots.host.Get(), "p", 0755) == 0);
		WriteFile({roots.host, "p/file"}, "host"sv);
		CHECK(mkdirat(roots.root.Get(), "p", 0755) == 0);
		WriteFile({roots.root, "p/file"}, "container"sv);

		/* "container:/p" */
		roots.Apply(Mount{"/p", "/target"});
		CHECK(ReadFile({roots.root, "target/file"}) == "container"sv);

		/* BIND_MOUNT_FILE "container:/p/file" */
		Mount m{"/p/file", "/file"};
		m.type = Mount::Type::BIND_FILE;
		roots.Apply(m);
		CHECK(ReadFile({roots.root, "file"}) == "container"sv);

		return 0;
	});
}

/**
 * A "container:" source which exists only on the host must not be
 * resolved there.
 */
TEST(Mount, ContainerSourceNotOnHost)
{
	RunInNamespace([]{
		Roots roots;
		CHECK(mkdirat(roots.host.Get(), "p", 0755) == 0);
		WriteFile({roots.host, "p/file"}, "host"sv);

		try {
			roots.Apply(Mount{"/p", "/target"});
			return 1;
		} catch (const std::system_error &e) {
			CHECK(GetErrno(e) == ENOENT);
		}

		CHECK(!Exists({roots.root, "target/file"}));

		Mount m{"/p/file", "/file"};
		m.type = Mount::Type::BIND_FILE;

		try {
			roots.Apply(m);
			return 1;
		} catch (const std::system_error &e) {
			CHECK(GetErrno(e) == ENOENT);
		}

		CHECK(!Exists({roots.root, "file"}));

		/* optional: silently ignored */
		Mount o{"/p", "/optional"};
		o.optional = true;
		roots.Apply(o);
		CHECK(!Exists({roots.root, "optional"}));

		return 0;
	});
}
