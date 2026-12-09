// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "Mount.hxx"
#include "MakeId.hxx"
#include "TmpfsCreate.hxx"
#include "VfsBuilder.hxx"
#include "lib/fmt/RuntimeError.hxx"
#include "lib/fmt/SystemError.hxx"
#include "lib/fmt/ToBuffer.hxx"
#include "system/linux/Mount.hxx"
#include "system/linux/openat2.h"
#include "io/FileAt.hxx"
#include "io/FileName.hxx"
#include "io/NoSymlinks.hxx"
#include "io/Open.hxx"
#include "io/UniqueFileDescriptor.hxx"
#include "util/SpanCast.hxx"
#include "util/StringAPI.hxx"
#include "util/StringCompare.hxx"
#include "AllocatorPtr.hxx"

#if TRANSLATION_ENABLE_EXPAND
#include "pexpand.hxx"
#endif

#include <fmt/format.h>

#include <fcntl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <time.h> // for time()

using std::string_view_literals::operator""sv;

static std::pair<std::string_view, const char *>
SplitPath(const char *path) noexcept
{
	const char *slash = strrchr(path, '/');
	if (slash == nullptr)
		return {{}, path};

	return {{path, slash}, slash + 1};
}

inline
Mount::Mount(AllocatorPtr alloc, const Mount &src) noexcept
	:source(alloc.CheckDup(src.source)),
	 target(alloc.Dup(src.target)),
	 type(src.type),
#if TRANSLATION_ENABLE_EXPAND
	 expand_source(src.expand_source),
#endif
	 writable(src.writable),
	 exec(src.exec),
	 optional(src.optional) {}

IntrusiveForwardList<Mount>
Mount::CloneAll(AllocatorPtr alloc, const IntrusiveForwardList<Mount> &src) noexcept
{
	IntrusiveForwardList<Mount> dest;
	auto pos = dest.before_begin();

	for (const auto &i : src)
		pos = dest.insert_after(pos, *alloc.New<Mount>(alloc, i));

	return dest;
}

bool
Mount::IsSourcePath(const char *path) const noexcept
{
	assert(path != nullptr);
	assert(*path == '/');
	assert(source != nullptr);

	/* skip the leading slash which is also skipped in source */
	++path;

	return StringIsEqual(source, path);
}

const char *
Mount::IsInSourcePath(const char *path) const noexcept
{
	assert(path != nullptr);
	assert(*path == '/');
	assert(source != nullptr);

	/* skip the leading slash which is also skipped in source */
	++path;

	const char *rest = StringAfterPrefix(path, source);
	if (rest != nullptr && (*rest != '/' && *rest != '\0'))
		rest = nullptr;

	return rest;
}

#if TRANSLATION_ENABLE_EXPAND

void
Mount::Expand(AllocatorPtr alloc, const MatchData &match_data)
{
	if (expand_source) {
		expand_source = false;

		source = expand_string_unescaped(alloc, source, match_data);
	}
}

void
Mount::ExpandAll(AllocatorPtr alloc,
		 IntrusiveForwardList<Mount> &list,
		 const MatchData &match_data)
{
	for (auto &i : list)
		i.Expand(alloc, match_data);
}

#endif

/**
 * Determine where to look up the bind mount source: a path with a
 * leading slash is in the new root, all others in the old root.
 */
static constexpr FileAt
GetBindMountSource(const char *source, FileDescriptor root_fd,
		   FileDescriptor old_root_fd) noexcept
{
	return *source == '/'
		? FileAt{root_fd, source + 1}
		: FileAt{old_root_fd, source};
}

inline void
Mount::ApplyBindMount(VfsBuilder &vfs_builder, FileDescriptor root_fd,
		      FileDescriptor old_root_fd) const
{
	UniqueFileDescriptor ufd;
	FileAt source_at{source_fd, ""};

	if (!source_fd.IsDefined()) {
		const auto fd = TryOpenDirectoryPathNoSymlinks(GetBindMountSource(source, root_fd, old_root_fd));
		if (!fd.IsDefined()) {
			const int e = errno;
			if (optional && e == ENOENT)
				/* the source directory doesn't exist,
				   but this is optional, so just
				   ignore it */
				return;

			throw FmtErrno(e, "Failed to oepn {:?}"sv, source);
		}

		source_at.directory = ufd = OpenTree({fd, ""}, AT_EMPTY_PATH|OPEN_TREE_CLONE);
	}

	vfs_builder.Add(target);

	uint_least64_t attr_set = MS_NOSUID|MS_NODEV, attr_clr = 0;
	if (writable)
		attr_clr |= MS_RDONLY;
	else
		attr_set |= MS_RDONLY;
	if (exec)
		attr_clr |= MS_NOEXEC;
	else
		attr_set |= MS_NOEXEC;

	MountSetAttr(source_at,
		     AT_EMPTY_PATH,
		     attr_set, attr_clr);

	MoveMount(source_at,
		  {root_fd, target + 1},
		  MOVE_MOUNT_F_EMPTY_PATH);
}

inline void
Mount::ApplyBindMountFile(VfsBuilder &vfs_builder, FileDescriptor root_fd,
			  FileDescriptor old_root_fd) const
{
	UniqueFileDescriptor ufd;
	FileAt source_at{source_fd, ""};

	if (!source_fd.IsDefined()) {
		const auto fd = TryOpenPathNoSymlinks(GetBindMountSource(source, root_fd, old_root_fd));
		if (!fd.IsDefined()) {
			const int e = errno;
			if (optional && e == ENOENT)
				/* the source file doesn't exist,
				   but this is optional, so just
				   ignore it */
				return;

			throw FmtErrno(e, "Failed to oepn {:?}"sv, source);
		}

		source_at.directory = ufd = OpenTree({fd, ""}, AT_EMPTY_PATH|OPEN_TREE_CLONE);
	}

	if (struct statx st;
	    statx(root_fd.Get(), target + 1, AT_SYMLINK_NOFOLLOW|AT_STATX_DONT_SYNC,
		  STATX_TYPE, &st) == 0) {
		/* target exists already */
		if (!S_ISREG(st.stx_mode))
			throw FmtRuntimeError("Not a regular file: {:?}"sv,
					      target);
	} else if (const int e = errno; e != ENOENT) {
		throw FmtErrno(e, "Failed to stat {:?}"sv, target);
	} else {
		/* target does not exist: first ensure that its parent
		   directory exists, then create an empty target */
		const auto [target_directory, target_filename] = SplitPath(target);
		const auto target_directory_fd = vfs_builder.MakeDirectory(target_directory);

		UniqueFileDescriptor fd;
		if (!fd.Open({target_directory_fd, target_filename}, O_CREAT|O_EXCL|O_WRONLY|O_NOFOLLOW, 0666))
			throw FmtErrno("Failed to create {:?}"sv, target);
	}

	uint_least64_t attr_set = MS_NOSUID|MS_NODEV|MS_RDONLY, attr_clr = 0;
	if (exec)
		attr_clr |= MS_NOEXEC;
	else
		attr_set |= MS_NOEXEC;

	MountSetAttr(source_at,
		     AT_EMPTY_PATH,
		     attr_set, attr_clr);

	MoveMount(source_at,
		  {root_fd, target + 1},
		  MOVE_MOUNT_F_EMPTY_PATH);
}

inline void
Mount::ApplyTmpfs(VfsBuilder &vfs_builder, FileDescriptor root_fd) const
{
	vfs_builder.Add(target);

	int flags = MS_NOSUID|MS_NODEV;
	if (!exec)
		flags |= MS_NOEXEC;

	auto fs = FSOpen("tmpfs");
	FSConfig(fs, FSCONFIG_SET_STRING, "size", "16M");
	FSConfig(fs, FSCONFIG_SET_STRING, "nr_inodes", "256");
	FSConfig(fs, FSCONFIG_SET_STRING, "mode", FmtBuffer<8>("{:o}", vfs_builder.GetDirMode()));

	if (writable) {
		FSConfig(fs, FSCONFIG_SET_STRING, "uid",
			 fmt::format_int(vfs_builder.uid).c_str());
		FSConfig(fs, FSCONFIG_SET_STRING, "gid",
			 fmt::format_int(vfs_builder.gid).c_str());
	}

	FSConfig(fs, FSCONFIG_CMD_CREATE, nullptr, nullptr);

	const auto mount_fd = FSMount(fs, flags);

	MoveMount({mount_fd, ""},
		  {root_fd, target + 1},
		  MOVE_MOUNT_F_EMPTY_PATH);

	vfs_builder.MakeWritable(mount_fd);

	if (!writable)
		vfs_builder.ScheduleRemount(MS_RDONLY, 0);
}

inline void
Mount::ApplyNamedTmpfs(VfsBuilder &vfs_builder, FileDescriptor root_fd) const
{
	vfs_builder.Add(target);

	/* if we didn't get a "source_fd", create a new tmpfs (which
	   will not be shared with anybody, just a fallback) */
	UniqueFileDescriptor created_fd;
	FileDescriptor mount_fd = source_fd;
	if (!mount_fd.IsDefined()) {
		created_fd = CreateTmpfs(exec);
		mount_fd = created_fd;
	}

	MoveMount({mount_fd, ""},
		  {root_fd, target + 1},
		  MOVE_MOUNT_F_EMPTY_PATH);

	vfs_builder.MakeWritable(mount_fd);

	if (!writable)
		vfs_builder.ScheduleRemount(MS_RDONLY, 0);
}

static UniqueFileDescriptor
WriteToTempFile(FileDescriptor root_fd, std::span<const std::byte> contents)
{
	unsigned long n = time(nullptr);

	while (true) {
		char buffer[64];
		sprintf(buffer, "tmp/%lx", n);

		UniqueFileDescriptor fd;
		if (fd.Open({root_fd, buffer}, O_CREAT|O_EXCL|O_WRONLY|O_NOFOLLOW, 0644)) {
			if (fd.Write(contents) < 0)
				throw MakeErrno("Failed to write");

			return fd;
		}

		switch (const int e = errno) {
		case EEXIST:
			/* try again with new name */
			++n;
			continue;

		default:
			throw MakeErrno(e, "Failed to create file");
		}
	}
}

[[gnu::pure]]
static bool
PathExists(FileAt file) noexcept
{
	struct statx st;
	return statx(file.directory.Get(), file.name, AT_SYMLINK_NOFOLLOW|AT_STATX_DONT_SYNC,
		     STATX_TYPE, &st) == 0;
}

inline void
Mount::ApplyWriteFile(VfsBuilder &vfs_builder, FileDescriptor root_fd) const
{
	assert(type == Type::WRITE_FILE);
	assert(source != nullptr);
	assert(target != nullptr);

	const auto contents = AsBytes(std::string_view{source});

	const auto [target_directory, target_filename] = SplitPath(target);
	if (const auto target_directory_fd = vfs_builder.MakeOptionalDirectory(target_directory);
	    target_directory_fd.IsDefined()) {
		/* inside a tmpfs: create the file here */
		auto fd = OpenWriteOnly({target_directory_fd, target_filename}, O_CREAT|O_TRUNC|O_NOFOLLOW);

		if (fd.Write(contents) < 0)
			throw MakeErrno("Failed to write");
	} else {
		/* inside a read-only mount: create the file in /tmp
		   and bind-mount it over the existing (read-only)
		   file */

		if (optional && !PathExists({root_fd, target + 1}))
			return;

		const auto fd = OpenTree({WriteToTempFile(root_fd, contents), ""},
					 AT_EMPTY_PATH|OPEN_TREE_CLONE);

		constexpr uint_least64_t attr_set = MS_NOSUID|MS_NODEV|MS_RDONLY|MS_NOEXEC;
		MountSetAttr({fd, ""}, AT_EMPTY_PATH, attr_set, 0);
		MoveMount({fd, ""}, {root_fd, target + 1}, MOVE_MOUNT_F_EMPTY_PATH);
	}
}

inline void
Mount::ApplySymlink(VfsBuilder &vfs_builder) const
{
	assert(type == Type::SYMLINK);
	assert(source != nullptr);
	assert(target != nullptr);

	const auto [target_directory, target_filename] = SplitPath(target);
	const auto target_directory_fd = vfs_builder.MakeDirectory(target_directory);

	if (symlinkat(source, target_directory_fd.Get(), target_filename) < 0)
		throw FmtErrno("Failed to create symlink {:?}", target);
}

inline void
Mount::Apply(VfsBuilder &vfs_builder, FileDescriptor root_fd, FileDescriptor old_root_fd) const
{
	assert(IsCanonicalAbsolutePath(target));

	switch (type) {
	case Type::BIND:
		ApplyBindMount(vfs_builder, root_fd, old_root_fd);
		break;

	case Type::BIND_FILE:
		ApplyBindMountFile(vfs_builder, root_fd, old_root_fd);
		break;

	case Type::TMPFS:
		ApplyTmpfs(vfs_builder, root_fd);
		break;

	case Type::NAMED_TMPFS:
		ApplyNamedTmpfs(vfs_builder, root_fd);
		break;

	case Type::WRITE_FILE:
		ApplyWriteFile(vfs_builder, root_fd);
		break;

	case Type::SYMLINK:
		ApplySymlink(vfs_builder);
		break;
	}
}

void
Mount::ApplyAll(const IntrusiveForwardList<Mount> &m,
		VfsBuilder &vfs_builder, FileDescriptor root_fd,
		FileDescriptor old_root_fd)
{
	for (const auto &i : m)
		i.Apply(vfs_builder, root_fd, old_root_fd);
}

void
Mount::MakeId(StringBuilder &b) const
{
	switch (type) {
	case Type::BIND:
		AppendString(b, ";m"sv);
		break;

	case Type::BIND_FILE:
		AppendString(b, ";f"sv);
		break;

	case Type::TMPFS:
		AppendValue(b, ";t:"sv, target);
		AppendOptional(b, 'w', writable);
		AppendOptional(b, 'x', exec);
		return;

	case Type::NAMED_TMPFS:
		AppendValue(b, ";nt:"sv, source);
		AppendValue(b, ">"sv, target);
		AppendOptional(b, 'w', writable);
		AppendOptional(b, 'x', exec);
		return;

	case Type::WRITE_FILE:
		AppendValue(b, ";wf:"sv, target);
		AppendValue(b, "="sv, source);
		b.Append(';');
		return;

	case Type::SYMLINK:
		AppendValue(b, ";sy:"sv, target);
		AppendValue(b, ">"sv, source);
		b.Append(';');
		return;
	}

	AppendOptional(b, 'w', writable);
	AppendOptional(b, 'x', exec);

	AppendValue(b, ":"sv, source);
	AppendValue(b, ">"sv, target);
}

void
Mount::MakeIdAll(StringBuilder &b, const IntrusiveForwardList<Mount> &m)
{
	for (const auto &i : m)
		i.MakeId(b);
}
