// File: src/rpc/viewer.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "session.hpp"
#include <mutex>

namespace logweaver::impl::rpc
{
    // One accepted block at a time. Only take() may run on the consumer thread.
    class Handoff
    {
        std::mutex mutex;
        kj::Own<kj::CrossThreadPromiseFulfiller<void>> accepted;
        std::optional<std::vector<int64_t>> slot;

    public:
        kj::Promise<void> put(std::vector<int64_t> ids);
        std::optional<std::vector<int64_t>> take();
        void clear();
    };

    class Tab
    {
    public:
        enum class Mode { initial, history, increment, retry };
        Tab(Input, uint64_t limit, int minutes = 0, q::Direction direction = q::Direction::ascending);
        ~Tab() noexcept(false);
        Tab(const Tab&) = delete;
        Tab& operator=(const Tab&) = delete;
        bool reconnect(DatabaseState state, bool restored = false);
        void start(Session&, Mode, std::shared_ptr<Handoff> output = {});
        Result wait(kj::WaitScope&);
        void cancel();
        void replace(Input);
        void close();
        const std::vector<int64_t>& ids() const;
        size_t committed() const;
        int64_t acknowledged() const;
        std::optional<q::QueryOrigin> origin() const;
        std::optional<q::PageStatus> status() const;
        kj::Promise<Result> visible(Session&, size_t first, size_t count);
        std::shared_ptr<const q::RetrievedEvent> cached(Uuid database, int64_t id) const;

    private:
        struct State;
        std::shared_ptr<State> state;
        kj::Promise<Result> operation = nullptr;
    };
} // namespace logweaver::impl::rpc
