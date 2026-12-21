// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "stock/MultiStock.hxx"
#include "stock/Class.hxx"
#include "stock/Options.hxx"
#include "event/Loop.hxx"

#include <gtest/gtest.h>

#include <forward_list>
#include <functional>
#include <list>
#include <memory>

namespace {

struct Partition;

struct MyStockItem final : StockItem {
	const StockRequest request;

	explicit MyStockItem(CreateStockItem c, StockRequest _request) noexcept
		:StockItem(c), request(std::move(_request)) {}

	~MyStockItem() noexcept override;

	/* virtual methods from class StockItem */
	bool Borrow() noexcept override {
		return true;
	}

	bool Release() noexcept override {
		return true;
	}
};

struct MyInnerStockItem final : StockItem {
	StockItem &outer_item;

	bool stopping = false;

	MyInnerStockItem(CreateStockItem c, StockItem &_outer_item) noexcept
		:StockItem(c), outer_item(_outer_item) {}

	/* virtual methods from class StockItem */
	bool Borrow() noexcept override {
		return true;
	}

	bool Release() noexcept override {
		unclean = std::exchange(stopping, false);
		return true;
	}
};

class MyStockClass final : public StockClass, public MultiStockClass {
	class DeferredRequest final : Cancellable {
		Partition &partition;

		CreateStockItem c;
		StockRequest request;
		StockGetHandler &handler;

		DeferEvent defer_event;

	public:
		DeferredRequest(Partition &_partition,
				CreateStockItem _c, StockRequest _request,
				StockGetHandler &_handler,
				CancellablePointer &cancel_ptr) noexcept;

	private:
		void OnDeferred() noexcept;
		void Cancel() noexcept override;
	};

	class NeverRequest final : Cancellable {
		StockRequest request;

	public:
		NeverRequest(StockRequest _request, CancellablePointer &cancel_ptr) noexcept
			:request(std::move(_request))
		{
			cancel_ptr = *this;
		}

	private:
		void Cancel() noexcept override {
			delete this;
		}
	};

public:
	/* virtual methods from class StockClass */
	void Create(CreateStockItem c, StockRequest request,
		    StockGetHandler &handler,
		    CancellablePointer &cancel_ptr) override;

	bool ShouldContinueOnCancel(const void *request) const noexcept override;

	/* virtual methods from class MultiStockClass */
	StockItem *Create(CreateStockItem c, StockItem &outer_item) override {
		return new MyInnerStockItem(c, outer_item);
	}
};

struct Instance {
	EventLoop event_loop;

	DeferEvent break_event{event_loop, BIND_THIS_METHOD(OnBreakEvent)};

	MyStockClass stock_class;
	MultiStock multi_stock;

	explicit Instance(unsigned limit=1) noexcept
		:multi_stock(event_loop, stock_class,
			     {.limit = limit, .clear_interval = std::chrono::minutes{10}},
			     stock_class) {}

	void RunSome() noexcept {
		break_event.ScheduleIdle();
		event_loop.Run();
	}

private:
	void OnBreakEvent() noexcept {
		event_loop.Break();
	}
};

struct MyLease;

struct Partition {
	Instance &instance;
	const char *const key;

	std::size_t factory_created = 0, factory_failed = 0, factory_canceled = 0;
	std::size_t destroyed = 0;
	std::size_t total = 0, waiting = 0, ready = 0, failed = 0;

	std::list<MyLease> leases;

	/**
	 * This error will be produced by MyStockClass::Create().
	 */
	std::exception_ptr next_error;

	bool defer_create = false, never_create = false, should_continue_on_cancel = false;

	Partition(Instance &_instance, const char *_key) noexcept
		:instance(_instance), key(_key) {}

	MyLease &Get() noexcept;

	void Get(std::size_t n) noexcept {
		for (std::size_t i = 0; i < n; ++i)
			Get();
	}

	void PutReady(unsigned n=256) noexcept;
	void PutDirty(unsigned n) noexcept;
	void PutOuterDirty() noexcept;
};

struct MyLease final : public StockGetHandler {
	Partition &partition;

	CancellablePointer get_cancel_ptr;

	MyInnerStockItem *item = nullptr;
	std::exception_ptr error;

	PutAction put_action = PutAction::REUSE;

	explicit MyLease(Partition &_partition) noexcept
		:partition(_partition)
	{
		++partition.total;
		++partition.waiting;
	}

	~MyLease() noexcept {
		assert(partition.total > 0);

		if (get_cancel_ptr) {
			assert(partition.waiting > 0);
			--partition.waiting;

			get_cancel_ptr.Cancel();
		} else if (item != nullptr)
			Release();

		--partition.total;
	}

	MyLease(const MyLease &) = delete;
	MyLease &operator=(const MyLease &) = delete;

	void SetDirty() noexcept {
		put_action = PutAction::DESTROY;
	}

	void Release() noexcept {
		assert(item != nullptr);
		assert(partition.total > 0);
		assert(partition.ready > 0);

		--partition.ready;

		if (put_action == PutAction::DESTROY)
			item->outer_item.Fade();
		item->Put(put_action);
		item = nullptr;
	}

	/* virtual methods from class StockGetHandler */
	void OnStockItemReady(StockItem &_item) noexcept override {
		assert(item == nullptr);
		assert(!error);
		assert(partition.total > 0);
		assert(partition.waiting > 0);

		get_cancel_ptr = nullptr;
		item = (MyInnerStockItem *)&_item;
		++partition.ready;
		--partition.waiting;
	}

	void OnStockItemError(std::exception_ptr _error) noexcept override {
		assert(item == nullptr);
		assert(!error);
		assert(partition.total > 0);
		assert(partition.waiting > 0);

		get_cancel_ptr = nullptr;
		error = std::move(_error);
		--partition.waiting;
		++partition.failed;
	}
};

MyLease &
Partition::Get() noexcept
{
	leases.emplace_back(*this);
	auto &lease = leases.back();
	instance.multi_stock.Get(StockKey{key}, ToNopPointer(this), 2,
				 lease, lease.get_cancel_ptr);
	return lease;
}

void
Partition::PutReady(unsigned n) noexcept
{
	for (auto i = leases.begin(), end = leases.end(); n > 0 && i != end;) {
		if (i->item != nullptr) {
			i = leases.erase(i);
			--n;
		} else
			++i;
	}
}

void
Partition::PutDirty(unsigned n) noexcept
{
	for (auto i = leases.begin(); n > 0;) {
		assert(i != leases.end());

		if (i->item != nullptr) {
			i->SetDirty();
			i = leases.erase(i);
			--n;
		} else
			++i;
	}

	// unreachable
}

void
Partition::PutOuterDirty() noexcept
{
	assert(!leases.empty());

	auto &item = leases.front();
	auto &outer_item = item.item->outer_item;
	leases.pop_front();

	outer_item.InvokeBusyDisconnect();
}

MyStockClass::DeferredRequest::DeferredRequest(Partition &_partition,
					       CreateStockItem _c,
					       StockRequest _request,
					       StockGetHandler &_handler,
					       CancellablePointer &cancel_ptr) noexcept
	:partition(_partition), c(_c), request(std::move(_request)),
	 handler(_handler),
	 defer_event(partition.instance.event_loop, BIND_THIS_METHOD(OnDeferred))
{
	cancel_ptr = *this;
	defer_event.Schedule();
}

void
MyStockClass::DeferredRequest::OnDeferred() noexcept
{
	if (partition.next_error) {
		++partition.factory_failed;

		c.InvokeCreateError(handler, partition.next_error);
	} else {
		++partition.factory_created;

		auto *item = new MyStockItem(c, std::move(request));
		item->InvokeCreateSuccess(handler);
	}

	delete this;
}

void
MyStockClass::DeferredRequest::Cancel() noexcept
{
	++partition.factory_canceled;
	delete this;
}

void
MyStockClass::Create(CreateStockItem c,
		     StockRequest request,
		     StockGetHandler &handler,
		     CancellablePointer &cancel_ptr)
{
	auto &partition = *(Partition *)request.get();

	if (partition.defer_create) {
		new DeferredRequest(partition, c, std::move(request),
				    handler, cancel_ptr);
		return;
	}

	if (partition.never_create) {
		new NeverRequest(std::move(request), cancel_ptr);
		return;
	}

	if (partition.next_error) {
		++partition.factory_failed;

		c.InvokeCreateError(handler, partition.next_error);
	} else {
		++partition.factory_created;

		auto *item = new MyStockItem(c, std::move(request));
		item->InvokeCreateSuccess(handler);
	}
}

bool
MyStockClass::ShouldContinueOnCancel(const void *request) const noexcept
{
	auto &partition = *(const Partition *)request;
	return partition.should_continue_on_cancel;
}

MyStockItem::~MyStockItem() noexcept
{
	auto &partition = *(Partition *)request.get();
	++partition.destroyed;
}

} // anonymous namespace

TEST(MultiStock, Basic)
{
	Instance instance;

	Partition foo{instance, "foo"};

	// request item, wait for it to be delivered

	foo.Get();
	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 1);
	ASSERT_EQ(foo.waiting, 0);
	ASSERT_EQ(foo.ready, 1);
	ASSERT_EQ(foo.failed, 0);

	// request 3 more items (2 more than is allowed)

	foo.Get();
	foo.Get();
	foo.Get();

	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 4);
	ASSERT_EQ(foo.waiting, 2);
	ASSERT_EQ(foo.ready, 2);
	ASSERT_EQ(foo.failed, 0);

	// release the first item; 1 waiting item will be handled, 1 remains waiting

	foo.leases.pop_front();

	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 3);
	ASSERT_EQ(foo.waiting, 1);
	ASSERT_EQ(foo.ready, 2);
	ASSERT_EQ(foo.failed, 0);

	// mark the item dirty (cannot be reused, 1 still waiting)

	foo.PutDirty(1);
	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 2);
	ASSERT_EQ(foo.waiting, 1);
	ASSERT_EQ(foo.ready, 1);
	ASSERT_EQ(foo.failed, 0);

	// release all other leases; a new item will be created

	foo.PutReady();

	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 2);
	ASSERT_EQ(foo.destroyed, 1);
	ASSERT_EQ(foo.total, 1);
	ASSERT_EQ(foo.waiting, 0);
	ASSERT_EQ(foo.ready, 1);
	ASSERT_EQ(foo.failed, 0);
}

TEST(MultiStock, GetTooMany)
{
	Instance instance;

	Partition foo{instance, "foo"};

	/* request one more than allowed; this used to trigger an
	   assertion failure */
	foo.Get(3);

	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 3);
	ASSERT_EQ(foo.waiting, 1);
	ASSERT_EQ(foo.ready, 2);
	ASSERT_EQ(foo.failed, 0);

	foo.PutDirty(2);

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 1);
	ASSERT_EQ(foo.total, 1);
	ASSERT_EQ(foo.waiting, 1);
	ASSERT_EQ(foo.ready, 0);
	ASSERT_EQ(foo.failed, 0);

	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 2);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 1);
	ASSERT_EQ(foo.total, 1);
	ASSERT_EQ(foo.waiting, 0);
	ASSERT_EQ(foo.ready, 1);
	ASSERT_EQ(foo.failed, 0);
}

TEST(MultiStock, DeferredCancel)
{
	Instance instance;

	Partition foo{instance, "foo"};
	foo.defer_create = true;

	foo.Get(16);

	ASSERT_EQ(foo.total, 16);
	ASSERT_EQ(foo.waiting, 16);
	ASSERT_EQ(foo.ready, 0);
	ASSERT_EQ(foo.failed, 0);

	foo.leases.clear();
	instance.RunSome();

	ASSERT_EQ(foo.total, 0);
	ASSERT_EQ(foo.waiting, 0);
	ASSERT_EQ(foo.ready, 0);
	ASSERT_EQ(foo.failed, 0);
}

TEST(MultiStock, DeferredWaitingCancel)
{
	Instance instance;

	Partition foo{instance, "foo"};
	foo.defer_create = true;

	foo.Get(16);

	ASSERT_EQ(foo.total, 16);
	ASSERT_EQ(foo.waiting, 16);
	ASSERT_EQ(foo.ready, 0);
	ASSERT_EQ(foo.failed, 0);

	instance.RunSome();

	ASSERT_EQ(foo.total, 16);
	ASSERT_EQ(foo.waiting, 14);
	ASSERT_EQ(foo.ready, 2);
	ASSERT_EQ(foo.failed, 0);

	foo.leases.clear();
	instance.RunSome();

	ASSERT_EQ(foo.total, 0);
	ASSERT_EQ(foo.waiting, 0);
	ASSERT_EQ(foo.ready, 0);
	ASSERT_EQ(foo.failed, 0);
}

TEST(MultiStock, Error)
{
	Instance instance;

	Partition foo{instance, "foo"};
	foo.next_error = std::make_exception_ptr(std::runtime_error{"Error"});

	foo.Get(16);

	ASSERT_EQ(foo.factory_created, 0);
	ASSERT_EQ(foo.factory_failed, 16);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 16);
	ASSERT_EQ(foo.waiting, 0);
	ASSERT_EQ(foo.ready, 0);
	ASSERT_EQ(foo.failed, 16);
}

TEST(MultiStock, DeferredError)
{
	Instance instance;

	Partition foo{instance, "foo"};
	foo.defer_create = true;
	foo.next_error = std::make_exception_ptr(std::runtime_error{"Error"});

	foo.Get(16);

	ASSERT_EQ(foo.factory_created, 0);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 16);
	ASSERT_EQ(foo.waiting, 16);
	ASSERT_EQ(foo.ready, 0);
	ASSERT_EQ(foo.failed, 0);

	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 0);
	ASSERT_EQ(foo.factory_failed, 1);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 16);
	ASSERT_EQ(foo.waiting, 0);
	ASSERT_EQ(foo.ready, 0);
	ASSERT_EQ(foo.failed, 16);
}

TEST(MultiStock, CreateTwo)
{
	Instance instance{2};

	Partition foo{instance, "foo"};
	foo.defer_create = true;

	foo.Get(16);

	ASSERT_EQ(foo.factory_created, 0);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 16);
	ASSERT_EQ(foo.waiting, 16);
	ASSERT_EQ(foo.ready, 0);
	ASSERT_EQ(foo.failed, 0);

	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 2);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 16);
	ASSERT_EQ(foo.waiting, 12);
	ASSERT_EQ(foo.ready, 4);
	ASSERT_EQ(foo.failed, 0);

	foo.PutReady(1);
	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 2);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 15);
	ASSERT_EQ(foo.waiting, 11);
	ASSERT_EQ(foo.ready, 4);
	ASSERT_EQ(foo.failed, 0);

	foo.PutReady(4);
	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 2);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 11);
	ASSERT_EQ(foo.waiting, 7);
	ASSERT_EQ(foo.ready, 4);
	ASSERT_EQ(foo.failed, 0);

	foo.PutReady(4);
	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 2);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 7);
	ASSERT_EQ(foo.waiting, 3);
	ASSERT_EQ(foo.ready, 4);
	ASSERT_EQ(foo.failed, 0);

	foo.PutDirty(1);
	foo.PutReady(1);
	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 3);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 1);
	ASSERT_EQ(foo.total, 5);
	ASSERT_EQ(foo.waiting, 1);
	ASSERT_EQ(foo.ready, 4);
	ASSERT_EQ(foo.failed, 0);

	/* release all leases; one waiting request remains, but there
	   are two items; the MultiStock will assign one of them to
	   the waiting request, and will delete the other one */

	foo.PutReady();
	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 3);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 1);
	ASSERT_EQ(foo.total, 1);
	ASSERT_EQ(foo.waiting, 0);
	ASSERT_EQ(foo.ready, 1);
	ASSERT_EQ(foo.failed, 0);
}

TEST(MultiStock, FadeBusy)
{
	Instance instance;

	Partition foo{instance, "foo"};

	/* request one more than allowed */
	foo.Get(3);

	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 3);
	ASSERT_EQ(foo.waiting, 1);
	ASSERT_EQ(foo.ready, 2);
	ASSERT_EQ(foo.failed, 0);

	/* enable "fade"; this means no change right now, because no
	   item is removed */
	instance.multi_stock.FadeAll();
	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 3);
	ASSERT_EQ(foo.waiting, 1);
	ASSERT_EQ(foo.ready, 2);
	ASSERT_EQ(foo.failed, 0);

	/* release one; the waiting client won't be handled because
	   the one item is in "fade" mode */
	foo.PutReady(1);
	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 2);
	ASSERT_EQ(foo.waiting, 1);
	ASSERT_EQ(foo.ready, 1);
	ASSERT_EQ(foo.failed, 0);

	/* release the last one; now the existing item will be
	   destroyed and a new one is created */
	foo.PutReady(1);
	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 2);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 1);
	ASSERT_EQ(foo.total, 1);
	ASSERT_EQ(foo.waiting, 0);
	ASSERT_EQ(foo.ready, 1);
	ASSERT_EQ(foo.failed, 0);
}

TEST(MultiStock, FadeIdle)
{
	Instance instance;

	Partition foo{instance, "foo"};

	/* create one */
	foo.Get(1);
	instance.RunSome();
	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 1);
	ASSERT_EQ(foo.waiting, 0);
	ASSERT_EQ(foo.ready, 1);
	ASSERT_EQ(foo.failed, 0);

	/* release it; it will remain idle */
	foo.PutReady(1);
	instance.RunSome();
	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 0);
	ASSERT_EQ(foo.waiting, 0);
	ASSERT_EQ(foo.ready, 0);
	ASSERT_EQ(foo.failed, 0);

	/* fade it; the one idle item is destroyed now */
	instance.multi_stock.FadeAll();
	instance.RunSome();
	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 1);
	ASSERT_EQ(foo.total, 0);
	ASSERT_EQ(foo.waiting, 0);
	ASSERT_EQ(foo.ready, 0);
	ASSERT_EQ(foo.failed, 0);

	/* request a new item */
	foo.Get(1);
	instance.RunSome();
	ASSERT_EQ(foo.factory_created, 2);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 1);
	ASSERT_EQ(foo.total, 1);
	ASSERT_EQ(foo.waiting, 0);
	ASSERT_EQ(foo.ready, 1);
	ASSERT_EQ(foo.failed, 0);
}

TEST(MultiStock, FadeOuter)
{
	Instance instance;

	Partition foo{instance, "foo"};

	/* create one */
	foo.Get(1);
	instance.RunSome();
	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 1);
	ASSERT_EQ(foo.waiting, 0);
	ASSERT_EQ(foo.ready, 1);
	ASSERT_EQ(foo.failed, 0);

	/* release it, fade the outer item */
	foo.PutOuterDirty();
	instance.RunSome();
	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 1);
	ASSERT_EQ(foo.total, 0);
	ASSERT_EQ(foo.waiting, 0);
	ASSERT_EQ(foo.ready, 0);
	ASSERT_EQ(foo.failed, 0);

	/* request a new item */
	foo.Get(1);
	instance.RunSome();
	ASSERT_EQ(foo.factory_created, 2);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 1);
	ASSERT_EQ(foo.total, 1);
	ASSERT_EQ(foo.waiting, 0);
	ASSERT_EQ(foo.ready, 1);
	ASSERT_EQ(foo.failed, 0);
}

TEST(MultiStock, ConsumedRequest)
{
	Instance instance{2};

	Partition foo{instance, "foo"};

	/* create 6 (4 ready and 2 waiting) */
	foo.Get(6);
	instance.RunSome();
	ASSERT_EQ(foo.factory_created, 2);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 6);
	ASSERT_EQ(foo.waiting, 2);
	ASSERT_EQ(foo.ready, 4);
	ASSERT_EQ(foo.failed, 0);

	/* release 2 */
	foo.PutDirty(2);
	ASSERT_EQ(foo.factory_created, 2);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 1);
	ASSERT_EQ(foo.total, 4);
	ASSERT_EQ(foo.waiting, 2);
	ASSERT_EQ(foo.ready, 2);
	ASSERT_EQ(foo.failed, 0);

	/* create a new one */
	/* this triggers a bug: the "request" object is consumed, but
	   the item will be used by the old "waiting" list, causing an
	   assertion failure when another item needs to be created,
	   but the request object is gone */
	foo.Get(1);
	instance.RunSome();
	ASSERT_EQ(foo.factory_created, 3);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 1);
	ASSERT_EQ(foo.total, 5);
	ASSERT_EQ(foo.waiting, 1);
	ASSERT_EQ(foo.ready, 4);
	ASSERT_EQ(foo.failed, 0);
}

TEST(MultiStock, DiscardOldestIdle)
{
	Instance instance{4};

	Partition foo{instance, "foo"};
	Partition bar{instance, "bar"};

	foo.Get(8);
	bar.Get(8);
	ASSERT_EQ(instance.multi_stock.DiscardOldestIdle(1000), 0U);

	ASSERT_EQ(foo.factory_created, 4);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 8);
	ASSERT_EQ(foo.waiting, 0);
	ASSERT_EQ(foo.ready, 8);
	ASSERT_EQ(foo.failed, 0);

	ASSERT_EQ(bar.factory_created, 4);
	ASSERT_EQ(bar.factory_failed, 0);
	ASSERT_EQ(bar.destroyed, 0);
	ASSERT_EQ(bar.total, 8);
	ASSERT_EQ(bar.waiting, 0);
	ASSERT_EQ(bar.ready, 8);
	ASSERT_EQ(bar.failed, 0);

	ASSERT_EQ(instance.multi_stock.DiscardOldestIdle(1), 0U);

	foo.PutReady(4);
	bar.PutReady(4);

	ASSERT_EQ(foo.factory_created, 4);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 4);
	ASSERT_EQ(foo.waiting, 0);
	ASSERT_EQ(foo.ready, 4);
	ASSERT_EQ(foo.failed, 0);

	ASSERT_EQ(bar.factory_created, 4);
	ASSERT_EQ(bar.factory_failed, 0);
	ASSERT_EQ(bar.destroyed, 0);
	ASSERT_EQ(bar.total, 4);
	ASSERT_EQ(bar.waiting, 0);
	ASSERT_EQ(bar.ready, 4);
	ASSERT_EQ(bar.failed, 0);

	ASSERT_EQ(instance.multi_stock.DiscardOldestIdle(1), 2U);

	ASSERT_EQ(foo.factory_created, 4);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 2);
	ASSERT_EQ(foo.total, 4);
	ASSERT_EQ(foo.waiting, 0);
	ASSERT_EQ(foo.ready, 4);
	ASSERT_EQ(foo.failed, 0);

	ASSERT_EQ(bar.factory_created, 4);
	ASSERT_EQ(bar.factory_failed, 0);
	ASSERT_EQ(bar.destroyed, 0);
	ASSERT_EQ(bar.total, 4);
	ASSERT_EQ(bar.waiting, 0);
	ASSERT_EQ(bar.ready, 4);
	ASSERT_EQ(bar.failed, 0);

	ASSERT_EQ(instance.multi_stock.DiscardOldestIdle(1000), 2U);

	ASSERT_EQ(foo.factory_created, 4);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 2);
	ASSERT_EQ(foo.total, 4);
	ASSERT_EQ(foo.waiting, 0);
	ASSERT_EQ(foo.ready, 4);
	ASSERT_EQ(foo.failed, 0);

	ASSERT_EQ(bar.factory_created, 4);
	ASSERT_EQ(bar.factory_failed, 0);
	ASSERT_EQ(bar.destroyed, 2);
	ASSERT_EQ(bar.total, 4);
	ASSERT_EQ(bar.waiting, 0);
	ASSERT_EQ(bar.ready, 4);
	ASSERT_EQ(bar.failed, 0);

	ASSERT_EQ(instance.multi_stock.DiscardOldestIdle(1000), 0U);

	/* discard more than one */

	foo.PutReady(4);
	bar.PutReady(4);

	ASSERT_EQ(foo.factory_created, 4);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 2);
	ASSERT_EQ(foo.total, 0);
	ASSERT_EQ(foo.waiting, 0);
	ASSERT_EQ(foo.ready, 0);
	ASSERT_EQ(foo.failed, 0);

	ASSERT_EQ(bar.factory_created, 4);
	ASSERT_EQ(bar.factory_failed, 0);
	ASSERT_EQ(bar.destroyed, 2);
	ASSERT_EQ(bar.total, 0);
	ASSERT_EQ(bar.waiting, 0);
	ASSERT_EQ(bar.ready, 0);
	ASSERT_EQ(bar.failed, 0);

	ASSERT_EQ(instance.multi_stock.DiscardOldestIdle(1000), 4U);

	ASSERT_EQ(foo.factory_created, 4);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 4);
	ASSERT_EQ(foo.total, 0);
	ASSERT_EQ(foo.waiting, 0);
	ASSERT_EQ(foo.ready, 0);
	ASSERT_EQ(foo.failed, 0);

	ASSERT_EQ(bar.factory_created, 4);
	ASSERT_EQ(bar.factory_failed, 0);
	ASSERT_EQ(bar.destroyed, 4);
	ASSERT_EQ(bar.total, 0);
	ASSERT_EQ(bar.waiting, 0);
	ASSERT_EQ(bar.ready, 0);
	ASSERT_EQ(bar.failed, 0);
}

TEST(MultiStock, TriggerDoubleCreateBug)
{
	Instance instance{2};

	Partition foo{instance, "foo"};

	/* create four leases for two "outer" items */
	foo.Get(4);
	instance.RunSome();

	EXPECT_EQ(foo.factory_created, 2);
	EXPECT_EQ(foo.factory_failed, 0);
	EXPECT_EQ(foo.destroyed, 0);
	EXPECT_EQ(foo.total, 4);
	EXPECT_EQ(foo.waiting, 0);
	EXPECT_EQ(foo.ready, 4);
	EXPECT_EQ(foo.failed, 0);

	/* request another item (waiting) */
	foo.never_create = true;
	foo.Get(1);
	instance.RunSome();

	EXPECT_EQ(foo.factory_created, 2);
	EXPECT_EQ(foo.factory_failed, 0);
	EXPECT_EQ(foo.destroyed, 0);
	EXPECT_EQ(foo.total, 5);
	EXPECT_EQ(foo.waiting, 1);
	EXPECT_EQ(foo.ready, 4);
	EXPECT_EQ(foo.failed, 0);

	/* release one "outer" item, triggering a "create" for the
           waiter */

	foo.PutOuterDirty();
	foo.PutOuterDirty();
	foo.PutOuterDirty();
	instance.RunSome();

	/* release the second "outer" item, which used to trigger
           another "create" for the waiter */

	foo.PutOuterDirty();
	instance.RunSome();

	EXPECT_EQ(foo.factory_created, 2);
	EXPECT_EQ(foo.factory_failed, 0);
	EXPECT_EQ(foo.destroyed, 2);
	EXPECT_EQ(foo.total, 1);
	EXPECT_EQ(foo.waiting, 1);
	EXPECT_EQ(foo.ready, 0);
	EXPECT_EQ(foo.failed, 0);
}

/**
 * Unit test to verify that #MultiStock obeys the concurrency limit
 * even in the presence of "unclean" idle items.
 */
TEST(MultiStock, Unclean)
{
	Instance instance;

	Partition foo{instance, "foo"};

	foo.Get(5);

	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 5);
	ASSERT_EQ(foo.waiting, 3);
	ASSERT_EQ(foo.ready, 2);
	ASSERT_EQ(foo.failed, 0);

	/* make all inner items "unclean"; returning it will not allow
           it to be reused (yet) */
	std::forward_list<MyInnerStockItem *> unclean;
	for (auto &i : foo.leases) {
		if (i.item != nullptr) {
			i.item->stopping = true;
			unclean.push_front(i.item);
		}
	}

	ASSERT_EQ(std::distance(unclean.begin(), unclean.end()), 2U);

	foo.PutReady(2);

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 3);
	ASSERT_EQ(foo.waiting, 3);
	ASSERT_EQ(foo.ready, 0);
	ASSERT_EQ(foo.failed, 0);

	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 3);
	ASSERT_EQ(foo.waiting, 3);
	ASSERT_EQ(foo.ready, 0);
	ASSERT_EQ(foo.failed, 0);

	/* attempt to get another lease */

	foo.Get(1);
	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 4);
	ASSERT_EQ(foo.waiting, 4);
	ASSERT_EQ(foo.ready, 0);
	ASSERT_EQ(foo.failed, 0);

	/* clear the "unclean" flags; this should allow the remaining
	   requests to be completed */

	auto &unclean1 = *unclean.front();
	unclean.pop_front();

	unclean1.ClearUncleanFlag();
	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 4);
	ASSERT_EQ(foo.waiting, 3);
	ASSERT_EQ(foo.ready, 1);
	ASSERT_EQ(foo.failed, 0);

	/* destroy the second unclean item; this will allow creating a
           new inner item */

	auto &unclean2 = *unclean.front();
	unclean.pop_front();
	ASSERT_TRUE(unclean.empty());

	unclean2.InvokeIdleDisconnect();
	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 4);
	ASSERT_EQ(foo.waiting, 2);
	ASSERT_EQ(foo.ready, 2);
	ASSERT_EQ(foo.failed, 0);

	/* return all items, flushing the "waiting" list */

	foo.PutReady(1);
	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 3);
	ASSERT_EQ(foo.waiting, 1);
	ASSERT_EQ(foo.ready, 2);
	ASSERT_EQ(foo.failed, 0);

	foo.PutReady(1);
	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 2);
	ASSERT_EQ(foo.waiting, 0);
	ASSERT_EQ(foo.ready, 2);
	ASSERT_EQ(foo.failed, 0);

	foo.PutReady(2);
	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 0);
	ASSERT_EQ(foo.waiting, 0);
	ASSERT_EQ(foo.ready, 0);
	ASSERT_EQ(foo.failed, 0);
}

/**
 * Regression test for a specific MultiStock bug that led to a stalled
 * "waiting" list when ScheduleRetryWaiting() gets intercepted by
 * DiscardOldestIdle().
 */
TEST(MultiStock, UncleanDiscardOldestIdleBug)
{
	Instance instance;

	Partition foo{instance, "foo"};

	/* attempt to get 3 leases - one more than the limit of 2 */
	foo.Get(3);

	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 3);
	ASSERT_EQ(foo.waiting, 1);
	ASSERT_EQ(foo.ready, 2);
	ASSERT_EQ(foo.failed, 0);

	/* make all inner items "unclean"; returning it will not allow
           it to be reused (yet) */
	std::forward_list<MyInnerStockItem *> unclean;
	for (auto &i : foo.leases) {
		if (i.item != nullptr) {
			i.item->stopping = true;
			unclean.push_front(i.item);
		}
	}

	ASSERT_EQ(std::distance(unclean.begin(), unclean.end()), 2U);

	foo.PutReady();
	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 1);
	ASSERT_EQ(foo.waiting, 1);
	ASSERT_EQ(foo.ready, 0);
	ASSERT_EQ(foo.failed, 0);

	/* this call used to discard the "unclean" item that was being
	   waited on; that means the "waiting" list was never again
	   retried because retry_event was never scheduled */
	instance.multi_stock.DiscardOldestIdle(2);

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 1);
	ASSERT_EQ(foo.waiting, 1);
	ASSERT_EQ(foo.ready, 0);
	ASSERT_EQ(foo.failed, 0);

	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 1);
	ASSERT_EQ(foo.waiting, 1);
	ASSERT_EQ(foo.ready, 0);
	ASSERT_EQ(foo.failed, 0);

	/* clear the unclean flag of one item; this will finally allow
	   it to be reused */
	auto &unclean1 = *unclean.front();
	unclean.pop_front();

	unclean1.ClearUncleanFlag();
	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 1);
	ASSERT_EQ(foo.waiting, 0);
	ASSERT_EQ(foo.ready, 1);
	ASSERT_EQ(foo.failed, 0);
}

/**
 * Test FadeKey() with a key that does not exist in the map.
 * Should be a no-op.
 */
TEST(MultiStock, FadeKeyNonexistent)
{
	Instance instance;

	Partition foo{instance, "foo"};

	/* create one item under "foo" */
	foo.Get(1);
	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 1);
	ASSERT_EQ(foo.waiting, 0);
	ASSERT_EQ(foo.ready, 1);

	/* fade a key that doesn't exist; should be a no-op */
	instance.multi_stock.FadeKey(StockKey{"nonexistent"});
	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 1);
	ASSERT_EQ(foo.waiting, 0);
	ASSERT_EQ(foo.ready, 1);
}

/**
 * Test FadeKey() on idle items: only the targeted key's items are
 * destroyed, items under other keys remain.
 */
TEST(MultiStock, FadeKeyIdle)
{
	Instance instance;

	Partition foo{instance, "foo"};
	Partition bar{instance, "bar"};

	/* create one item under each key */
	foo.Get(1);
	bar.Get(1);
	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 1);
	ASSERT_EQ(foo.ready, 1);

	ASSERT_EQ(bar.factory_created, 1);
	ASSERT_EQ(bar.destroyed, 0);
	ASSERT_EQ(bar.total, 1);
	ASSERT_EQ(bar.ready, 1);

	/* release both items; they will remain idle */
	foo.PutReady(1);
	bar.PutReady(1);
	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 0);
	ASSERT_EQ(foo.ready, 0);

	ASSERT_EQ(bar.factory_created, 1);
	ASSERT_EQ(bar.destroyed, 0);
	ASSERT_EQ(bar.total, 0);
	ASSERT_EQ(bar.ready, 0);

	/* fade only "foo"; the idle item under "foo" is destroyed,
	   "bar" remains */
	instance.multi_stock.FadeKey(StockKey{"foo"});
	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.destroyed, 1);

	ASSERT_EQ(bar.factory_created, 1);
	ASSERT_EQ(bar.destroyed, 0);

	/* request a new "foo" item; a fresh one should be created */
	foo.Get(1);
	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 2);
	ASSERT_EQ(foo.destroyed, 1);
	ASSERT_EQ(foo.total, 1);
	ASSERT_EQ(foo.waiting, 0);
	ASSERT_EQ(foo.ready, 1);

	/* request a new "bar" item; the existing idle item should be
	   reused (no new creation) */
	bar.Get(1);
	instance.RunSome();

	ASSERT_EQ(bar.factory_created, 1);
	ASSERT_EQ(bar.destroyed, 0);
	ASSERT_EQ(bar.total, 1);
	ASSERT_EQ(bar.waiting, 0);
	ASSERT_EQ(bar.ready, 1);
}

/**
 * Test FadeKey() on busy items: the targeted key's items are
 * faded but not destroyed until released; items under other keys
 * remain unaffected.
 */
TEST(MultiStock, FadeKeyBusy)
{
	Instance instance;

	Partition foo{instance, "foo"};
	Partition bar{instance, "bar"};

	/* create items under each key */
	foo.Get(2);
	bar.Get(2);
	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 2);
	ASSERT_EQ(foo.waiting, 0);
	ASSERT_EQ(foo.ready, 2);

	ASSERT_EQ(bar.factory_created, 1);
	ASSERT_EQ(bar.destroyed, 0);
	ASSERT_EQ(bar.total, 2);
	ASSERT_EQ(bar.waiting, 0);
	ASSERT_EQ(bar.ready, 2);

	/* fade only "foo" while items are still busy */
	instance.multi_stock.FadeKey(StockKey{"foo"});
	instance.RunSome();

	/* nothing destroyed yet because items are busy */
	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 2);
	ASSERT_EQ(foo.ready, 2);

	ASSERT_EQ(bar.factory_created, 1);
	ASSERT_EQ(bar.destroyed, 0);
	ASSERT_EQ(bar.total, 2);
	ASSERT_EQ(bar.ready, 2);

	/* release foo items; the faded outer item should be destroyed */
	foo.PutReady(2);
	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.destroyed, 1);
	ASSERT_EQ(foo.total, 0);
	ASSERT_EQ(foo.ready, 0);

	/* bar items should still be usable */
	ASSERT_EQ(bar.factory_created, 1);
	ASSERT_EQ(bar.destroyed, 0);
	ASSERT_EQ(bar.total, 2);
	ASSERT_EQ(bar.ready, 2);

	/* release bar items normally */
	bar.PutReady(2);
	instance.RunSome();

	ASSERT_EQ(bar.factory_created, 1);
	ASSERT_EQ(bar.destroyed, 0);
	ASSERT_EQ(bar.total, 0);
	ASSERT_EQ(bar.ready, 0);

	/* request new foo item; a fresh one should be created */
	foo.Get(1);
	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 2);
	ASSERT_EQ(foo.destroyed, 1);
	ASSERT_EQ(foo.total, 1);
	ASSERT_EQ(foo.waiting, 0);
	ASSERT_EQ(foo.ready, 1);
}

/**
 * Test ShouldContinueOnCancel(): cancel all waiters while a
 * deferred outer create is in progress.  The create should not be
 * canceled and the resulting item should be available for future
 * requests.
 */
TEST(MultiStock, ContinueOnCancel)
{
	Instance instance;

	Partition foo{instance, "foo"};
	foo.defer_create = true;
	foo.should_continue_on_cancel = true;

	/* request 2 items; outer create is deferred */
	foo.Get(2);

	ASSERT_EQ(foo.factory_created, 0);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 2);
	ASSERT_EQ(foo.waiting, 2);
	ASSERT_EQ(foo.ready, 0);

	/* cancel all waiters before the deferred create completes */
	foo.leases.clear();

	ASSERT_EQ(foo.total, 0);
	ASSERT_EQ(foo.waiting, 0);

	/* run event loop: the deferred create should still complete
	   because ShouldContinueOnCancel() returned true */
	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.destroyed, 0);

	/* request a new item: should reuse the continued outer item
	   without creating a new one */
	foo.defer_create = false;
	foo.should_continue_on_cancel = false;
	foo.Get(1);
	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 1);
	ASSERT_EQ(foo.waiting, 0);
	ASSERT_EQ(foo.ready, 1);

	/* clean up: release the lease and discard the unused item */
	foo.PutReady(1);
	instance.multi_stock.DiscardUnused();

	ASSERT_EQ(foo.destroyed, 1);
}

/**
 * Test ShouldContinueOnCancel() when the continued create fails:
 * the error should be silently discarded since there are no
 * waiters.
 */
TEST(MultiStock, ContinueOnCancelError)
{
	Instance instance;

	Partition foo{instance, "foo"};
	foo.defer_create = true;
	foo.should_continue_on_cancel = true;
	foo.next_error = std::make_exception_ptr(std::runtime_error{"Error"});

	/* request items; outer create is deferred */
	foo.Get(2);

	ASSERT_EQ(foo.factory_created, 0);
	ASSERT_EQ(foo.factory_failed, 0);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 2);
	ASSERT_EQ(foo.waiting, 2);

	/* cancel all waiters */
	foo.leases.clear();

	ASSERT_EQ(foo.total, 0);
	ASSERT_EQ(foo.waiting, 0);

	/* run event loop: the deferred create fails, the error is
	   silently discarded because there are no waiters */
	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 0);
	ASSERT_EQ(foo.factory_failed, 1);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 0);
	ASSERT_EQ(foo.failed, 0);
}

/**
 * Test ShouldContinueOnCancel(): destroy the MultiStock while a
 * continued create is still in progress.  The create must be
 * canceled, and nothing may be leaked.
 */
static void
TestContinueOnCancelDestroy(bool error)
{
	auto instance = std::make_unique<Instance>();

	Partition foo{*instance, "foo"};
	foo.defer_create = true;
	foo.should_continue_on_cancel = true;
	if (error)
		foo.next_error = std::make_exception_ptr(std::runtime_error{"Error"});

	foo.Get(2);

	/* cancel all waiters; the create continues */
	foo.leases.clear();

	ASSERT_EQ(foo.factory_canceled, 0);

	/* destroy the MultiStock (and the EventLoop) without letting
	   the deferred create complete */
	instance.reset();

	EXPECT_EQ(foo.factory_created, 0);
	EXPECT_EQ(foo.factory_failed, 0);
	EXPECT_EQ(foo.factory_canceled, 1);
}

TEST(MultiStock, ContinueOnCancelDestroy)
{
	TestContinueOnCancelDestroy(false);
}

TEST(MultiStock, ContinueOnCancelDestroyError)
{
	TestContinueOnCancelDestroy(true);
}

/**
 * Test ShouldContinueOnCancel(): cancel all waiters, then add a
 * new waiter before the continued create completes.  The new
 * waiter should receive the item.
 */
TEST(MultiStock, ContinueOnCancelNewWaiter)
{
	Instance instance;

	Partition foo{instance, "foo"};
	foo.defer_create = true;
	foo.should_continue_on_cancel = true;

	/* request one item; outer create is deferred */
	foo.Get(1);

	ASSERT_EQ(foo.factory_created, 0);
	ASSERT_EQ(foo.total, 1);
	ASSERT_EQ(foo.waiting, 1);

	/* cancel the waiter; the deferred create continues */
	foo.leases.clear();

	ASSERT_EQ(foo.total, 0);
	ASSERT_EQ(foo.waiting, 0);

	/* a new request arrives before the deferred create
	   completes; it should attach to the ongoing create */
	foo.Get(1);

	ASSERT_EQ(foo.total, 1);
	ASSERT_EQ(foo.waiting, 1);

	/* the deferred create completes; the new waiter gets the
	   item */
	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 1);
	ASSERT_EQ(foo.waiting, 0);
	ASSERT_EQ(foo.ready, 1);

	/* clean up */
	foo.PutReady(1);
	instance.multi_stock.DiscardUnused();

	ASSERT_EQ(foo.destroyed, 1);
}

/**
 * Test ShouldContinueOnCancel(): cancel the waiter, let the
 * continued create complete, then verify that the next request is
 * fulfilled immediately (without running the event loop) because
 * an idle outer item already exists.
 */
TEST(MultiStock, ContinueOnCancelIdleReuse)
{
	Instance instance;

	Partition foo{instance, "foo"};
	foo.defer_create = true;
	foo.should_continue_on_cancel = true;

	/* request one item; outer create is deferred */
	foo.Get(1);

	ASSERT_EQ(foo.factory_created, 0);
	ASSERT_EQ(foo.total, 1);
	ASSERT_EQ(foo.waiting, 1);

	/* cancel the waiter; the deferred create continues */
	foo.leases.clear();

	ASSERT_EQ(foo.total, 0);
	ASSERT_EQ(foo.waiting, 0);

	/* let the deferred create complete; the item is kept with
	   no waiters */
	instance.RunSome();

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.destroyed, 0);

	/* a new request must complete immediately (synchronously)
	   because FindUsable() finds the already-created outer
	   item */
	foo.defer_create = false;
	foo.should_continue_on_cancel = false;
	foo.Get(1);

	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.destroyed, 0);
	ASSERT_EQ(foo.total, 1);
	ASSERT_EQ(foo.waiting, 0);
	ASSERT_EQ(foo.ready, 1);

	/* clean up */
	foo.PutReady(1);
	instance.multi_stock.DiscardUnused();

	ASSERT_EQ(foo.destroyed, 1);
}

TEST(MultiStock, ReentrantGetFromReadyHandler)
{
	Instance instance{2};

	Partition foo{instance, "foo"};

	struct ReentrantLease final : StockGetHandler {
		Partition &partition;
		bool did_reenter = false;

		CancellablePointer get_cancel_ptr;
		MyInnerStockItem *item = nullptr;

		explicit ReentrantLease(Partition &_partition) noexcept
			:partition(_partition) {}

		~ReentrantLease() noexcept {
			if (get_cancel_ptr)
				get_cancel_ptr.Cancel();
			else if (item != nullptr)
				item->Put(PutAction::REUSE);
		}

		void OnStockItemReady(StockItem &_item) noexcept override {
			get_cancel_ptr = nullptr;
			item = (MyInnerStockItem *)&_item;

			if (!did_reenter) {
				did_reenter = true;
				partition.Get();
			}
		}

		void OnStockItemError(std::exception_ptr) noexcept override {
			get_cancel_ptr = nullptr;
		}
	};

	/* Queue one normal create, then put the reentrant waiter behind
	   it.  This makes the reentrant waiter a real waiter even though
	   the MultiStock still has room for one more outer item. */
	foo.defer_create = true;
	foo.Get(1);

	ReentrantLease lease{foo};
	instance.multi_stock.Get(StockKey{foo.key}, ToNopPointer(&foo), 2,
				 lease, lease.get_cancel_ptr);

	ASSERT_TRUE(lease.get_cancel_ptr);

	/* Complete the pending create, then let the reentrant handler's
	   nested Get() create another outer item synchronously. */
	foo.defer_create = false;
	instance.RunSome();

	ASSERT_TRUE(lease.did_reenter);
	ASSERT_NE(lease.item, nullptr);
	ASSERT_EQ(foo.factory_created, 2);
	ASSERT_EQ(foo.waiting, 0);
	ASSERT_EQ(foo.ready, 2);
}

TEST(MultiStock, ReleaseFromReadyHandlerDeletesMapItem)
{
	Instance instance;

	Partition foo{instance, "foo"};
	foo.defer_create = true;
	foo.should_continue_on_cancel = true;

	/* Start an outer create, then cancel its original waiter.  The
	   create continues, leaving the MapItem alive with get_cancel_ptr
	   set but no Waiting entries. */
	foo.Get(1);
	foo.leases.clear();

	ASSERT_EQ(foo.total, 0);
	ASSERT_EQ(foo.waiting, 0);

	struct ReleasingLease final : StockGetHandler {
		bool ready = false;

		CancellablePointer get_cancel_ptr;

		~ReleasingLease() noexcept {
			if (get_cancel_ptr)
				get_cancel_ptr.Cancel();
		}

		void OnStockItemReady(StockItem &_item) noexcept override {
			get_cancel_ptr = nullptr;
			ready = true;

			auto &item = (MyInnerStockItem &)_item;
			item.outer_item.Fade();
			item.Put(PutAction::DESTROY);
		}

		void OnStockItemError(std::exception_ptr) noexcept override {
			get_cancel_ptr = nullptr;
			ADD_FAILURE();
		}
	};

	ReleasingLease lease;
	instance.multi_stock.Get(StockKey{foo.key}, ToNopPointer(&foo), 2,
				 lease, lease.get_cancel_ptr);

	ASSERT_TRUE(lease.get_cancel_ptr);

	/* Completing the continued create invokes ReleasingLease from
	   FinishWaiting().  The handler releases the only lease and fades
	   the outer item, which lets OnLeaseReleased() erase the MapItem
	   before FinishWaiting() resumes and updates the wait counters. */
	instance.RunSome();

	ASSERT_TRUE(lease.ready);
	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.destroyed, 1);
}

/**
 * Regression test for the "consumed request" stall/crash.
 *
 * A #Waiting created with is_create hands its request to
 * StockClass::Create() immediately.  If FinishWaiting() then picked an
 * OuterItem that looked usable (CanUse()) but could not actually grant
 * a lease - one at its concurrency limit holding only "unclean" idle
 * items - it pushed that waiter back with a now-empty request and, once
 * the remaining items disappeared, RetryWaiting() fed the null request
 * to the factory (a null dereference, guarded only by an assert()).
 *
 * FindUsable() now skips items that cannot grant a lease, so the waiter
 * is served by an item that can (here: the item that has spare
 * concurrency), and is never stranded.
 */
TEST(MultiStock, RetryWaitingConsumedRequest)
{
	Instance instance{3};

	Partition foo{instance, "foo"};

	/* build an OuterItem "A" at its concurrency limit (2) holding
	   only "unclean" idle leases: it satisfies CanUse(), but
	   cannot grant a lease */
	foo.Get(2);
	instance.RunSome();
	ASSERT_EQ(foo.factory_created, 1);
	ASSERT_EQ(foo.ready, 2);

	for (auto &l : foo.leases)
		if (l.item != nullptr)
			l.item->stopping = true;
	foo.PutReady(2);
	ASSERT_EQ(foo.ready, 0);
	ASSERT_EQ(foo.total, 0);

	/* a lease whose ready-handler re-enters Get() for the same
	   key, from inside FinishWaiting() (in_finish_waiting) */
	struct ReentrantLease final : StockGetHandler {
		Partition &partition;
		bool did_reenter = false;
		CancellablePointer get_cancel_ptr;
		MyInnerStockItem *item = nullptr;

		explicit ReentrantLease(Partition &_p) noexcept :partition(_p) {}

		~ReentrantLease() noexcept {
			if (get_cancel_ptr)
				get_cancel_ptr.Cancel();
			else if (item != nullptr)
				item->Put(PutAction::REUSE);
		}

		void OnStockItemReady(StockItem &_item) noexcept override {
			get_cancel_ptr = nullptr;
			item = (MyInnerStockItem *)&_item;

			if (!did_reenter) {
				did_reenter = true;
				partition.Get();
			}
		}

		void OnStockItemError(std::exception_ptr) noexcept override {
			get_cancel_ptr = nullptr;
		}
	};

	ReentrantLease c1{foo};
	instance.multi_stock.Get(StockKey{foo.key}, ToNopPointer(&foo), 2,
				 c1, c1.get_cancel_ptr);
	instance.RunSome();

	ASSERT_TRUE(c1.did_reenter);
	ASSERT_NE(c1.item, nullptr);

	/* prior to the fix, A's cleanup timer now fires and reaches
	   RetryWaiting() with the consumed-request waiter at the
	   front and no usable item, resulting in failure of
	   assert(w.request) */
	instance.multi_stock.FadeKey(StockKey{foo.key});
	instance.RunSome();

	/* the waiter was served, not stranded, and no create was
	   started from a null request */
	ASSERT_EQ(foo.factory_created, 2);
	ASSERT_EQ(foo.failed, 0);
}

/**
 * Regression test for the deferred-FinishWaiting route: a re-entrant
 * Get() at concurrency 1 leaves an is_create waiter whose request was
 * consumed to create an OuterItem; if that item is faded before the
 * deferred RetryWaiting() runs, the waiter must be failed, not fed to
 * Create() with a null request.
 */
TEST(MultiStock, RetryWaitingConsumedRequestDeferred)
{
	Instance instance{3};

	Partition foo{instance, "foo"};

	struct Lease final : StockGetHandler {
		Partition &partition;
		std::function<void()> on_ready;
		CancellablePointer get_cancel_ptr;
		MyInnerStockItem *item = nullptr;
		bool error = false;

		explicit Lease(Partition &_p) noexcept :partition(_p) {}

		~Lease() noexcept {
			if (get_cancel_ptr)
				get_cancel_ptr.Cancel();
			else if (item != nullptr)
				item->Put(PutAction::REUSE);
		}

		void Get(std::size_t concurrency) noexcept {
			partition.instance.multi_stock.Get(StockKey{partition.key},
							   ToNopPointer(&partition),
							   concurrency,
							   *this, get_cancel_ptr);
		}

		void OnStockItemReady(StockItem &_item) noexcept override {
			get_cancel_ptr = nullptr;
			item = (MyInnerStockItem *)&_item;
			if (on_ready)
				std::exchange(on_ready, {})();
		}

		void OnStockItemError(std::exception_ptr) noexcept override {
			get_cancel_ptr = nullptr;
			error = true;
		}
	};

	/* build OuterItem A at concurrency 1 with one "unclean" idle
	   lease (at its limit, cannot grant) */
	Lease a{foo};
	a.Get(1);
	instance.RunSome();
	ASSERT_NE(a.item, nullptr);
	a.item->stopping = true;
	a.item->Put(PutAction::REUSE);
	a.item = nullptr;

	Lease c2{foo};

	/* c1's ready-handler re-enters Get() (c2) from inside
	   FinishWaiting(); at concurrency 1 the fresh item B is full,
	   so c2 is queued and its create (C) is deferred */
	Lease c1{foo};
	c1.on_ready = [&]{
		c2.Get(1);

		/* fade everything now, in the same event-loop
		   iteration, before the deferred RetryWaiting() runs:
		   the fresh item created for c2 is removed by its
		   cleanup timer (HandleTimers) before RunDeferred */
		instance.multi_stock.FadeKey(StockKey{foo.key});
	};
	c1.Get(1);
	instance.RunSome();

	ASSERT_NE(c1.item, nullptr);

	/* c2 was failed, not served from a null request */
	EXPECT_EQ(c2.item, nullptr);
	EXPECT_TRUE(c2.error);
}

/**
 * Regression test: a #StockGetHandler is allowed to cancel a sibling
 * waiter from within its OnStockItemError() callback.  When that
 * sibling is the last remaining waiter, the cancel (RemoveWaiting())
 * used to erase the MapItem while OnStockItemError()'s
 * clear_and_dispose() loop was still iterating over it - a
 * use-after-free followed by a double free from the post-loop
 * parent.Erase().  OnStockItemError() now sets the in_finish_waiting
 * guard the erase paths honour and decides on Erase once afterwards.
 */
TEST(MultiStock, CancelSiblingFromErrorHandler)
{
	Instance instance;

	Partition foo{instance, "foo"};

	/* defer the create so both Get() calls become waiters before the
	   single create fails and OnStockItemError() is delivered to
	   both via clear_and_dispose() */
	foo.defer_create = true;
	foo.next_error = std::make_exception_ptr(std::runtime_error{"Error"});

	struct CancellingLease final : StockGetHandler {
		CancellablePointer get_cancel_ptr;
		CancellablePointer *sibling = nullptr;
		bool failed = false;

		~CancellingLease() noexcept {
			if (get_cancel_ptr)
				get_cancel_ptr.Cancel();
		}

		void OnStockItemReady(StockItem &) noexcept override {
			get_cancel_ptr = nullptr;
			ADD_FAILURE();
		}

		void OnStockItemError(std::exception_ptr) noexcept override {
			get_cancel_ptr = nullptr;
			failed = true;

			/* cancel the other (still-waiting) sibling; if it
			   is the last remaining waiter this reaches the
			   MapItem-erase path */
			if (sibling != nullptr && *sibling)
				sibling->Cancel();
		}
	};

	CancellingLease a, b;
	a.sibling = &b.get_cancel_ptr;
	b.sibling = &a.get_cancel_ptr;

	instance.multi_stock.Get(StockKey{foo.key}, ToNopPointer(&foo), 2,
				 a, a.get_cancel_ptr);
	instance.multi_stock.Get(StockKey{foo.key}, ToNopPointer(&foo), 2,
				 b, b.get_cancel_ptr);

	instance.RunSome();

	/* whichever waiter the dispose loop reached first ran its error
	   handler and cancelled the other, so exactly one of them failed
	   and neither was served */
	EXPECT_NE(a.failed, b.failed);
}

namespace {

/**
 * A minimal #StockGetHandler with hooks, for the error-drain tests
 * below.
 */
struct DrainLease final : StockGetHandler {
	Partition &partition;
	std::function<void()> on_error;
	CancellablePointer get_cancel_ptr;
	StockItem *item = nullptr;
	bool failed = false;

	explicit DrainLease(Partition &_p) noexcept :partition(_p) {}

	~DrainLease() noexcept {
		if (get_cancel_ptr)
			get_cancel_ptr.Cancel();
		else if (item != nullptr)
			item->Put(PutAction::REUSE);
	}

	void Get(std::size_t concurrency=2) noexcept {
		partition.instance.multi_stock.Get(StockKey{partition.key},
						   ToNopPointer(&partition),
						   concurrency,
						   *this, get_cancel_ptr);
	}

	void Release() noexcept {
		assert(item != nullptr);
		item->Put(PutAction::REUSE);
		item = nullptr;
	}

	void OnStockItemReady(StockItem &_item) noexcept override {
		get_cancel_ptr = nullptr;
		item = &_item;
	}

	void OnStockItemError(std::exception_ptr) noexcept override {
		get_cancel_ptr = nullptr;
		failed = true;
		if (on_error)
			std::exchange(on_error, {})();
	}
};

} // anonymous namespace

/**
 * Regression test: a handler releases a sibling same-key lease from
 * inside OnStockItemError() while two or more waiters are still being
 * drained.  Releasing the lease schedules retry_event (there are still
 * undrained waiters), but the drain then empties the list - leaving a
 * pending retry over an empty waiting list.  The retry used to pop the
 * empty list's sentinel on the next event-loop iteration.
 */
TEST(MultiStock, ReleaseSiblingLeaseFromErrorHandler)
{
	Instance instance{2};

	Partition foo{instance, "foo"};

	/* a ready lease on item A (the sibling to be released) */
	DrainLease l0{foo};
	l0.Get();
	instance.RunSome();
	ASSERT_NE(l0.item, nullptr);
	ASSERT_EQ(foo.factory_created, 1u);

	/* fill A's second slot, so the next Get() must create a new item */
	DrainLease l1{foo};
	l1.Get();
	instance.RunSome();
	ASSERT_NE(l1.item, nullptr);
	ASSERT_EQ(foo.factory_created, 1u);

	/* the next create (for a second item) fails; two waiters queue */
	foo.defer_create = true;
	foo.next_error = std::make_exception_ptr(std::runtime_error{"Error"});

	DrainLease w1{foo}, w2{foo};
	w1.on_error = [&]{
		/* release the sibling lease while w2 is still queued */
		l0.Release();
	};

	w1.Get();
	w2.Get();

	/* the deferred create fails and OnStockItemError() drains w1+w2 */
	instance.RunSome();

	EXPECT_TRUE(w1.failed);
	EXPECT_TRUE(w2.failed);

	/* a stray retry_event would fire here over the empty list */
	instance.RunSome();
}

/**
 * Regression test: during the error drain, a handler releases a lease
 * (scheduling retry_event for the remaining waiter) and the next
 * handler re-enters Get(), starting a new create.  The stale retry
 * must not run while that create is in flight.
 */
TEST(MultiStock, ReenterGetAfterReleaseFromErrorHandler)
{
	Instance instance{2};

	Partition foo{instance, "foo"};

	/* two leases on one item, which is then faded (but stays busy) */
	DrainLease l0{foo}, l1{foo};
	l0.Get();
	l1.Get();
	instance.RunSome();
	ASSERT_NE(l0.item, nullptr);
	ASSERT_NE(l1.item, nullptr);
	ASSERT_EQ(foo.factory_created, 1u);

	instance.multi_stock.FadeKey(StockKey{foo.key});

	/* the next create (for a second item) fails; two waiters queue */
	foo.defer_create = true;
	foo.next_error = std::make_exception_ptr(std::runtime_error{"Error"});

	DrainLease w1{foo}, w2{foo}, w3{foo};
	w1.on_error = [&]{
		/* schedules retry_event for w2 */
		l0.Release();
	};

	w2.on_error = [&]{
		/* starts a new (deferred, successful) create */
		foo.next_error = {};
		w3.Get();
	};

	w1.Get();
	w2.Get();

	instance.RunSome();

	EXPECT_TRUE(w1.failed);
	EXPECT_TRUE(w2.failed);

	instance.RunSome();

	EXPECT_FALSE(w3.failed);
	EXPECT_NE(w3.item, nullptr);
	EXPECT_EQ(foo.factory_created, 2u);
}

/**
 * Regression test: a handler re-enters Get() for the same key from
 * inside OnStockItemError(), with a create that succeeds synchronously.
 * The re-entered request must be left queued and served by its own
 * result, not drained with the stale error, and the deferred retry
 * (scheduled by the successful create) must not fire over an empty list.
 */
TEST(MultiStock, ReenterGetFromErrorHandlerSyncCreate)
{
	Instance instance;

	Partition foo{instance, "foo"};

	foo.defer_create = true;
	foo.next_error = std::make_exception_ptr(std::runtime_error{"Error"});

	DrainLease w1{foo}, w2{foo};
	w1.on_error = [&]{
		/* re-enter Get() for the same key; this create succeeds
		   synchronously */
		foo.defer_create = false;
		foo.next_error = {};
		w2.Get(1);
	};

	w1.Get(1);

	/* the deferred create fails and OnStockItemError() drains w1,
	   whose handler re-enters Get() (w2) */
	instance.RunSome();

	EXPECT_TRUE(w1.failed);

	/* the retry serves w2 from its own successful create */
	instance.RunSome();

	EXPECT_FALSE(w2.failed);
	EXPECT_NE(w2.item, nullptr);
}

/**
 * Regression test: a handler re-enters Get() for the same key from inside
 * OnStockItemError() while another waiter is still queued, so the
 * re-entered Get() appends a waiter without starting a create.  After the
 * drain that waiter must not be left orphaned (no item, no create, no
 * retry), which would hang it - and every later request for the key -
 * forever.
 */
TEST(MultiStock, ReenterGetDuringDrainIsDriven)
{
	Instance instance;

	Partition foo{instance, "foo"};

	/* the single create for the key fails, with two requests queued */
	foo.defer_create = true;
	foo.next_error = std::make_exception_ptr(std::runtime_error{"Error"});

	DrainLease w1{foo}, w2{foo}, w3{foo};

	w1.on_error = [&]{
		/* re-enter Get() while w2 is still queued, so this does not
		   start a create; make later creates succeed so w3 can be
		   served */
		foo.defer_create = false;
		foo.next_error = {};
		w3.Get(1);
	};

	w1.Get(1);
	w2.Get(1);

	/* the deferred create fails; OnStockItemError() drains w1 (whose
	   handler re-enters Get() -> w3) and w2 */
	instance.RunSome();

	EXPECT_TRUE(w1.failed);
	EXPECT_TRUE(w2.failed);

	/* w3 must make progress, not hang: a create is started for it and
	   it is served */
	instance.RunSome();

	EXPECT_FALSE(static_cast<bool>(w3.get_cancel_ptr));
	EXPECT_TRUE(w3.failed || w3.item != nullptr);
	EXPECT_NE(w3.item, nullptr);
	EXPECT_EQ(foo.factory_created, 1u);
}

/**
 * Regression test: RetryWaiting() reaches the consumed-request branch
 * (the front waiter's request was consumed to create an OuterItem which
 * was then faded before it could be served) and that waiter's
 * OnStockItemError() callback releases a sibling lease.  When releasing
 * that lease empties the last (fading) item, RemoveItem() used to erase
 * the MapItem while RetryWaiting() was still using it - a use-after-free
 * followed by a double free from the post-callback parent.Erase().
 * RetryWaiting() now sets the in_finish_waiting guard the erase paths
 * honour and decides on Erase once afterwards.
 */
TEST(MultiStock, RetryWaitingConsumedRequestReleaseSibling)
{
	Instance instance{3};

	Partition foo{instance, "foo"};

	struct Lease final : StockGetHandler {
		Partition &partition;
		std::function<void()> on_ready, on_error;
		CancellablePointer get_cancel_ptr;
		MyInnerStockItem *item = nullptr;
		bool error = false;

		explicit Lease(Partition &_p) noexcept :partition(_p) {}

		~Lease() noexcept {
			if (get_cancel_ptr)
				get_cancel_ptr.Cancel();
			else if (item != nullptr)
				item->Put(PutAction::REUSE);
		}

		void Get(std::size_t concurrency) noexcept {
			partition.instance.multi_stock.Get(StockKey{partition.key},
							   ToNopPointer(&partition),
							   concurrency,
							   *this, get_cancel_ptr);
		}

		void Release() noexcept {
			assert(item != nullptr);
			item->Put(PutAction::REUSE);
			item = nullptr;
		}

		void OnStockItemReady(StockItem &_item) noexcept override {
			get_cancel_ptr = nullptr;
			item = (MyInnerStockItem *)&_item;
			if (on_ready)
				std::exchange(on_ready, {})();
		}

		void OnStockItemError(std::exception_ptr) noexcept override {
			get_cancel_ptr = nullptr;
			error = true;
			if (on_error)
				std::exchange(on_error, {})();
		}
	};

	/* build OuterItem A at concurrency 1 with one "unclean" idle
	   lease (at its limit, cannot grant) */
	Lease a{foo};
	a.Get(1);
	instance.RunSome();
	ASSERT_NE(a.item, nullptr);
	a.item->stopping = true;
	a.item->Put(PutAction::REUSE);
	a.item = nullptr;

	Lease c1{foo}, c2{foo}, c3{foo};

	/* c2's error handler releases the sibling leases that c1 and c3
	   hold; they are the only (busy) leases of the remaining faded
	   items, so releasing them empties the MapItem and reaches its
	   erase path (RemoveItem()) from inside RetryWaiting()'s
	   consumed-request branch */
	c2.on_error = [&]{
		if (c3.item != nullptr)
			c3.Release();
		if (c1.item != nullptr)
			c1.Release();
	};

	/* c1's ready-handler re-enters Get() for c2 and c3 from inside
	   FinishWaiting(); the create for c2 is consumed into a fresh
	   item which is faded (before the deferred RetryWaiting() runs),
	   stranding c2 as a consumed-request waiter, while c3 is served
	   by another (now faded, busy) item */
	c1.on_ready = [&]{
		c2.Get(1);
		c3.Get(1);
		instance.multi_stock.FadeKey(StockKey{foo.key});
	};
	c1.Get(1);
	instance.RunSome();

	/* c2 was failed from the consumed-request branch and its handler
	   released the sibling leases; no access after free, single
	   erase */
	EXPECT_TRUE(c2.error);
	EXPECT_EQ(c1.item, nullptr);
	EXPECT_EQ(c3.item, nullptr);
}

namespace {

/**
 * A #StockGetHandler with hooks for re-entering Get() from inside its
 * OnStockItemReady()/OnStockItemError() callbacks.
 */
struct HookLease final : StockGetHandler {
	Partition &partition;
	std::function<void()> on_ready, on_error;
	CancellablePointer get_cancel_ptr;
	MyInnerStockItem *item = nullptr;
	bool ready = false, error = false;

	explicit HookLease(Partition &_p) noexcept :partition(_p) {}

	~HookLease() noexcept {
		if (get_cancel_ptr)
			get_cancel_ptr.Cancel();
		else if (item != nullptr)
			item->Put(PutAction::REUSE);
	}

	void Get(std::size_t concurrency) noexcept {
		partition.instance.multi_stock.Get(StockKey{partition.key},
						   ToNopPointer(&partition),
						   concurrency,
						   *this, get_cancel_ptr);
	}

	/**
	 * Fade and release the held lease; when it is the last lease
	 * of the (now fading) item, this removes the item.
	 */
	void FadeRelease() noexcept {
		assert(item != nullptr);
		item->outer_item.Fade();
		item->Put(PutAction::DESTROY);
		item = nullptr;
	}

	void OnStockItemReady(StockItem &_item) noexcept override {
		get_cancel_ptr = nullptr;
		ready = true;
		item = (MyInnerStockItem *)&_item;
		if (on_ready)
			std::exchange(on_ready, {})();
	}

	void OnStockItemError(std::exception_ptr) noexcept override {
		get_cancel_ptr = nullptr;
		error = true;
		if (on_error)
			std::exchange(on_error, {})();
	}
};

} // anonymous namespace

/**
 * Regression test: a consumer whose OnStockItemError() handler
 * re-enters Get() for the same key, hitting a synchronous create
 * failure, nests a second MapItem::OnStockItemError() inside the first.
 * Because the re-entrancy guard is a single counter (previously a
 * boolean), the nested frame must not erase the MapItem while the outer
 * frame is still on the stack - only the outermost frame erases it.
 */
TEST(MultiStock, NestedOnStockItemErrorFromErrorHandler)
{
	Instance instance;

	Partition foo{instance, "foo"};

	/* defer the create so the waiter is queued before the create
	   fails and MapItem::OnStockItemError() (the outer frame) runs */
	foo.defer_create = true;
	foo.next_error = std::make_exception_ptr(std::runtime_error{"Error"});

	HookLease a{foo}, d{foo};

	a.on_error = [&]{
		/* re-enter Get() for the same key from inside the outer
		   OnStockItemError(); make this create fail synchronously
		   so a nested OnStockItemError() runs for d */
		foo.defer_create = false;
		d.Get(1);
	};

	a.Get(1);
	instance.RunSome();

	/* both failed; no use-after-free and the MapItem was erased
	   exactly once (checked by ASan and ~MultiStock's map.empty()) */
	EXPECT_TRUE(a.error);
	EXPECT_TRUE(d.error);
}

/**
 * Like above, but the outer frame is FinishWaiting(): a waiter served
 * from FinishWaiting() re-enters Get() from its OnStockItemReady()
 * handler and hits a synchronous create failure, nesting
 * OnStockItemError() inside FinishWaiting().
 */
TEST(MultiStock, NestedOnStockItemErrorFromReadyHandler)
{
	Instance instance{2};

	Partition foo{instance, "foo"};

	/* defer the create so the waiter is queued and then served from
	   MapItem::OnStockItemReady() -> FinishWaiting() (the outer
	   frame) once the create completes */
	foo.defer_create = true;

	HookLease a{foo}, d{foo};

	a.on_ready = [&]{
		/* (1) the item a now holds is at its concurrency limit
		   (1), so this same-key Get() cannot be served from it;
		   with the stock limit (2) not yet reached, it starts a
		   fresh create which fails synchronously, nesting
		   OnStockItemError() inside FinishWaiting() */
		foo.defer_create = false;
		foo.next_error = std::make_exception_ptr(std::runtime_error{"Error"});
		d.Get(1);

		/* (2) now fade and release a's own lease; this empties
		   the (fading) item and reaches RemoveItem() - still
		   inside the outer FinishWaiting() frame, which must not
		   let it erase the MapItem yet */
		a.FadeRelease();
	};

	a.Get(1);
	instance.RunSome();

	/* a was served then released, d failed; no use-after-free and
	   the MapItem is erased exactly once (ASan + ~MultiStock) */
	EXPECT_TRUE(a.ready);
	EXPECT_EQ(a.item, nullptr);
	EXPECT_TRUE(d.error);
}

/**
 * Regression test: Get() disposes a faded item (through the
 * FindUsable() kludge) whose OnLeaseReleased() call the queued
 * waiters were relying on; they must not be stranded.
 */
static void
TestGetDisposesFadedItem(bool fade_key)
{
	Instance instance;

	Partition foo{instance, "foo"};

	/* item A at concurrency 1 with one "unclean" idle lease */
	HookLease a{foo};
	a.Get(1);
	instance.RunSome();
	ASSERT_NE(a.item, nullptr);
	auto &shared_item = a.item->outer_item;
	a.item->stopping = true;
	a.item->Put(PutAction::REUSE);
	a.item = nullptr;

	/* A cannot grant a lease and the limit is reached: b waits */
	HookLease b{foo};
	b.Get(1);
	ASSERT_TRUE(b.get_cancel_ptr);

	if (fade_key)
		/* this schedules A's cleanup timer */
		instance.multi_stock.FadeKey(StockKey{foo.key});
	else
		shared_item.Fade();

	/* disposes A before its cleanup timer runs; c waits behind b */
	HookLease c{foo};
	c.Get(1);
	ASSERT_TRUE(c.get_cancel_ptr);

	instance.RunSome();

	EXPECT_EQ(foo.factory_created, 2u);
	ASSERT_NE(b.item, nullptr);
	EXPECT_FALSE(b.error);
	EXPECT_TRUE(c.get_cancel_ptr);

	/* release b's lease; now c can be served */
	b.item->Put(PutAction::REUSE);
	b.item = nullptr;

	instance.RunSome();

	EXPECT_NE(c.item, nullptr);
	EXPECT_FALSE(c.error);
}

TEST(MultiStock, GetDisposesFadedItem)
{
	TestGetDisposesFadedItem(true);
}

TEST(MultiStock, GetDisposesFadedSharedItem)
{
	TestGetDisposesFadedItem(false);
}
