// File: src/viewer/viewport.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "viewport.hpp"

#include <algorithm>
#include <stdexcept>


namespace logweaver::impl::viewer {

    size_t bodyBytes(const query::RetrievedEvent& e) noexcept
    {
        size_t bytes = sizeof(e);
        for (auto s : {&e.hostname, &e.process, &e.tag, &e.message, &e.attachment.format}) {
            if (s->size() > SIZE_MAX - bytes)
                return SIZE_MAX;
            bytes += s->size();
        }
        return bytes;
    }

    ViewportCache::ViewportCache(ViewportLimits config) : limits(config)
    {
        if (limits.settleDelay < std::chrono::milliseconds::zero() ||
            limits.settleDelay > std::chrono::duration_cast<std::chrono::milliseconds>(Clock::duration::max()) ||
            !limits.requests || !limits.positions || !limits.visibleBatch || !limits.prefetchBatch ||
            !limits.maxDemand || limits.maxDemand > 65536 || limits.screens > 32)
            throw std::invalid_argument("Invalid viewport limits");
    }

    Cell ViewportCache::lookup(EventIndexEntry key) const noexcept
    {
        auto i = slots.find(key.ingestion_id);
        return i != slots.end() && i->second.cell.key == key ? i->second.cell : Cell{key};
    }

    std::vector<EventIndexEntry> ViewportCache::changes()
    {
        std::vector<EventIndexEntry> result;
        for (auto id : order) {
            auto& s = slots.at(id);
            if (s.dirty && s.priority == Priority::visible)
                result.push_back(s.cell.key);
            s.dirty = false;
        }
        return result;
    }

    void ViewportCache::drop(Slot& s)
    {
        if (s.prefetched)
            ++totals.unused;
        s.prefetched = false;
        s.cell = Cell{s.cell.key};
        s.dirty = true;
    }

    void ViewportCache::failed(Slot& s, Problem why)
    {
        s.cell = {s.cell.key, Readiness::failed, {}, why};
        s.request = s.group = 0;
        s.dirty = true;
    }

    bool ViewportCache::admit(Usage& used, size_t bytes, bool visible) const
    {
        if (used.entries < limits.entries && bytes <= limits.bytes - used.bytes) {
            ++used.entries;
            used.bytes += bytes;
            return true;
        }
        if (visible && used.overflowEntries < limits.overflowEntries &&
            bytes <= limits.overflowBytes - used.overflowBytes) {
            ++used.overflowEntries;
            used.overflowBytes += bytes;
            return true;
        }
        return false;
    }

    void ViewportCache::trim()
    {
        retained = {};
        std::vector<Slot*> owners;
        for (auto& [id, s] : slots)
            if (s.cell.event)
                owners.push_back(&s);

        // A full sort is needed only under pressure. Never sort index entries.
        auto fits = [&](const Slot* s) {
            return admit(retained, bodyBytes(*s->cell.event), false);
        };
        if (std::all_of(owners.begin(), owners.end(), fits))
            return;
        retained = {};
        std::sort(owners.begin(), owners.end(), [](const Slot* a, const Slot* b) {
            if (a->distance != b->distance)
                return a->distance < b->distance;
            if (a->preferred != b->preferred)
                return a->preferred;
            return ChronologicalLess{}(a->cell.key, b->cell.key);
        });
        for (auto s : owners) {
            const auto bytes = bodyBytes(*s->cell.event);
            if (admit(retained, bytes, s->priority == Priority::visible))
                continue;
            drop(*s);
            if (s->priority != Priority::outside) {
                s->refusedBytes = bytes;
                failed(*s, Problem::pressure);
            }
        }
    }

    bool ViewportCache::canSettle(const ChronologicalIndex& index, Clock::time_point now, bool immediate) const
    {
        return preview && !suspended && selection == index.selection() &&
               (immediate || (deadline && now >= *deadline));
    }

    void ViewportCache::update(const ChronologicalIndex& index, size_t first, size_t count,
                               Motion motion, const Find& shared, Clock::time_point now)
    {
        if (first > index.size() || count > index.size() - first || count > limits.maxDemand)
            throw std::out_of_range("Invalid visible range");
        if (motion == Motion::materialize && suspended)
            return;
        if (selection != index.selection())
            reset();
        selection = index.selection();
        if (motion != Motion::materialize) {
            preview = motion == Motion::preview || motion == Motion::rapid;
            deadline.reset();
            if (motion == Motion::rapid) {
                const Clock::duration delay = limits.settleDelay;
                deadline = std::min(now, Clock::time_point::max() - delay) + delay;
            }
        }
        // An unsent branch could otherwise dispatch on the next loop turn.
        // Other consumers of a shared flight retain their own branches.
        if (preview)
            while (!active.empty())
                cancel(active.begin()->first);
        if (motion == Motion::infer)
            motion = !length || first == start ? Motion::still : first > start ? Motion::newer : Motion::older;
        const bool visibleOnly = preview || motion == Motion::jump;
        if (!limits.directional)
            motion = Motion::still;
        suspended = false;
        ++revision;
        start = first;
        length = count;
        const size_t end = first + count;
        order.clear();
        for (auto& [id, s] : slots) {
            s.dirty = false;
            s.priority = Priority::outside;
        }

        Usage visiblePlan;
        auto want = [&](size_t row, size_t distance) {
            auto key = index[row];
            auto& s = slots[key.ingestion_id];
            if (s.cell.key != key) {
                if (s.cell.key.ingestion_id)
                    throw std::invalid_argument("Event timestamp changed");
                s.cell.key = key;
            }
            s.distance = distance;
            s.preferred = row < first ? motion == Motion::older : motion == Motion::newer;
            s.priority = !distance ? Priority::visible :
                         distance <= count ? Priority::adjacent : Priority::speculative;
            if (!distance) {
                s.dirty = true;
                if (s.prefetched)
                    ++totals.displayed;
                s.prefetched = false;
            }
            // Replay the visible prefix in trim order. Outside owners can
            // yield their space. Reserve each known refusal only if it fits.
            bool recover = false;
            if (!distance && s.refusedBytes && s.cell.problem == Problem::pressure)
                recover = admit(visiblePlan, s.refusedBytes, true);
            if (shared && (s.cell.state == Readiness::unrequested || recover)) {
                auto body = shared(key);
                if (body && body->ingestion_id == key.ingestion_id && body->time == key.time) {
                    s.cell = {key, Readiness::available, std::move(body)};
                    s.refusedBytes = 0;
                }
            }
            if (recover && !s.cell.event && !preview)
                drop(s);
            if (!distance && !recover) {
                if (s.cell.event)
                    admit(visiblePlan, bodyBytes(*s.cell.event), true);
                else if (s.refusedBytes && s.cell.problem == Problem::none)
                    admit(visiblePlan, s.refusedBytes, true);
            }
            order.push_back(key.ingestion_id);
        };
        for (size_t i = first; i < end; ++i)
            want(i, 0);

        // maxDemand and screens are capped at construction, including on x86.
        const auto extent = !visibleOnly && limits.prefetchRequests ? count * limits.screens : 0;
        const auto bias = std::min(count, extent);
        const auto older = motion == Motion::older ? extent + bias : motion == Motion::newer ? extent - bias : extent;
        const auto newer = 2 * extent - older;
        const auto budget = std::min(limits.maxDemand, limits.entries);
        for (size_t d = 1; d <= std::max(older, newer) && order.size() < budget; ++d) {
            auto left = [&] {
                if (d <= older && d <= first && order.size() < budget)
                    want(first - d, d);
            };
            auto right = [&] {
                if (d <= newer && d <= index.size() - end && order.size() < budget)
                    want(end + d - 1, d);
            };
            if (motion == Motion::newer) {
                right();
                left();
            } else {
                left();
                right();
            }
        }
        for (auto it = slots.begin(); it != slots.end();) {
            auto& s = it->second;
            if (s.priority == Priority::outside) {
                auto row = s.cell.event && count ? index.find(s.cell.key) : std::nullopt;
                if (!row) {
                    drop(s);
                    it = slots.erase(it);
                    continue;
                }
                s.distance = *row < first ? first - *row : *row - end + 1;
                s.preferred = *row < first ? motion == Motion::older : motion == Motion::newer;
            }
            ++it;
        }
        trim();
        reconcile();
    }

    void ViewportCache::cancel(Ticket ticket)
    {
        auto& job = active.at(ticket);
        for (auto id : job.ids) {
            auto it = slots.find(id);
            if (it == slots.end() || it->second.request != ticket)
                continue;
            auto& s = it->second;
            s.request = 0;
            s.cell.state = Readiness::unrequested;
            s.dirty = true;
        }
        positions -= job.ids.size();
        active.erase(ticket);
        ++totals.cancelled;
    }

    void ViewportCache::reconcile()
    {
        size_t background{};
        for (auto it = active.begin(); it != active.end();) {
            auto& job = (it++)->second;
            job.priority = Priority::outside;
            for (auto id : job.ids) {
                auto slot = slots.find(id);
                if (slot == slots.end())
                    continue;
                auto& s = slot->second;
                if (s.cell.state == Readiness::unrequested) {
                    s.request = job.ticket;
                    s.cell.state = Readiness::loading;
                }
                if (s.request == job.ticket)
                    job.priority = std::min(job.priority, s.priority);
            }
            if (job.priority == Priority::outside ||
                (job.priority != Priority::visible && ++background > limits.prefetchRequests))
                cancel(job.ticket);
        }
        // Reclaim one dispatch slot immediately when all capacity is busy.
        for (auto id : order) {
            auto& s = slots.at(id);
            if (s.priority != Priority::visible)
                break;
            if (s.cell.state == Readiness::unrequested &&
                (active.size() >= limits.requests || positions >= limits.positions)) {
                auto victim = std::max_element(active.begin(), active.end(), [](const auto& a, const auto& b) {
                    return a.second.priority < b.second.priority;
                });
                if (victim->second.priority != Priority::visible)
                    cancel(victim->first);
                break;
            }
        }
    }

    std::optional<Fetch> ViewportCache::next()
    {
        if (preview || suspended || active.size() >= limits.requests || positions >= limits.positions)
            return {};
        Fetch job{0, Priority::outside, {}};
        Ticket group{};
        size_t limit{};
        for (auto id : order) {
            auto& s = slots.at(id);
            if (s.cell.state != Readiness::unrequested)
                continue;
            if (job.ids.empty()) {
                job.priority = s.priority;
                group = s.group;
                auto visible = s.priority == Priority::visible;
                if (!visible) {
                    size_t background{};
                    for (const auto& [ticket, other] : active)
                        background += other.priority != Priority::visible;
                    if (background >= limits.prefetchRequests)
                        return {};
                }
                limit = std::min(limits.positions - positions, visible ? limits.visibleBatch : limits.prefetchBatch);
            }
            if (s.priority == job.priority && s.group == group)
                job.ids.push_back(id);
            if (job.ids.size() == limit)
                break;
        }
        if (job.ids.empty())
            return {};
        job.ticket = ++serial;
        active.emplace(job.ticket, job);
        for (auto id : job.ids) {
            auto& s = slots.at(id);
            s.request = job.ticket;
            s.cell.state = Readiness::loading;
            s.dirty = true;
        }
        positions += job.ids.size();
        ++totals.issued;
        totals.positions += job.ids.size();
        return job;
    }

    void ViewportCache::complete(Ticket ticket, std::span<const query::EventResult> results, const Retain& retain)
    {
        if (!pending(ticket)) {
            ++totals.obsolete;
            return;
        }
        const auto& ids = active.at(ticket).ids;
        if (ids.size() != results.size())
            return fail(ticket, Problem::invalid);
        size_t bytes{};
        for (size_t i = 0; i < results.size(); ++i) {
            const auto& [id, event] = results[i];
            if (id != ids[i] || (event && event->ingestion_id != id))
                return fail(ticket, Problem::invalid);
            if (event) {
                auto s = slots.find(id);
                if (s != slots.end() && s->second.cell.key.time != event->time)
                    return fail(ticket, Problem::invalid);
                auto charge = bodyBytes(*event);
                if (charge > limits.responseBytes - bytes)
                    return fail(ticket, Problem::size);
                bytes += charge;
            }
        }
        for (const auto& [id, event] : results) {
            auto it = slots.find(id);
            if (it == slots.end() || it->second.request != ticket)
                continue;
            auto& s = it->second;
            s.refusedBytes = 0;
            s.cell.event = event && retain ? retain(event) : event;
            s.cell.state = event ? Readiness::available : Readiness::missing;
            s.request = s.group = 0;
            s.dirty = true;
            if (event && s.priority != Priority::visible) {
                ++totals.prefetched;
                s.prefetched = true;
            }
        }
        positions -= ids.size();
        active.erase(ticket);
        trim();
    }

    void ViewportCache::fail(Ticket ticket, Problem problem)
    {
        if (!pending(ticket)) {
            ++totals.obsolete;
            return;
        }
        auto& ids = active.at(ticket).ids;
        // Give each refused half a distinct group so next() cannot recombine
        // them. A group of n positions can cost at most 2n-1 attempts.
        const auto left = ++serial, right = ++serial;
        for (size_t i = 0; i < ids.size(); ++i) {
            auto it = slots.find(ids[i]);
            if (it == slots.end() || it->second.request != ticket)
                continue;
            auto& s = it->second;
            if (problem == Problem::size && ids.size() > 1) {
                s.request = 0;
                s.group = i < ids.size() / 2 ? left : right;
                s.cell.state = Readiness::unrequested;
                s.dirty = true;
            } else {
                failed(s, problem == Problem::size ? Problem::oversized : problem);
            }
        }
        positions -= ids.size();
        active.erase(ticket);
    }

    void ViewportCache::retry()
    {
        if (preview || suspended)
            return;
        for (auto id : order) {
            auto& s = slots.at(id);
            if (s.cell.state == Readiness::failed)
                drop(s);
        }
    }

    void ViewportCache::suspend(bool release)
    {
        suspended = true;
        preview = false;
        deadline.reset();
        while (!active.empty())
            cancel(active.begin()->first);
        order.clear();
        if (release) {
            for (auto& [id, s] : slots)
                drop(s);
            slots.clear();
            retained = {};
        }
    }

    void ViewportCache::reset()
    {
        suspend();
        start = length = 0;
        selection.reset();
        ++revision;
    }

} // namespace logweaver::impl::viewer
