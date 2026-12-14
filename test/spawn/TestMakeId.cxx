// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "spawn/ChildOptions.hxx"
#include "spawn/Mount.hxx"
#include "util/StringBuilder.hxx"

#include <gtest/gtest.h>

#include <string>

template<typename T>
static std::string
MakeId(const T &t)
{
	char buffer[4096];
	StringBuilder b{buffer};
	t.MakeId(b);
	return {buffer, b.GetTail()};
}

static std::string
MakeId(std::initializer_list<Mount> mounts)
{
	/* the list is not modified; note that push_front() reverses
	   the order */
	IntrusiveForwardList<Mount> list;
	for (const auto &i : mounts)
		list.push_front(const_cast<Mount &>(i));

	char buffer[4096];
	StringBuilder b{buffer};
	Mount::MakeIdAll(b, list);
	return {buffer, b.GetTail()};
}

static Mount
MakeSymlink(const char *target, const char *link) noexcept
{
	Mount m{target, link};
	m.type = Mount::Type::SYMLINK;
	return m;
}

TEST(MakeId, Mount)
{
	EXPECT_NE(MakeId({Mount{"a>/b", "/c"}}),
		  MakeId({Mount{"a", "/b>/c"}}));

	EXPECT_NE(MakeId({Mount{"a>/b;m:c", "/d"}}),
		  MakeId({Mount{"c", "/d"}, Mount{"a", "/b"}}));

	EXPECT_NE(MakeId({Mount{Mount::WriteFile{}, "/a=b", "c"}}),
		  MakeId({Mount{Mount::WriteFile{}, "/a", "b=c"}}));

	EXPECT_NE(MakeId({MakeSymlink("c", "/a>b")}),
		  MakeId({MakeSymlink("b>c", "/a")}));

	EXPECT_NE(MakeId({Mount{Mount::Tmpfs{}, "/aw", false}}),
		  MakeId({Mount{Mount::Tmpfs{}, "/a", true}}));
}

TEST(MakeId, MountNamespace)
{
	MountNamespaceOptions a, b;
	a.pivot_root = "/x;rt";
	b.pivot_root = "/x";
	b.mount_root_tmpfs = true;
	EXPECT_NE(MakeId(a), MakeId(b));

	MountNamespaceOptions c, d;
	c.mount_tmp_tmpfs = "size=1M;tte";
	d.mount_tmp_tmpfs = "size=1M";
	d.mount_tmp_tmpfs_exec = true;
	EXPECT_NE(MakeId(c), MakeId(d));
}

TEST(MakeId, ChildOptions)
{
	ChildOptions a, b;
	a.ns.hostname = "h;uid5";
	b.ns.hostname = "h";
	b.uid_gid.effective_uid = 5;
	EXPECT_NE(MakeId(a), MakeId(b));

	ChildOptions c, d;
	c.cgroup.name = "x;uns";
	d.cgroup.name = "x";
	d.ns.user.create = true;
	EXPECT_NE(MakeId(c), MakeId(d));
}
