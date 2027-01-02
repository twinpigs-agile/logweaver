// File: src/rpc/prefetch.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "viewer.hpp"

#include <algorithm>
#include <kj/debug.h>

namespace logweaver::impl::rpc {

    // Fork just the completion. All branches read the same immutable native
    // result. The last consumer dropping its branch also releases the RPC.
    struct ViewportController::Flight {
        std::vector<int64_t> ids;
        Result result;
        kj::ForkedPromise<void> ready;

        // Yield once before sending. If every consumer moves away in this
        // turn, destruction cancels dispatch before a message is constructed.
        Flight(Session& session, std::vector<int64_t> order, std::shared_ptr<Counters> sent)
            : ids(std::move(order)),
              ready(kj::evalLater([this, &session, link = session.connection(), sent] {
                        KJ_REQUIRE(!link.expired(), "Viewport connection closed");
                        ++sent->calls;
                        sent->positions += ids.size();
                        return session.events(ids);
                    }).then([this](Result r) { result = std::move(r); }).fork())
        {
        }
    };

    ViewportController::ViewportController(EventCache& owner, viewer::ViewportLimits limits)
        : cache(owner), epoch(owner.history), local(limits)
    {
        cache.controllers.push_back(this);
    }

    ViewportController::~ViewportController() noexcept(false)
    {
        std::erase(cache.controllers, this);
        jobs.clear();
    }

    void ViewportController::invalidate()
    {
        jobs.clear();
        local.reset();
        connection.reset();
        epoch.reset();
        signal();
    }

    void ViewportController::suspend(bool release)
    {
        jobs.clear();
        local.suspend(release);
        signal();
    }

    kj::Promise<void> ViewportController::onChange()
    {
        KJ_REQUIRE(!waiter || !waiter->isWaiting(), "Only one viewport change waiter");
        auto pair = kj::newPromiseAndFulfiller<void>();
        waiter = kj::mv(pair.fulfiller);
        return kj::mv(pair.promise);
    }

    void ViewportController::signal()
    {
        if (waiter)
            waiter->fulfill();
        waiter = nullptr;
    }

    void ViewportController::update(Session& session, const viewer::ChronologicalIndex& index,
                                    size_t first, size_t count, viewer::Motion motion, Clock::time_point now)
    {
        auto link = session.connection().lock();
        KJ_REQUIRE(!epoch.expired() && link != nullptr && link->database_id == cache.history->database_id &&
                   *index.selection() == link->database_id, "Reestablish viewport history");
        if (connection.lock() != link) {
            if (client)
                suspend(false);
            client = &session;
            connection = link;
        }
        local.update(index, first, count, motion, [&](q::EventIndexEntry key) -> EventPtr {
            if (auto hit = cache.find(key.ingestion_id))
                return hit;
            // Only live controllers are registered. No per-ID weak registry.
            for (auto* peer : cache.controllers) {
                if (peer != this && !peer->epoch.expired()) {
                    auto hit = peer->local.lookup(key).event;
                    if (hit)
                        return hit;
                }
            }
            return {};
        }, now);
        pump();
        signal();
    }

    bool ViewportController::settle(Session& session, const viewer::ChronologicalIndex& index,
                                    Clock::time_point now, bool immediate)
    {
        if (epoch.expired() || connection.expired() || session.connection().lock() != connection.lock() ||
            !local.canSettle(index, now, immediate))
            return false;
        auto first = std::min(local.first(), index.size());
        update(session, index, first, std::min(local.visible(), index.size() - first), viewer::Motion::still, now);
        return true;
    }

    void ViewportController::retry()
    {
        KJ_REQUIRE(!epoch.expired() && !connection.expired());
        if (local.previewing() || local.paused())
            return;
        local.retry();
        pump();
        signal();
    }

    void ViewportController::pump(Ticket executing)
    {
        // Leave the currently executing continuation alive until the next
        // dispatch. It releases its result immediately on completion.
        std::erase_if(jobs, [&](const auto& i) { return i.first != executing && !local.pending(i.first); });
        if (local.previewing() || local.paused())
            return;
        while (auto fetch = local.next()) {
            auto ticket = fetch->ticket;
            if (connection.expired()) {
                local.fail(ticket, viewer::Problem::disconnected);
                continue;
            }
            std::shared_ptr<Flight> source;
            for (auto* peer : cache.controllers) {
                if (peer == this || peer->connection.lock() != connection.lock())
                    continue;
                for (auto& [other, job] : peer->jobs) {
                    if (job.source && job.source->ids == fetch->ids) {
                        source = job.source;
                        break;
                    }
                }
                if (source)
                    break;
            }
            if (!source) {
                source = std::make_shared<Flight>(*client, std::move(fetch->ids), sent);
            }
            auto branch = source->ready.addBranch().then(
                [this, ticket] { finish(ticket, &jobs.at(ticket).source->result); },
                [this, ticket](kj::Exception&&) { finish(ticket, nullptr); });
            jobs.emplace(ticket, Job{std::move(source), branch.eagerlyEvaluate(nullptr)});
        }
    }

    void ViewportController::finish(Ticket ticket, const Result* result)
    {
        using viewer::Problem;
        if (epoch.expired() || connection.expired() || !result) {
            local.fail(ticket, Problem::disconnected);
        } else if (auto f = std::get_if<Failure>(result)) {
            auto problem = Problem::database;
            if (f->kind == Kind::LIMIT)
                problem = f->code == unsigned(q::ExecutionErrorCode::request_limit) ? Problem::size : Problem::admission;
            if (f->kind == Kind::CANCELLED)
                problem = Problem::cancelled;
            local.fail(ticket, problem);
        } else {
            local.complete(ticket, std::get<q::EventBatch>(*result).results,
                           [&](EventPtr body) { return cache.retain(std::move(body)); });
        }
        jobs.at(ticket).source.reset();
        pump(ticket);
        signal();
    }

} // namespace logweaver::impl::rpc
