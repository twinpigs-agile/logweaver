// File: src/rpc/session.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "convert.hpp"
#include <kj/async-io.h>
namespace logweaver::impl::rpc
{
    struct Block {
        std::optional<q::QueryOrigin> origin;
        int64_t upper{};
        std::vector<q::EventIndexEntry> entries;
        std::optional<q::PageStatus> final;
    };
    using Accept = std::function<kj::Promise<void>(Block)>;
    using Notify = std::function<kj::Promise<void>(DatabaseState)>;

    // Loop-confined. Dropping an individual returned promise cancels that operation.
    class Session
    {
        struct Link;
        kj::AsyncIoContext& io;
        std::unique_ptr<Link> link;
        kj::Canceler pending;
        Link& connected();
        std::shared_ptr<const DatabaseState> identity;
        friend class Tab;
        friend class ViewportController;
        std::weak_ptr<const DatabaseState> connection() const { return identity; }

    public:
        explicit Session(kj::AsyncIoContext&);
        ~Session() noexcept(false);
        DatabaseState connect(unsigned port);
        void close();
        kj::Promise<Result> state();
        kj::Promise<Result> validate(const Input&);
        kj::Promise<Result> query(const Input&, const q::QueryRequest&, Accept);
        kj::Promise<Result> events(std::span<const int64_t>);
        kj::Promise<Result> attachment(q::AttachmentRequest);
        // The live promise owns the subscription. Drop it to unsubscribe.
        kj::Promise<void> observe(Notify);
    };
} // namespace logweaver::impl::rpc
