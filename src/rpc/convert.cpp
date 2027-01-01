// File: src/rpc/convert.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "convert.hpp"
#include <type_traits>

namespace logweaver::impl::rpc
{
    namespace
    {
        std::string string(auto reader)
        {
            return {reinterpret_cast<const char*>(reader.begin()), reader.size()};
        }
        Uuid uuid(wire::Uuid::Reader x)
        {
            return {x.getHigh(), x.getLow()};
        }
        void uuid(wire::Uuid::Builder x, Uuid id)
        {
            x.setHigh(id.high);
            x.setLow(id.low);
        }
        q::ResultType type(wire::Type::Reader x, unsigned depth = 0)
        {
            if (depth > 24)
                throw Failure{Kind::LIMIT, "Parameter nesting limit"};
            using S = wire::Scalar;
            auto n = x.getNullable();
            if (x.isList()) {
                if (!x.hasList())
                    throw Failure{Kind::BINDING, "Missing element type"};
                return {q::SequenceType{q::SequenceType::Kind::list,
                                        std::make_shared<q::ResultType>(type(x.getList(), depth + 1))},
                        n};
            }
            if (x.isTuple()) {
                q::TupleType t;
                for (auto y : x.getTuple())
                    t.elements.push_back(type(y, depth + 1));
                return {std::move(t), n};
            }
            if (x.isScalar())
                switch (x.getScalar()) {
                case S::BOOLEAN:
                    return {q::ScalarType::boolean, n};
                case S::INTEGER:
                    return {q::ScalarType::integer, n};
                case S::REAL:
                    return {q::ScalarType::real, n};
                case S::TEXT:
                    return {q::ScalarType::text, n};
                case S::BINARY:
                    return {q::ScalarType::binary, n};
                case S::UUID:
                    return {q::ScalarType::uuid, n};
                case S::TIMESTAMP:
                    return {q::ScalarType::timestamp, n};
                case S::DURATION:
                    return {q::ScalarType::duration, n};
                case S::DATE:
                    return {q::ScalarType::date, n};
                case S::TIME_OF_DAY:
                    return {q::ScalarType::time_of_day, n};
                case S::SEVERITY:
                    return {q::ScalarType::severity, n};
                }
            throw Failure{Kind::BINDING, "Unknown parameter type"};
        }
        q::Expression literal(wire::Value::Reader x, unsigned depth = 0)
        {
            if (depth > 24)
                throw Failure{Kind::LIMIT, "Parameter nesting limit"};
            using V = wire::Value;
            switch (x.which()) {
            case V::NULL_:
                return q::Value{nullptr};
            case V::BOOLEAN:
                return q::Value{x.getBoolean()};
            case V::INTEGER:
                return q::Value{int64_t(x.getInteger())};
            case V::REAL:
                return q::Value{x.getReal()};
            case V::TEXT:
                return q::Value{string(x.getText())};
            case V::BINARY: {
                auto data = x.getBinary().asBytes();
                q::Binary result(data.size());
                if (data.size())
                    memcpy(result.data(), data.begin(), data.size());
                return q::Value{std::move(result)};
            }
            case V::UUID:
                return q::Value{uuid(x.getUuid())};
            case V::DATE: {
                auto d = x.getDate();
                return q::Value{q::Date{d.getYear(), d.getMonth(), d.getDay()}};
            }
            case V::DURATION:
                return q::Value{q::Duration{x.getDuration()}};
            case V::TIMESTAMP:
                return q::Value{q::Timestamp{x.getTimestamp()}};
            case V::TIME_OF_DAY:
                return q::Value{q::TimeOfDay{x.getTimeOfDay()}};
            case V::SEVERITY:
                return q::Value{static_cast<Severity>(x.getSeverity())};
            case V::LIST:
            case V::TUPLE: {
                q::Operation op{x.isList() ? q::Opcode::list : q::Opcode::tuple, {}};
                for (auto v : (x.isList() ? x.getList() : x.getTuple()))
                    op.operands.push_back(literal(v, depth + 1));
                return op;
            }
            }
            throw Failure{Kind::BINDING, "Unknown value"};
        }
    } // namespace
    Input decode(wire::Input::Reader x, bool declarations)
    {
        Input input{string(x.getProgram())};
        if (x.hasNavigation())
            input.navigation = string(x.getNavigation());
        for (auto p : x.getParameters()) {
            if (!p.hasType())
                throw Failure{Kind::BINDING, "Missing declaration"};
            auto name = string(p.getName());
            input.types.push_back({name, type(p.getType())});
            if (!declarations && p.hasValue())
                input.values.push_back({name, literal(p.getValue())});
        }
        return input;
    }
    DatabaseState decode(wire::DatabaseState::Reader x)
    {
        return {uuid(x.getDatabaseId()), x.getLastIngestionId()};
    }
    void encode(wire::DatabaseState::Builder b, DatabaseState x)
    {
        uuid(b.initDatabaseId(), x.database_id);
        b.setLastIngestionId(x.last_ingestion_id);
    }
    void encode(wire::Start::Builder b, const q::Continuation& c)
    {
        auto& o = c.origin;
        encode(b.initHistory(), {o.database_id, o.history});
        b.setNow(o.clock.now.ns);
        b.setMinutes(o.clock.utc_offset_minutes);
        if (auto p = std::get_if<q::IncrementalPage>(&c.page))
            b.setUpper(p->upper);
    }
    Selection decode(wire::QueryRequest::Reader x)
    {
        auto dir = x.getDescending() ? q::Direction::descending : q::Direction::ascending;
        auto limit = x.getLimit();
        auto input = decode(x.getInput());
        if (x.isInitial())
            return {std::move(input), q::InitialRequest{limit, dir, x.getInitial()}};
        auto c = x.isHistory()        ? x.getHistory()
                 : x.isIncrement()    ? x.getIncrement()
                 : x.isRetryHistory() ? x.getRetryHistory()
                                      : x.getRetryIncrement();
        auto s = c.getStart();
        auto h = decode(s.getHistory());
        q::QueryOrigin o{q::QueryContext{q::Timestamp{s.getNow()}, s.getMinutes()}, h.last_ingestion_id,
                         h.database_id};
        std::optional<int64_t> pos;
        if (c.hasPosition())
            pos = c.getPosition().getId();
        if (x.isHistory())
            return {std::move(input), q::HistoryRequest{o, limit, pos, dir}};
        if (x.isRetryHistory())
            return {std::move(input),
                    q::Continuation{o, limit, c.getRemaining(), q::HistoricalPage{o.history, pos, dir}}};
        if (x.getDescending() || (x.isIncrement() && pos))
            throw Failure{Kind::COORDINATES, "Invalid increment"};
        if (x.isIncrement())
            return {std::move(input), q::IncrementRequest{o, limit, c.getAcknowledged()}};
        return {std::move(input), q::Continuation{o, limit, c.getRemaining(),
                                                  q::IncrementalPage{c.getAcknowledged(), s.getUpper(), pos}}};
    }
    void Selection::analyze(bool validation)
    {
        bool nav = false, binding = false;
        try {
            auto main = q::analyze_text(input.program, input.types);
            if (input.navigation) {
                nav = true;
                plan = q::analyze_navigation(input.program, *input.navigation, input.types);
            } else
                plan = std::move(main);
            if (validation)
                return;
            binding = true;
            auto& p =
                input.navigation ? std::get<q::AnalyzedSearch>(plan).program() : std::get<q::AnalyzedProgram>(plan);
            auto params = q::bind_parameters(p, input.values);
            std::visit(
                [&](auto& r) {
                    if constexpr (requires { r.origin; })
                        r.origin.parameters = params;
                    else
                        r.parameters = params;
                },
                request);
        } catch (const q::SyntaxError& e) {
            throw Failure{Kind::SYNTAX, e.what(), unsigned(e.code), e.span, nav, e.expected};
        } catch (const q::SemanticError& e) {
            throw Failure{binding ? Kind::BINDING : Kind::SEMANTIC, e.what(), unsigned(e.code), e.span,
                          nav && !binding};
        }
    }
    q::QueryChunk Selection::next(q::QueryExecutor& db)
    {
        if (plan.index() == 0)
            analyze();
        return plan.index() == 1 ? db.execute(std::get<1>(plan), request) : db.execute(std::get<2>(plan), request);
    }
    Failure translate(const q::ExecutionError& e)
    {
        using E = q::ExecutionErrorCode;
        Kind k = Kind::DATABASE;
        switch (e.code) {
        case E::database_mismatch:
            k = Kind::MISMATCH;
            break;
        case E::invalid_request:
        case E::invalid_continuation:
            k = Kind::COORDINATES;
            break;
        case E::request_limit:
        case E::invalid_limits:
        case E::resource:
            k = Kind::LIMIT;
            break;
        case E::invalid_range:
            k = Kind::RANGE;
            break;
        case E::not_found:
            k = Kind::MISSING;
            break;
        case E::generation:
            k = Kind::UNSUPPORTED;
            break;
        case E::binding:
            k = Kind::BINDING;
            break;
        default:
            break;
        }
        return {k, e.what(), unsigned(e.code), e.span};
    }
    void encode(wire::Error::Builder b, const Failure& f)
    {
        b.setCategory(f.kind);
        b.setMessage(f.message);
        b.setCode(f.code);
        b.setNavigation(f.navigation);
        b.setExpected(f.expected);
        b.setBegin(f.span.begin);
        b.setEnd(f.span.end);
        b.setLine(f.span.line);
        b.setColumn(f.span.column);
    }
    q::RetrievedEvent decode(wire::Event::Reader e)
    {
        return {e.getIngestionId(),
                uuid(e.getStorageId()),
                e.getCounter(),
                e.getRecordCrc(),
                e.getRing(),
                {e.getReceived()},
                {e.getTimeBase()},
                {e.getMonotonic()},
                {e.getTime()},
                string(e.getHostname()),
                string(e.getProcess()),
                e.getPid(),
                e.getTid(),
                static_cast<Severity>(e.getSeverity()),
                string(e.getTag()),
                string(e.getMessage()),
                {string(e.getFormat()), e.getSize()},
                e.getOffset().isMinutes() ? std::optional<int16_t>{e.getOffset().getMinutes()} : std::nullopt};
    }
    void encode(wire::EventsResult::Builder b, const q::EventBatch& batch, size_t budget)
    {
        // Charge inline-composite tag, every slot and every repeated payload before building.
        uint64_t words = capnp::sizeInWords<wire::EventsResult>() + 1 +
                         uint64_t(capnp::sizeInWords<wire::Slot>()) * batch.results.size();
        for (auto& r : batch.results)
            if (auto& e = r.event) {
                words += capnp::sizeInWords<wire::Event>() + capnp::sizeInWords<wire::Uuid>() +
                         capnp::sizeInWords<wire::Offset>();
                for (auto s : {&e->hostname, &e->process, &e->tag, &e->message, &e->attachment.format})
                    words += (uint64_t(s->size()) + 7) / 8;
            }
        if (words > budget / 8) {
            encode(b.initError(), {Kind::LIMIT, "Event response too large. Request fewer positions.",
                                   unsigned(q::ExecutionErrorCode::request_limit)});
            return;
        }
        auto slots = b.initEvents(batch.results.size());
        unsigned i = 0;
        for (auto& r : batch.results) {
            auto slot = slots[i++];
            if (!r.event) {
                slot.setMissing();
                continue;
            }
            auto& e = *r.event;
            auto x = slot.initEvent();
            x.setIngestionId(e.ingestion_id);
            uuid(x.initStorageId(), e.storage_id);
            x.setCounter(e.counter);
            x.setRecordCrc(e.record_crc);
            x.setRing(e.ring);
            x.setReceived(e.received.ns);
            x.setTimeBase(e.time_base.ns);
            x.setMonotonic(e.monotonic.ns);
            x.setTime(e.time.ns);
            x.setHostname(bytes(e.hostname));
            x.setProcess(bytes(e.process));
            x.setPid(e.pid);
            x.setTid(e.tid);
            x.setSeverity(static_cast<uint8_t>(e.severity));
            x.setTag(bytes(e.tag));
            x.setMessage(bytes(e.message));
            x.setFormat(bytes(e.attachment.format));
            x.setSize(e.attachment.size);
            if (e.utc_offset_minutes)
                x.initOffset().setMinutes(*e.utc_offset_minutes);
            else
                x.initOffset().setUnknown();
        }
    }
} // namespace logweaver::impl::rpc
