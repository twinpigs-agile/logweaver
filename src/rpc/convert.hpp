// File: src/rpc/convert.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "reader.capnp.h"
#include "../query/text.hpp"
#include "../query/sqliteexecutor.hpp"

namespace logweaver::impl::rpc
{
    namespace q = query;
    using Kind = wire::Category;
    struct Failure {
        Kind kind;
        std::string message;
        unsigned code{};
        q::SourceSpan span{};
        bool navigation{};
        std::string expected{};
    };
    using Result =
        std::variant<Failure, std::monostate, DatabaseState, q::QueryChunk, q::EventBatch, q::AttachmentChunk>;
    struct Input {
        std::string program;
        std::optional<std::string> navigation;
        q::ParameterDeclarations types;
        q::ParameterValues values;
    };
    struct Selection {
        Input input;
        q::QueryRequest request;
        std::variant<std::monostate, q::AnalyzedProgram, q::AnalyzedSearch> plan;
        void analyze(bool validation = false);
        q::QueryChunk next(q::QueryExecutor&);
    };
    Input decode(wire::Input::Reader, bool declarations = false);
    Selection decode(wire::QueryRequest::Reader);
    DatabaseState decode(wire::DatabaseState::Reader);
    q::RetrievedEvent decode(wire::Event::Reader);
    void encode(wire::Error::Builder, const Failure&);
    void encode(wire::DatabaseState::Builder, DatabaseState);
    void encode(wire::Start::Builder, const q::Continuation&);
    void encode(wire::EventsResult::Builder, const q::EventBatch&, size_t budget);
    inline capnp::Data::Reader bytes(const auto& v)
    {
        return {reinterpret_cast<const kj::byte*>(v.data()), v.size()};
    }
    Failure translate(const q::ExecutionError&);
} // namespace logweaver::impl::rpc
