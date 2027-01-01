// File: src/rpc/session.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "session.hpp"
#include <capnp/rpc-twoparty.h>
#include <kj/debug.h>

namespace logweaver::impl::rpc
{
    namespace
    {
        void writeType(wire::Type::Builder b, const q::ResultType& type)
        {
            b.setNullable(type.nullable);
            using S = q::ScalarType;
            using W = wire::Scalar;
            if (auto s = std::get_if<S>(&type.shape)) {
                switch (*s) {
                case S::boolean:
                    b.setScalar(W::BOOLEAN);
                    return;
                case S::integer:
                    b.setScalar(W::INTEGER);
                    return;
                case S::real:
                    b.setScalar(W::REAL);
                    return;
                case S::text:
                    b.setScalar(W::TEXT);
                    return;
                case S::binary:
                    b.setScalar(W::BINARY);
                    return;
                case S::uuid:
                    b.setScalar(W::UUID);
                    return;
                case S::timestamp:
                    b.setScalar(W::TIMESTAMP);
                    return;
                case S::duration:
                    b.setScalar(W::DURATION);
                    return;
                case S::date:
                    b.setScalar(W::DATE);
                    return;
                case S::time_of_day:
                    b.setScalar(W::TIME_OF_DAY);
                    return;
                case S::severity:
                    b.setScalar(W::SEVERITY);
                    return;
                default:
                    KJ_FAIL_REQUIRE("Unsupported parameter declaration");
                }
            } else if (auto tuple = std::get_if<q::TupleType>(&type.shape)) {
                auto elements = b.initTuple(tuple->elements.size());
                unsigned i = 0;
                for (auto& element : tuple->elements)
                    writeType(elements[i++], element);
            } else {
                auto& seq = std::get<q::SequenceType>(type.shape);
                KJ_REQUIRE(seq.kind == q::SequenceType::Kind::list && seq.element != nullptr);
                writeType(b.initList(), *seq.element);
            }
        }
        void writeValue(wire::Value::Builder b, const q::Expression& expr)
        {
            if (auto op = std::get_if<q::Operation>(&expr)) {
                KJ_REQUIRE(op->opcode == q::Opcode::list || op->opcode == q::Opcode::tuple);
                auto n = op->operands.size();
                auto list = op->opcode == q::Opcode::list ? b.initList(n) : b.initTuple(n);
                unsigned i = 0;
                for (auto& child : op->operands)
                    writeValue(list[i++], child);
                return;
            }
            std::visit(
                [&]<class T>(const T& v) {
                    if constexpr (std::is_same_v<T, std::nullptr_t>)
                        b.setNull();
                    else if constexpr (std::is_same_v<T, bool>)
                        b.setBoolean(v);
                    else if constexpr (std::is_same_v<T, int64_t>)
                        b.setInteger(v);
                    else if constexpr (std::is_same_v<T, double>)
                        b.setReal(v);
                    else if constexpr (std::is_same_v<T, std::string>)
                        b.setText(bytes(v));
                    else if constexpr (std::is_same_v<T, q::Binary>)
                        b.setBinary(bytes(v));
                    else if constexpr (std::is_same_v<T, Uuid>) {
                        auto u = b.initUuid();
                        u.setHigh(v.high);
                        u.setLow(v.low);
                    } else if constexpr (std::is_same_v<T, q::Timestamp>)
                        b.setTimestamp(v.ns);
                    else if constexpr (std::is_same_v<T, q::Duration>)
                        b.setDuration(v.ns);
                    else if constexpr (std::is_same_v<T, q::TimeOfDay>)
                        b.setTimeOfDay(v.ns);
                    else if constexpr (std::is_same_v<T, Severity>)
                        b.setSeverity(static_cast<uint8_t>(v));
                    else if constexpr (std::is_same_v<T, q::Date>) {
                        auto d = b.initDate();
                        d.setYear(v.year);
                        d.setMonth(v.month);
                        d.setDay(v.day);
                    } else
                        KJ_FAIL_REQUIRE("Unsupported parameter literal");
                },
                std::get<q::Value>(expr));
        }
        void write(wire::Input::Builder b, const Input& input, bool validation = false)
        {
            b.setProgram(input.program);
            if (input.navigation)
                b.setNavigation(*input.navigation);
            auto params = b.initParameters(input.types.size());
            unsigned i = 0;
            for (auto& d : input.types) {
                auto p = params[i++];
                p.setName(d.name);
                writeType(p.initType(), d.type);
            }
            if (!validation) {
                // Match the declaration for the wire pair. The native binder validates types.
                for (auto& v : input.values) {
                    auto name = [](std::string s) {
                        for (auto& c : s)
                            if (c >= 'A' && c <= 'Z')
                                c += 32;
                        return s;
                    };
                    unsigned j = 0;
                    while (j < input.types.size() && name(v.name) != name(input.types[j].name))
                        ++j;
                    KJ_REQUIRE(j < input.types.size() && !params[j].hasValue(), "Unmatched or duplicate binding");
                    writeValue(params[j].initValue(), v.expression);
                }
            }
        }
        void writeRequest(wire::QueryRequest::Builder b, const q::QueryRequest& request)
        {
            auto origin = [](wire::Coordinates::Builder c, const q::QueryOrigin& o) {
                auto s = c.initStart();
                encode(s.initHistory(), {o.database_id, o.history});
                s.setMinutes(o.clock.utc_offset_minutes);
                s.setNow(o.clock.now.ns);
            };
            std::visit(
                [&]<class T>(const T& r) {
                    b.setLimit(r.page_size);
                    if constexpr (requires { r.direction; })
                        b.setDescending(r.direction == q::Direction::descending);
                    if constexpr (std::is_same_v<T, q::InitialRequest>) {
                        KJ_REQUIRE(q::valid_utc_offset(r.utc_offset_minutes));
                        b.setInitial(r.utc_offset_minutes);
                    } else if constexpr (std::is_same_v<T, q::HistoryRequest>) {
                        auto c = b.initHistory();
                        origin(c, r.origin);
                        if (r.position)
                            c.initPosition().setId(*r.position);
                    } else if constexpr (std::is_same_v<T, q::IncrementRequest>) {
                        auto c = b.initIncrement();
                        origin(c, r.origin);
                        c.setAcknowledged(r.acknowledged);
                    } else {
                        auto h = std::get_if<q::HistoricalPage>(&r.page);
                        auto c = h ? b.initRetryHistory() : b.initRetryIncrement();
                        origin(c, r.origin);
                        c.setRemaining(r.remaining);
                        if (h) {
                            b.setDescending(h->direction == q::Direction::descending);
                            if (h->position)
                                c.initPosition().setId(*h->position);
                        } else {
                            auto& x = std::get<q::IncrementalPage>(r.page);
                            c.setAcknowledged(x.acknowledged);
                            c.getStart().setUpper(x.upper);
                            if (x.continuation)
                                c.initPosition().setId(*x.continuation);
                        }
                    }
                },
                request);
        }
        Failure failure(wire::Error::Reader e)
        {
            return {e.getCategory(),
                    e.getMessage().cStr(),
                    e.getCode(),
                    {size_t(e.getBegin()), size_t(e.getEnd()), size_t(e.getLine()), size_t(e.getColumn())},
                    e.getNavigation(),
                    e.getExpected().cStr()};
        }
        Result outcome(wire::Outcome::Reader r)
        {
            if (r.isError())
                return failure(r.getError());
            KJ_REQUIRE(r.isOk());
            return std::monostate{};
        }
        class Receiver final : public wire::QueryReceiver::Server
        {
            std::weak_ptr<kj::Canceler> lifetime;
            Accept accept;
            bool first = true, finished = false;
            kj::Promise<void> receive(wire::QueryBlock::Reader x, std::optional<q::PageStatus> status = {})
            {
                KJ_REQUIRE(!finished && x.hasStart() == first);
                Block b;
                if (first) {
                    auto s = x.getStart();
                    auto state = decode(s.getHistory());
                    b.origin = q::QueryOrigin{q::QueryContext{q::Timestamp{s.getNow()}, s.getMinutes()},
                                              state.last_ingestion_id, state.database_id};
                    b.upper = s.getUpper();
                    first = false;
                }
                auto entries = x.getEntries();
                b.entries.reserve(entries.size());
                for (auto entry : entries)
                    b.entries.push_back({entry.getIngestionId(), {entry.getUtcNs()}});
                b.final = status;
                finished = status.has_value();
                auto live = lifetime.lock();
                KJ_REQUIRE(live != nullptr, "Cancelled receiver");
                return live->wrap(accept(std::move(b)));
            }
            kj::Promise<void> push(PushContext c) override { return receive(c.getParams().getBlock()); }
            kj::Promise<void> drain(DrainContext) override { return kj::READY_NOW; }
            kj::Promise<void> finish(FinishContext c) override
            {
                auto p = c.getParams();
                return receive(p.getBlock(), p.getStatus() == wire::Status::EXHAUSTED ? q::PageStatus::exhausted
                                                                                      : q::PageStatus::more_pages);
            }

        public:
            Receiver(const std::shared_ptr<kj::Canceler>& live, Accept a) : lifetime(live), accept(std::move(a)) {}
        };
        class Observer final : public wire::DatabaseObserver::Server
        {
            std::weak_ptr<kj::Canceler> lifetime;
            Notify notify;
            kj::Promise<void> changed(ChangedContext c) override
            {
                auto live = lifetime.lock();
                KJ_REQUIRE(live != nullptr, "Released observer");
                return live->wrap(notify(decode(c.getParams().getState())));
            }

        public:
            Observer(const std::shared_ptr<kj::Canceler>& live, Notify n) : lifetime(live), notify(std::move(n)) {}
        };
    } // namespace

    struct Session::Link {
        kj::Own<kj::AsyncIoStream> stream;
        capnp::TwoPartyClient client;
        wire::LogReader::Client reader;
        explicit Link(kj::Own<kj::AsyncIoStream> s)
            : stream(kj::mv(s)), client(*stream), reader(client.bootstrap().castAs<wire::LogReader>())
        {
        }
    };
    Session::Session(kj::AsyncIoContext& context) : io(context) {}
    Session::~Session() noexcept(false)
    {
        close();
    }
    Session::Link& Session::connected()
    {
        KJ_REQUIRE(link != nullptr);
        return *link;
    }
    DatabaseState Session::connect(unsigned port)
    {
        close();
        KJ_REQUIRE(port > 0 && port <= 65535);
        auto addr = io.provider->getNetwork().parseAddress("127.0.0.1", port).wait(io.waitScope);
        link = std::make_unique<Link>(addr->connect().wait(io.waitScope));
        try {
            auto r = state().wait(io.waitScope);
            KJ_REQUIRE(std::holds_alternative<DatabaseState>(r), "State unavailable");
            identity = std::make_shared<DatabaseState>(std::get<DatabaseState>(r));
            return *identity;
        } catch (...) {
            close();
            throw;
        }
    }
    void Session::close()
    {
        identity.reset();
        pending.cancel("Session closed");
        link.reset();
    }
    kj::Promise<Result> Session::state()
    {
        return pending.wrap(connected().reader.getStateRequest().send().then([](auto r) -> Result {
            if (r.hasError())
                return failure(r.getError());
            return decode(r.getState());
        }));
    }
    kj::Promise<Result> Session::validate(const Input& input)
    {
        auto call = connected().reader.validateRequest();
        write(call.initRequest(), input, true);
        return pending.wrap(call.send().then([](auto r) { return outcome(r.getResult()); }));
    }
    kj::Promise<Result> Session::query(const Input& input, const q::QueryRequest& request, Accept accept)
    {
        auto call = connected().reader.queryRequest();
        auto b = call.initRequest();
        write(b.initInput(), input);
        writeRequest(b, request);
        auto live = std::make_shared<kj::Canceler>();
        call.setReceiver(kj::heap<Receiver>(live, std::move(accept)));
        return pending.wrap(call.send().then([](auto r) { return outcome(r.getResult()); }).attach(kj::mv(live)));
    }
    kj::Promise<Result> Session::events(std::span<const int64_t> ids)
    {
        KJ_REQUIRE(ids.size() <= 65536);
        auto call = connected().reader.getEventsRequest();
        auto list = call.initIds(ids.size());
        unsigned i = 0;
        for (auto id : ids)
            list.set(i++, id);
        return pending.wrap(
            call.send().then([requested = std::vector<int64_t>(ids.begin(), ids.end())](auto response) -> Result {
                auto r = response.getResult();
                if (r.isError())
                    return failure(r.getError());
                q::EventBatch batch;
                KJ_REQUIRE(r.getEvents().size() == requested.size());
                for (auto slot : r.getEvents()) {
                    auto id = requested[batch.results.size()];
                    q::EventResult result{id, {}};
                    if (slot.isEvent()) {
                        auto e = std::make_shared<q::RetrievedEvent>(decode(slot.getEvent()));
                        KJ_REQUIRE(e->ingestion_id == id);
                        batch.bytes += sizeof(*e) + e->hostname.size() + e->process.size() + e->tag.size() +
                                       e->message.size() + e->attachment.format.size();
                        result.event = std::move(e);
                    }
                    batch.results.push_back(std::move(result));
                }
                return batch;
            }));
    }
    kj::Promise<Result> Session::attachment(q::AttachmentRequest x)
    {
        auto call = connected().reader.readAttachmentRequest();
        auto b = call.initRequest();
        b.setIngestionId(x.ingestion_id);
        b.setOffset(x.offset);
        b.setLength(x.length);
        return pending.wrap(call.send().then([](auto response) -> Result {
            auto r = response.getResult();
            if (r.isError())
                return failure(r.getError());
            auto c = r.getChunk();
            q::AttachmentChunk out{c.getTotal(), c.getOffset(), {}};
            auto data = c.getBytes();
            if (data.size()) {
                out.data.resize(data.size());
                memcpy(out.data.data(), data.begin(), data.size());
            }
            return out;
        }));
    }
    kj::Promise<void> Session::observe(Notify notify)
    {
        auto call = connected().reader.observeRequest();
        auto live = std::make_shared<kj::Canceler>();
        call.setObserver(kj::heap<Observer>(live, std::move(notify)));
        auto disconnected = connected().client.onDisconnect();
        return pending
            .wrap(call.send()
                      .then([gone = kj::mv(disconnected)](auto r) mutable {
                          return kj::mv(gone).attach(r.getSubscription());
                      })
                      .attach(kj::mv(live)))
            .eagerlyEvaluate(nullptr);
    }
} // namespace logweaver::impl::rpc
