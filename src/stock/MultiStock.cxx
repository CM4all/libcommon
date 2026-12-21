// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "MultiStock.hxx"
#include "Class.hxx"
#include "Error.hxx"
#include "GetHandler.hxx"
#include "Item.hxx"
#include "Options.hxx"
#include "event/Loop.hxx"
#include "util/djb_hash.hxx"
#include "util/DeleteDisposer.hxx"
#include "util/SpanCast.hxx"

#include <algorithm> // for std::any_of()
#include <cassert>

StockOptions
MultiStockClass::GetOptions([[maybe_unused]] const void *request,
			    StockOptions o) const noexcept
{
	return o;
}

MultiStock::OuterItem::OuterItem(MapItem &_parent, StockItem &_item,
				 std::size_t _limit,
				 Event::Duration _cleanup_interval) noexcept
	:parent(_parent), shared_item(_item),
	 limit(_limit),
	 cleanup_timer(shared_item.GetStock().GetEventLoop(),
		       BIND_THIS_METHOD(OnCleanupTimer)),
	 cleanup_interval(_cleanup_interval)
{
}

MultiStock::OuterItem::~OuterItem() noexcept
{
	assert(busy.empty());

	DiscardUnused();

	shared_item.Put(PutAction::DESTROY);
}

inline bool
MultiStock::OuterItem::CanUse() const noexcept
{
	return !shared_item.IsFading() && !IsFull();
}

bool
MultiStock::OuterItem::HasCleanIdle() const noexcept
{
       return std::any_of(idle.begin(), idle.end(), [](const auto &item){
	       return !item.unclean;
       });
}

inline bool
MultiStock::OuterItem::ShouldDelete() const noexcept
{
	return shared_item.IsFading() && IsEmpty();
}

void
MultiStock::OuterItem::OnCleanupTimer() noexcept
{
	if (IsEmpty()) {
		/* if this item was unused for one cleanup_timer
		   period, let parent.OnLeaseReleased() discard it */
		shared_item.Fade();
		parent.OnLeaseReleased(*this);
		return;
	}

	/* destroy one third of the idle items */
	for (std::size_t i = (idle.size() + 2) / 3; i > 0; --i)
		idle.pop_front_and_dispose(DeleteDisposer{});

	/* repeat until we need this OuterItem again or until there
	   are no more idle items */
	ScheduleCleanupTimer();
}

inline void
MultiStock::OuterItem::AddStats(StockStats &data) const noexcept
{
	data.busy += busy.size();
	data.idle += idle.size();
	data += counters;
}

void
MultiStock::OuterItem::DiscardUnused() noexcept
{
	idle.clear_and_dispose(DeleteDisposer{});
}

void
MultiStock::OuterItem::Fade() noexcept
{
	shared_item.FadeOrTerminate();
	DiscardUnused();

	if (IsEmpty())
		/* let the parent destroy us */
		ScheduleCleanupNow();
}

void
MultiStock::OuterItem::Terminate() noexcept
{
	shared_item.Terminate();
	DiscardUnused();

	if (IsEmpty())
		/* let the parent destroy us */
		ScheduleCleanupNow();
}

inline void
MultiStock::OuterItem::CreateLease(MultiStockClass &_inner_class,
				   StockGetHandler &handler) noexcept
try {
	assert(CanCreateLease());

	++counters.total_creates;

	auto *lease = _inner_class.Create({*this}, shared_item);
	++counters.successful_creates;
	lease->InvokeCreateSuccess(handler);
} catch (...) {
	++counters.failed_creates;
	ItemCreateError(handler, std::current_exception());
}

inline StockItem *
MultiStock::OuterItem::GetIdle() noexcept
{
	assert(CanUse());

	// TODO code copied from Stock::GetIdle()

	auto i = idle.begin();
	const auto end = idle.end();
	while (i != end) {
		StockItem &item = *i;
		assert(item.is_idle);

		if (item.unclean) {
			/* postpone reusal of this item until it's
			   "clean" */
			// TODO: replace this kludge
			++i;
			continue;
		}

		i = idle.erase(i);

		if (item.Borrow()) {
#ifndef NDEBUG
			item.is_idle = false;
#endif

			CancelCleanupTimer();

			busy.push_front(item);
			return &item;
		}

		delete &item;
	}

	return nullptr;
}

inline bool
MultiStock::OuterItem::GetIdle(StockGetHandler &handler) noexcept
{
	assert(CanUse());

	auto *item = GetIdle();
	if (item == nullptr)
		return false;

	handler.OnStockItemReady(*item);
	return true;
}

bool
MultiStock::OuterItem::GetLease(MultiStockClass &_inner_class,
				StockGetHandler &handler) noexcept
{
	assert(CanUse());

	if (GetIdle(handler))
		return true;

	if (CanCreateLease()) {
		CreateLease(_inner_class, handler);
		return true;
	}

	return false;
}

std::string_view
MultiStock::OuterItem::GetNameView() const noexcept
{
	return shared_item.GetStockNameView();
}

const char *
MultiStock::OuterItem::GetNameC() const noexcept
{
	return shared_item.GetStockNameC();
}

EventLoop &
MultiStock::OuterItem::GetEventLoop() const noexcept
{
	return cleanup_timer.GetEventLoop();
}

PutAction
MultiStock::OuterItem::Put(StockItem &item, PutAction action) noexcept
{
	assert(!item.is_idle);
	assert(&item.GetStock() == this);

	assert(!busy.empty());

	busy.erase(busy.iterator_to(item));

	PutAction result;
	if (shared_item.IsFading() || action == PutAction::DESTROY ||
	    item.IsFading() ||
	    !item.Release()) {
		delete &item;
		result = PutAction::DESTROY;
	} else {
#ifndef NDEBUG
		item.is_idle = true;
#endif

		idle.push_front(item);

		ScheduleCleanupTimer();

		result = PutAction::REUSE;
	}

	parent.OnLeaseReleased(*this);

	return result;
}

void
MultiStock::OuterItem::ItemIdleDisconnect(StockItem &item) noexcept
{
	assert(item.is_idle);
	assert(!idle.empty());

	const bool was_unclean = item.unclean;

	idle.erase_and_dispose(idle.iterator_to(item), DeleteDisposer{});

	if (ShouldDelete())
		parent.RemoveItem(*this);
	else if (was_unclean)
		/* if there are waiters for this unclean item (because
		   the concurrency limit was reached), we can now
		   create new lease for them */
		parent.OnLeaseReleased(*this);
}

void
MultiStock::OuterItem::ItemBusyDisconnect(StockItem &item) noexcept
{
	assert(!item.is_idle);
	assert(!busy.empty());

	item.Fade();
}

void
MultiStock::OuterItem::ItemCreateSuccess(StockGetHandler &get_handler,
					 StockItem &item) noexcept
{
	busy.push_front(item);
	get_handler.OnStockItemReady(item);
}

void
MultiStock::OuterItem::ItemCreateError(StockGetHandler &get_handler,
					std::exception_ptr ep) noexcept
{
	Fade();

	if (IsEmpty())
		parent.OnLeaseReleased(*this);

	get_handler.OnStockItemError(std::move(ep));
}

void
MultiStock::OuterItem::ItemUncleanFlagCleared() noexcept
{
	parent.OnLeaseReleased(*this);
}

struct MultiStock::MapItem::Waiting final
	: IntrusiveListHook<IntrusiveHookMode::NORMAL>, Cancellable
{
	MapItem &parent;
	StockRequest request;
	const Event::TimePoint start_time;
	StockGetHandler &handler;

	const bool is_create;

	/**
	 * Set by OnStockItemError() on the waiters it is about to fail,
	 * so its drain loop stops at the first request re-entered from a
	 * handler callback (appended to the back) instead of failing it
	 * with the stale error.
	 */
	bool draining = false;

	Waiting(MapItem &_parent, StockRequest &&_request,
		Event::TimePoint _start_time,
		bool _is_create,
		StockGetHandler &_handler,
		CancellablePointer &caller_cancel_ptr) noexcept
		:parent(_parent), request(std::move(_request)),
		 start_time(_start_time),
		 handler(_handler),
		 is_create(_is_create)
	{
		caller_cancel_ptr = *this;
	}

	/* virtual methods from class Cancellable */
	void Cancel() noexcept override {
		parent.RemoveWaiting(*this);
	}
};

MultiStock::MapItem::MapItem(MultiStock &_parent,
			     EventLoop &_event_loop, StockClass &_outer_class,
			     StockKey key,
			     StockOptions options,
			     MultiStockClass &_inner_class) noexcept
	:parent(_parent),
	 outer_class(_outer_class),
	 inner_class(_inner_class),
	 name(key.value), hash(key.hash),
	 limit(options.limit),
	 clear_interval(options.clear_interval),
	 max_wait(options.max_wait),
	 retry_event(_event_loop, BIND_THIS_METHOD(RetryWaiting)),
	 expire_timer(_event_loop, BIND_THIS_METHOD(OnExpireTimer))
{
}

MultiStock::MapItem::~MapItem() noexcept
{
	assert(items.empty());
	assert(waiting.empty());
	assert(!in_finish_waiting);

	if (get_cancel_ptr)
		get_cancel_ptr.Cancel();
}

MultiStock::OuterItem *
MultiStock::MapItem::FindUsable() noexcept
{
	for (auto i = items.begin(), end = items.end(); i != end;) {
		if (i->CanGrantLease())
			return &*i;

		if (i->IsFading() && !i->IsBusy())
			/* as a kludge, this method disposes items
			   that have been marked "fading" somewhere
			   else without us noticing it */
			i = items.erase_and_dispose(i, [this](auto *j){
				counters += j->GetCounters();
				delete j;
			});
		else
			++i;
	}

	return nullptr;
}

inline void
MultiStock::MapItem::Create(StockRequest request) noexcept
{
	assert(!get_cancel_ptr);

	++counters.total_creates;

	create_start_time = GetEventLoop().SteadyNow();
	continue_on_cancel = outer_class.ShouldContinueOnCancel(request.get());

	try {
		outer_class.Create({*this}, std::move(request),
				   *this, get_cancel_ptr);
	} catch (...) {
		ItemCreateError(*this, std::current_exception());
	}
}

inline void
MultiStock::MapItem::AddStats(StockStats &data) const noexcept
{
	for (const auto &i : items)
		i.AddStats(data);

	data.waiting += waiting.size();
	data += counters;
}

inline void
MultiStock::MapItem::Get(StockRequest request, std::size_t concurrency,
			 StockGetHandler &get_handler,
			 CancellablePointer &cancel_ptr) noexcept
{
	const std::size_t n_items = items.size();
	auto *usable = FindUsable();
	if (items.size() < n_items)
		/* FindUsable() has disposed faded items; this has the
		   same effect on waiters as RemoveItem() */
		ScheduleRetryWaiting();

	if (usable != nullptr && usable->GetLease(inner_class, get_handler))
		return;

	/* always overwrite #get_concurrency; the last call wins (but
	   it would not make sense for callers to pass different
	   values) */
	get_concurrency = concurrency;

	const auto now = GetEventLoop().SteadyNow();
	const bool create = waiting.empty() && !IsFull() && !get_cancel_ptr;

	if (!create && now < reject_wait_until) {
		++counters.rejects;
		get_handler.OnStockItemError(std::make_exception_ptr(StockOverloadedError{"Overloaded"}));
		return;
	}

	auto *w = new Waiting(*this, std::move(request),
			      now,
			      create,
			      get_handler, cancel_ptr);
	waiting.push_back(*w);

	if (create) {
		/* a retry scheduled for waiters which are gone by
		   now must not run while this create is in flight */
		retry_event.Cancel();

		Create(std::move(w->request));
	} else
		++counters.total_waits;
}

inline void
MultiStock::MapItem::RemoveItem(OuterItem &item) noexcept
{
	items.erase_and_dispose(items.iterator_to(item), [this](auto *j){
		counters += j->GetCounters();
		delete j;
	});

	if (items.empty() && !ScheduleRetryWaiting() && !in_finish_waiting)
		parent.Erase(*this);
}

inline void
MultiStock::MapItem::WaitingEnded(Waiting &w) noexcept
{
	assert(!w.is_create);

	const auto now = GetEventLoop().SteadyNow();
	const auto wait_duration = now - w.start_time;
	counters.total_wait_duration += wait_duration;

	if (max_wait > Event::Duration{} && wait_duration > max_wait)
		reject_wait_until = now + std::chrono::seconds{1};
}

inline void
MultiStock::MapItem::RemoveWaiting(Waiting &w) noexcept
{
	if (!w.is_create) {
		++counters.canceled_waits;
		WaitingEnded(w);
	}

	waiting.erase_and_dispose(waiting.iterator_to(w), DeleteDisposer{});

	if (!waiting.empty())
		return;

	if (retry_event.IsPending()) {
		/* an item is ready, but was not yet delivered to the
		   Waiting; delete all empty items */
		retry_event.Cancel();

		DeleteEmptyItems();
	}

	if (get_cancel_ptr && !continue_on_cancel) {
		++counters.canceled_creates;
		counters.total_create_duration += GetEventLoop().SteadyNow() - create_start_time;
		get_cancel_ptr.Cancel();
	}

	if (items.empty() && !get_cancel_ptr && !in_finish_waiting)
		parent.Erase(*this);
}

inline void
MultiStock::MapItem::DeleteEmptyItems(const OuterItem *except) noexcept
{
	items.remove_and_dispose_if([except](const auto &item){
		return &item != except && item.IsEmpty();
	}, [this](auto *j){
		counters += j->GetCounters();
		delete j;
	});
}

std::size_t
MultiStock::MapItem::DiscardUnused() noexcept
{
	if (!waiting.empty())
		/* if there are waiters, the items are not actually
                   unused; they have just not yet been submitted to
                   the waiters */
		return 0;

	return items.remove_and_dispose_if([](const auto &item){
		return !item.IsBusy();
	}, [this](auto *j){
		counters += j->GetCounters();
		delete j;
	});
}

inline void
MultiStock::MapItem::FinishWaiting(OuterItem &item) noexcept
{
	assert(item.CanUse());
	assert(!waiting.empty());
	assert(!retry_event.IsPending());
	assert(!in_finish_waiting);

	auto &w = waiting.pop_front();
	auto &get_handler = w.handler;

	/* do it again until no more usable items are
	   found */
	if (!ScheduleRetryWaiting())
		/* no more waiting: we can now remove all
		   remaining idle items which haven't been
		   removed while there were still waiting
		   items, but we had more empty items than we
		   really needed */
		DeleteEmptyItems(&item);

	assert(!in_finish_waiting);
	++in_finish_waiting;

	if (item.GetLease(inner_class, get_handler)) {
		if (!w.is_create) {
			++counters.successful_waits;
			WaitingEnded(w);
		}

		delete &w;
	} else {
		/* currently, no lease is available (probably because
		   we're waiting for "unclean" idle items); wait some
		   more (for ItemUncleanFlagCleared() to be called) */
		waiting.push_front(w);
		retry_event.Cancel();
	}

	assert(in_finish_waiting);

	if (--in_finish_waiting == 0 && IsUnused())
		/* only the outermost handler-invoking frame may erase
		   this MapItem (a nested OnStockItemError() reached
		   through a re-entrant Get() must not free it from under
		   us); do it now if this call had been suppressed from
		   inside the StockGetHandler */
		parent.Erase(*this);
}

inline void
MultiStock::MapItem::RetryWaiting() noexcept
{
	assert(!waiting.empty());
	assert(!get_cancel_ptr);

	if (auto *i = FindUsable()) {
		FinishWaiting(*i);
		return;
	}

	auto &w = waiting.front();

	if (!w.request) [[unlikely]] {
		/* this waiter's request was already consumed to create
		   an OuterItem which was then faded/removed (e.g. by a
		   FadeAll) before it could be served; it can neither be
		   served (no usable item) nor re-created (no request),
		   so fail it */
		auto &handler = w.handler;
		waiting.erase_and_dispose(waiting.iterator_to(w),
					  DeleteDisposer{});

		/* protect against the OnStockItemError() callback
		   deleting this MapItem (by cancelling a sibling waiter,
		   releasing a sibling lease or re-entering Get() with a
		   synchronous create failure); only the outermost frame
		   erases it, afterwards */
		++in_finish_waiting;

		handler.OnStockItemError(std::make_exception_ptr(StockOverloadedError{"Overloaded"}));

		const bool outermost = --in_finish_waiting == 0;

		if (!waiting.empty())
			ScheduleRetryWaiting();
		else if (outermost && IsUnused())
			parent.Erase(*this);
		return;
	}

	if (!IsFull() && !get_cancel_ptr)
		Create(std::move(w.request));
}

bool
MultiStock::MapItem::ScheduleRetryWaiting() noexcept
{
	if (waiting.empty())
		return false;

	if (!get_cancel_ptr)
		retry_event.Schedule();
	return true;
}

void
MultiStock::MapItem::OnStockItemReady(StockItem &stock_item) noexcept
{
	get_cancel_ptr = nullptr;

	counters.total_create_duration += GetEventLoop().SteadyNow() - create_start_time;

	retry_event.Cancel();

	auto *item = new OuterItem(*this, stock_item, get_concurrency,
				   clear_interval);
	items.push_back(*item);

	if (waiting.empty())
		/* the create was continued after all waiters were
		   canceled (ShouldContinueOnCancel); keep the new
		   item for future use */
		return;

	if (in_finish_waiting) {
		/* this was called from within FinishWaiting();
		   instead of calling it again, defer the call */
		retry_event.Schedule();
		return;
	}

	FinishWaiting(*item);
}

void
MultiStock::MapItem::OnStockItemError(std::exception_ptr error) noexcept
{
	get_cancel_ptr = nullptr;

	counters.total_create_duration += GetEventLoop().SteadyNow() - create_start_time;

	/* protect against re-entrant deletion of this MapItem from
	   inside the OnStockItemError() callback (by cancelling a
	   sibling waiter, releasing a sibling lease or re-entering Get()
	   with a synchronous create failure, which nests another
	   OnStockItemError()); only the outermost frame erases it */
	++in_finish_waiting;

	/* mark the current waiters; the drain below fails only these and
	   stops at the first request re-entered from a handler callback
	   (which Get() appends to the back), leaving it queued to be
	   served by its own result instead of this stale error */
	for (auto &w : waiting)
		w.draining = true;

	while (!waiting.empty() && waiting.front().draining) {
		auto &w = waiting.pop_front();

		if (!w.is_create) {
			++counters.failed_waits;
			WaitingEnded(w);
		}

		/* copy the #std::exception_ptr for each handler */
		w.handler.OnStockItemError(error);
		delete &w;
	}

	if (waiting.empty())
		/* the drain removed the last waiter */
		retry_event.Cancel();
	else
		/* a request re-entered during the drain survived with
		   nothing to drive it (no item, no create in flight, no
		   pending retry); schedule a retry so RetryWaiting() starts
		   a create for it instead of leaving it (and every request
		   queued behind it) hanging forever */
		ScheduleRetryWaiting();

	assert(!get_cancel_ptr || !retry_event.IsPending());
	assert(in_finish_waiting);

	if (--in_finish_waiting == 0 && IsUnused())
		parent.Erase(*this);
}

inline MultiStock::OuterItem &
MultiStock::MapItem::ToOuterItem(StockItem &shared_item) noexcept
{
	auto i = std::find_if(items.begin(), items.end(), [&](const auto &j){
		return j.IsItem(shared_item);
	});

	assert(i != items.end());

	return *i;
}

PutAction
MultiStock::MapItem::Put(StockItem &item, PutAction) noexcept
{
	assert(!item.is_idle);
	assert(&item.GetStock() == this);

	delete &item;
	return PutAction::DESTROY;
}

void
MultiStock::MapItem::ItemIdleDisconnect(StockItem &item) noexcept
{
	// should be unreachable because there are no idle items

	assert(item.is_idle);

	delete &item;
}

void
MultiStock::MapItem::ItemBusyDisconnect(StockItem &_item) noexcept
{
	assert(!_item.is_idle);

	/* this item will be destroyed by Put() */
	_item.Fade();

	auto &item = ToOuterItem(_item);

	if (!item.IsBusy())
		RemoveItem(item);
}


void
MultiStock::MapItem::ItemCreateSuccess(StockGetHandler &get_handler,
				       StockItem &item) noexcept
{
	++counters.successful_creates;

	get_handler.OnStockItemReady(item);
}

void
MultiStock::MapItem::ItemCreateError(StockGetHandler &get_handler,
				     std::exception_ptr ep) noexcept
{
	++counters.failed_creates;

	get_handler.OnStockItemError(std::move(ep));
}

inline void
MultiStock::MapItem::OnLeaseReleased(OuterItem &item) noexcept
{
	/* now that a lease was released, schedule the "waiting" list
	   again */
	if (ScheduleRetryWaiting() && item.CanUse())
		/* somebody's waiting and the item can be reused for
		   them - don't try to delete the item, even if it's
		   empty */
		return;

	if (item.ShouldDelete())
		RemoveItem(item);
}

inline void
MultiStock::MapItem::OnExpireTimer() noexcept
{
	FadeAll();
}

inline void
MultiStock::MapItem::Expire(Event::TimePoint time) noexcept
{
	expire_timer.ScheduleEarlier(time);
}

MultiStock::MultiStock(EventLoop &_event_loop, StockClass &_outer_cls,
		       StockOptions _options,
		       MultiStockClass &_inner_class) noexcept
	:event_loop(_event_loop), outer_class(_outer_cls),
	 options(_options),
	 inner_class(_inner_class)
{
}

MultiStock::~MultiStock() noexcept
{
	DiscardUnused();

	/* the remaining MapItems have a create in flight which was
	   continued after all waiters were canceled
	   (ShouldContinueOnCancel()); ~MapItem() cancels it */
	map.clear_and_dispose(DeleteDisposer{});
}

void
MultiStock::AddStats(StockStats &data) const noexcept
{
	map.for_each([&data](auto &i){
		i.AddStats(data);
	});

	data += counters;
}

void
MultiStock::Erase(MapItem &item) noexcept
{
	counters += item.GetCounters();
	map.erase_and_dispose(map.iterator_to(item), DeleteDisposer{});
}

std::size_t
MultiStock::DiscardUnused() noexcept
{
	return DiscardOldestIdle(SIZE_MAX);
}

std::size_t
MultiStock::DiscardOldestIdle(std::size_t n_requested) noexcept
{
	std::size_t n_removed = 0;

	for (auto i = chronological_list.begin(); i != chronological_list.end();) {
		n_removed += i->DiscardUnused();

		if (i->IsUnused())
			i = chronological_list.erase_and_dispose(i, [this](auto *j){
				Erase(*j);
			});
		else
			++i;

		if (n_removed >= n_requested)
			break;
	}

	return n_removed;
}

void
MultiStock::FadeKey(StockKey key) noexcept
{
	if (auto i = map.find(key); i != map.end())
		i->FadeAll();
}

void
MultiStock::FadeAll() noexcept
{
	map.for_each([](auto &i){
		i.FadeAll();
	});
}

void
MultiStock::TerminateKey(StockKey key) noexcept
{
	if (auto i = map.find(key); i != map.end())
		i->TerminateAll();
}

void
MultiStock::TerminateAll() noexcept
{
	map.for_each([](auto &i){
		i.TerminateAll();
	});
}

void
MultiStock::ExpireKey(StockKey key, Event::TimePoint time) noexcept
{
	if (auto i = map.find(key); i != map.end())
		i->Expire(time);
}

inline MultiStock::MapItem &
MultiStock::MakeMapItem(StockKey key, const void *request) noexcept
{
	auto [i, inserted] = map.insert_check(key);
	if (inserted) {
		auto *item = new MapItem(*this,
					 GetEventLoop(), outer_class, key,
					 inner_class.GetOptions(request, options),
					 inner_class);
		map.insert_commit(i, *item);
		chronological_list.push_back(*item);
		return *item;
	} else {
		/* move to the back of chronological_list */
		i->chronological_siblings.unlink();
		chronological_list.push_back(*i);

		return *i;
	}
}

void
MultiStock::Get(StockKey key, StockRequest request,
		std::size_t concurrency,
		StockGetHandler &handler,
		CancellablePointer &cancel_ptr) noexcept
{
	MakeMapItem(key, request.get())
		.Get(std::move(request), concurrency,
		     handler, cancel_ptr);
}
